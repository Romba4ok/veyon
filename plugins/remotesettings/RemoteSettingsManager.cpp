// SPDX-License-Identifier: GPL-2.0-or-later

#ifdef _WIN32
#include <windows.h>
#include <wincrypt.h>
#endif

#include <algorithm>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QSaveFile>
#include <QTimer>

#include "FeatureMessage.h"
#include "RemoteSettingsManager.h"
#include "PowerSchemes.h"
#include "RemoteSettingsPlugin.h"
#include "VeyonMasterInterface.h"


namespace
{

// отправка настроек идёт не больше чем на столько ПК разом: картинки обоев большие. Чтение не ограничено,
// но каждому ПК — по одному запросу: он всё равно выполняет их по очереди
constexpr int Parallel = 6;
constexpr int HistoryLimit = 2000;
// прежний ответ ПК не показывается, если он старше
constexpr int CacheMinutes = 60;

QJsonDocument readJson(const QString& path)
{
	QFile file(path);
	return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()) : QJsonDocument{};
}


bool writeJson(const QString& path, const QJsonDocument& document)
{
	QDir().mkpath(QFileInfo(path).absolutePath());
	QSaveFile file(path);
	return file.open(QIODevice::WriteOnly) && file.write(document.toJson()) >= 0 && file.commit();
}


// открытый ключ пришёл от .NET (PUBLICKEYBLOB); CryptoAPI отдаёт шифр задом наперёд по сравнению с .NET
QByteArray encryptFor(const QByteArray& publicKey, const QString& secret)
{
	QByteArray result;
#ifdef Q_OS_WIN
	const auto plain = secret.toUtf8();
	HCRYPTPROV provider = 0;
	HCRYPTKEY key = 0;
	if (CryptAcquireContextW(&provider, nullptr, nullptr, PROV_RSA_AES, CRYPT_VERIFYCONTEXT) &&
		CryptImportKey(provider, reinterpret_cast<const BYTE*>(publicKey.constData()), DWORD(publicKey.size()), 0, 0, &key))
	{
		QByteArray buffer(512, 0);
		std::copy(plain.begin(), plain.end(), buffer.begin());
		auto size = DWORD(plain.size());
		if (CryptEncrypt(key, 0, TRUE, CRYPT_OAEP, reinterpret_cast<BYTE*>(buffer.data()), &size, DWORD(buffer.size())))
		{
			result = buffer.left(int(size));
			std::reverse(result.begin(), result.end());
		}
	}
	if (key)
	{
		CryptDestroyKey(key);
	}
	if (provider)
	{
		CryptReleaseContext(provider, 0);
	}
#else
	Q_UNUSED(publicKey)
	Q_UNUSED(secret)
#endif
	return result;
}


// картинки в журнал не пишутся: только то, что она была
QJsonValue forHistory(const QJsonValue& value)
{
	return value.toString().size() > 300 ? QJsonValue(QStringLiteral("(новая картинка)")) : value;
}

}



RemoteSettingsManager::RemoteSettingsManager(Feature::Uid featureUid, VeyonMasterInterface& master, QObject* parent) :
	QObject(parent),
	m_featureUid(featureUid),
	m_master(master),
	m_history(readJson(directory() + QStringLiteral("/history.json")).array()),
	m_postponed(readJson(directory() + QStringLiteral("/queue.json")).array())
{
	auto timer = new QTimer(this);
	connect(timer, &QTimer::timeout, this, &RemoteSettingsManager::runPostponed);
	timer->start(15000);
}



QString RemoteSettingsManager::directory()
{
	return qEnvironmentVariable("APPDATA", QDir::homePath()) + QStringLiteral("/Veyon/RemoteSettings");
}



int RemoteSettingsManager::pendingApply() const
{
	const auto isApply = [](const Request& request) {
		return request.body.value(QStringLiteral("op")).toString() != QStringLiteral("query");
	};
	return int(std::count_if(m_waiting.cbegin(), m_waiting.cend(), isApply) +
			   std::count_if(m_running.cbegin(), m_running.cend(), isApply));
}



void RemoteSettingsManager::query(const ComputerControlInterface::Pointer& computer, const QString& category,
								  const QStringList& only)
{
	QJsonObject body{{QStringLiteral("op"), QStringLiteral("query")}, {QStringLiteral("category"), category}};
	if (only.isEmpty() == false)
	{
		body.insert(QStringLiteral("only"), QJsonArray::fromStringList(only));
	}
	// тот же раздел того же компьютера уже ждёт отправки
	for (const auto& request : std::as_const(m_waiting))
	{
		if (request.computer == computer && request.body == body)
		{
			return;
		}
	}
	enqueue({QUuid::createUuid(), computer, body, {}});
}



bool RemoteSettingsManager::isHeavyId(const QString& id)
{
	return id == QStringLiteral("prog.install") || id == QStringLiteral("prog.upgrade") ||
		   id == QStringLiteral("prog.upgradeAll") || id == QStringLiteral("upd.start");
}



bool RemoteSettingsManager::isHeavy(const Request& request)
{
	const auto op = request.body.value(QStringLiteral("op")).toString();
	if (op == QStringLiteral("install") || request.body.value(QStringLiteral("then")).toString() == QStringLiteral("install"))
	{
		return true;
	}
	if (op != QStringLiteral("apply"))
	{
		return false;
	}
	const auto changes = request.body.value(QStringLiteral("changes")).toArray();
	return std::any_of(changes.cbegin(), changes.cend(), [](const QJsonValue& change) {
		return isHeavyId(change.toObject().value(QStringLiteral("id")).toString());
	});
}



// место в очереди держат и запущенные обновления Windows: ПК скачивает их ещё долго после ответа
int RemoteSettingsManager::activeHolds() const
{
	const auto now = QDateTime::currentDateTime();
	m_holds.erase(std::remove_if(m_holds.begin(), m_holds.end(), [&now](const QDateTime& until) { return until <= now; }),
				  m_holds.end());
	return int(m_holds.size());
}



int RemoteSettingsManager::queuedHeavy() const
{
	return int(std::count_if(m_waiting.cbegin(), m_waiting.cend(), [](const Request& request) { return isHeavy(request); }));
}



QJsonObject RemoteSettingsManager::mergeAnswer(const QJsonObject& before, const QJsonObject& fresh)
{
	auto merged = fresh;
	const auto partial = fresh.value(QStringLiteral("partial")).toBool();
	for (const auto& key : {QStringLiteral("settings"), QStringLiteral("tables")})
	{
		const auto old = before.value(key).toArray();
		const auto incoming = fresh.value(key).toArray();
		const auto find = [](const QJsonArray& list, const QString& id) {
			for (int i = 0; i < list.size(); ++i)
			{
				if (list.at(i).toObject().value(QStringLiteral("id")).toString() == id)
				{
					return i;
				}
			}
			return -1;
		};

		QJsonArray result;
		if (partial)
		{
			result = old;
			for (const auto& value : incoming)
			{
				const auto position = find(result, value.toObject().value(QStringLiteral("id")).toString());
				if (position >= 0)
				{
					result.replace(position, value);
				}
				else
				{
					result.append(value);
				}
			}
		}
		else
		{
			for (const auto& value : incoming)
			{
				const auto item = value.toObject();
				const auto position = find(old, item.value(QStringLiteral("id")).toString());
				const auto kept = item.value(QStringLiteral("status")).toString() == QStringLiteral("deferred") && position >= 0 &&
								  old.at(position).toObject().value(QStringLiteral("status")).toString() == QStringLiteral("ok");
				result.append(kept ? old.at(position) : value);
			}
		}
		merged.insert(key, result);
	}
	merged.remove(QStringLiteral("partial"));
	return merged;
}



void RemoteSettingsManager::remember(const QString& host, const QString& category, const QJsonObject& answer)
{
	auto& entry = m_cache[host][category];
	const auto partial = answer.value(QStringLiteral("partial")).toBool();
	entry.data = mergeAnswer(entry.data, answer);
	if (partial == false || entry.at.isValid() == false)
	{
		entry.at = QDateTime::currentDateTime();
	}
}



QJsonObject RemoteSettingsManager::cached(const QString& host, const QString& category) const
{
	const auto entry = m_cache.value(host).value(category);
	return entry.at.isValid() && entry.at.secsTo(QDateTime::currentDateTime()) < CacheMinutes * 60 ? entry.data : QJsonObject{};
}



QDateTime RemoteSettingsManager::cachedAt(const QString& host, const QString& category) const
{
	return m_cache.value(host).value(category).at;
}



// после изменений на ПК прежние значения уже неверны
void RemoteSettingsManager::forgetHost(const QString& host)
{
	m_cache.remove(host);
}



void RemoteSettingsManager::apply(const ComputerControlInterface::Pointer& computer, const QJsonArray& changes,
								  const QString& scope, const QUuid& batch)
{
	forgetHost(computer->computer().hostName());
	enqueue({QUuid::createUuid(), computer,
			 {{QStringLiteral("op"), QStringLiteral("apply")},
			  {QStringLiteral("scope"), scope},
			  {QStringLiteral("changes"), PowerSchemes::attach(changes)}}, batch});
}



void RemoteSettingsManager::setPassword(const ComputerControlInterface::Pointer& computer, const QString& account,
										const QString& password, bool forbid, const QUuid& batch)
{
	// сначала спрашивается ключ компьютера, пароль отправляется вторым запросом
	forgetHost(computer->computer().hostName());
	Request request{QUuid::createUuid(), computer,
					{{QStringLiteral("op"), QStringLiteral("key")},
					 {QStringLiteral("account"), account},
					 {QStringLiteral("forbid"), forbid}}, batch};
	request.secret = password;
	enqueue(std::move(request));
}



void RemoteSettingsManager::installFromShare(const ComputerControlInterface::Pointer& computer, const QJsonObject& params,
											 const QString& password, const QUuid& batch)
{
	// сначала спрашивается ключ компьютера, пароль папки отправляется вторым запросом вместе с остальным
	auto body = params;
	body.insert(QStringLiteral("op"), QStringLiteral("key"));
	body.insert(QStringLiteral("then"), QStringLiteral("install"));
	Request request{QUuid::createUuid(), computer, body, batch};
	request.secret = password;
	enqueue(std::move(request));
}



int RemoteSettingsManager::pendingInstalls() const
{
	const auto isInstall = [](const Request& request) {
		return request.body.value(QStringLiteral("then")).toString() == QStringLiteral("install") ||
			   request.body.value(QStringLiteral("op")).toString() == QStringLiteral("install");
	};
	int count = 0;
	for (const auto& request : m_waiting)
	{
		count += isInstall(request) ? 1 : 0;
	}
	for (const auto& request : m_running)
	{
		count += isInstall(request) ? 1 : 0;
	}
	return count;
}



void RemoteSettingsManager::postpone(const ComputerControlInterface::Pointer& computer, const QJsonArray& changes,
									 const QString& scope, int hours)
{
	m_postponed.append(QJsonObject{
		{QStringLiteral("host"), computer->computer().hostName()},
		{QStringLiteral("name"), computer->computerName()},
		{QStringLiteral("changes"), PowerSchemes::attach(changes)},
		{QStringLiteral("scope"), scope},
		{QStringLiteral("expires"), QDateTime::currentDateTime().addSecs(hours * 3600).toString(Qt::ISODate)}});
	writeJson(directory() + QStringLiteral("/queue.json"), QJsonDocument(m_postponed));
	Q_EMIT historyChanged();
}



void RemoteSettingsManager::dropPostponed()
{
	m_postponed = {};
	writeJson(directory() + QStringLiteral("/queue.json"), QJsonDocument(m_postponed));
	Q_EMIT historyChanged();
}



void RemoteSettingsManager::runPostponed()
{
	if (m_postponed.isEmpty())
	{
		return;
	}

	QJsonArray left;
	for (const auto& value : std::as_const(m_postponed))
	{
		const auto task = value.toObject();
		const auto host = task.value(QStringLiteral("host")).toString();
		const auto expired = QDateTime::fromString(task.value(QStringLiteral("expires")).toString(), Qt::ISODate) <
							 QDateTime::currentDateTime();

		ComputerControlInterface::Pointer computer;
		const auto& all = m_master.allComputerControlInterfaces();
		for (const auto& item : all)
		{
			if (item->computer().hostName() == host && isOnline(item))
			{
				computer = item;
			}
		}

		if (expired)
		{
			const Request request{QUuid::createUuid(), computer, {}, QUuid::createUuid()};
			const auto changes = task.value(QStringLiteral("changes")).toArray();
			for (const auto& change : changes)
			{
				auto entry = change.toObject();
				entry.insert(QStringLiteral("name"), task.value(QStringLiteral("name")));
				addHistory(request, entry, {{QStringLiteral("message"), QStringLiteral("срок ожидания в очереди истёк")}});
			}
		}
		else if (computer)
		{
			// из очереди убирается до отправки: одна и та же операция дважды не уйдёт
			apply(computer, task.value(QStringLiteral("changes")).toArray(),
				  task.value(QStringLiteral("scope")).toString(), QUuid::createUuid());
		}
		else
		{
			left.append(task);
		}
	}

	if (left.size() != m_postponed.size())
	{
		m_postponed = left;
		writeJson(directory() + QStringLiteral("/queue.json"), QJsonDocument(m_postponed));
		Q_EMIT historyChanged();
	}
}



void RemoteSettingsManager::enqueue(Request request)
{
	m_waiting.append(std::move(request));
	sendNext();
	Q_EMIT progressChanged();
}



// что отправить следующим: сначала изменения по порядку, затем открытый раздел, затем остальное.
// Занятый компьютер ждёт, и чтение не обгоняет отправленное ему раньше изменение
int RemoteSettingsManager::nextRequest() const
{
	const auto isApply = [](const Request& request) {
		return request.body.value(QStringLiteral("op")).toString() != QStringLiteral("query");
	};

	// тяжёлое для сети (установка, winget, обновления Windows) идёт по несколько ПК за раз, остальные ждут
	QList<ComputerControlInterface::Pointer> busy;
	int applying = 0;
	int heavy = activeHolds();
	for (const auto& request : m_running)
	{
		busy.append(request.computer);
		applying += isApply(request) ? 1 : 0;
		heavy += isHeavy(request) ? 1 : 0;
	}

	for (int i = 0; i < m_waiting.size(); ++i)
	{
		const auto& request = m_waiting.at(i);
		if (isApply(request))
		{
			if (applying < Parallel && busy.contains(request.computer) == false &&
				(isHeavy(request) == false || heavy < ParallelHeavy))
			{
				return i;
			}
			busy.append(request.computer);
		}
	}

	int other = -1;
	for (int i = 0; i < m_waiting.size(); ++i)
	{
		const auto& request = m_waiting.at(i);
		if (isApply(request) || busy.contains(request.computer))
		{
			continue;
		}
		if (request.body.value(QStringLiteral("category")).toString() == m_focus)
		{
			return i;
		}
		if (other < 0)
		{
			other = i;
		}
	}

	return other;
}



void RemoteSettingsManager::sendNext()
{
	for (int next = nextRequest(); next >= 0; next = nextRequest())
	{
		auto request = m_waiting.takeAt(next);
		if (isOnline(request.computer) == false)
		{
			complete(request, QStringLiteral("компьютер недоступен"), {});
			continue;
		}

		const auto apply = request.body.value(QStringLiteral("op")).toString() == QStringLiteral("apply");
		request.deadline = new QTimer(this);
		request.deadline->setSingleShot(true);
		const auto id = request.id;
		connect(request.deadline, &QTimer::timeout, this, [this, id]() {
			const auto expired = m_running.take(id);
			expired.deadline->deleteLater();
			const auto silent = QStringLiteral("нет ответа (на компьютере старая версия Veyon без панели или он занят)");
			complete(expired, silent, {});
			for (int i = int(m_waiting.size()) - 1; i >= 0; --i)
			{
				if (m_waiting.at(i).computer == expired.computer &&
					m_waiting.at(i).body.value(QStringLiteral("op")).toString() == QStringLiteral("query"))
				{
					complete(m_waiting.takeAt(i), silent, {});
				}
			}
			sendNext();
			Q_EMIT progressChanged();
		});
		const auto install = request.body.value(QStringLiteral("then")).toString() == QStringLiteral("install") ||
							 request.body.value(QStringLiteral("op")).toString() == QStringLiteral("install");
		request.deadline->start(install ? 62 * 60 * 1000 : apply ? 16 * 60 * 1000 : 150 * 1000);
		m_running.insert(id, request);

		FeatureMessage message{m_featureUid, RemoteSettingsPlugin::FeatureCommand::Request};
		message.addArgument(RemoteSettingsPlugin::Argument::RequestId, id)
			.addArgument(RemoteSettingsPlugin::Argument::Version, RemoteSettingsPlugin::ProtocolVersion)
			.addArgument(RemoteSettingsPlugin::Argument::Data,
						 QJsonDocument(request.body).toJson(QJsonDocument::Compact));
		request.computer->sendFeatureMessage(message);
	}
}



void RemoteSettingsManager::receive(const ComputerControlInterface::Pointer& computer, const QUuid& id,
									const QByteArray& data)
{
	if (m_running.contains(id) == false || m_running.value(id).computer != computer)
	{
		return;
	}

	const auto request = m_running.take(id);
	request.deadline->stop();
	request.deadline->deleteLater();

	const auto answer = QJsonDocument::fromJson(data).object();
	auto error = answer.value(QStringLiteral("error")).toString();
	if (answer.isEmpty())
	{
		error = QStringLiteral("непонятный ответ");
	}
	if (error.isEmpty() && request.body.value(QStringLiteral("op")).toString() == QStringLiteral("key") &&
		request.body.value(QStringLiteral("then")).toString() == QStringLiteral("install") && request.body.value(QStringLiteral("detach")).toBool() &&
		answer.value(QStringLiteral("caps")).toArray().contains(QStringLiteral("detach")) == false)
	{
		error = QStringLiteral("на ПК старая версия панели: обновление Veyon из папки он не умеет. Обновите его установщиком один раз");
	}
	// установка «с окнами»: старый агент запустил бы установщик невидимым, и тот ждал бы нажатия до конца срока
	if (error.isEmpty() && request.body.value(QStringLiteral("op")).toString() == QStringLiteral("key") &&
		request.body.value(QStringLiteral("then")).toString() == QStringLiteral("install") && request.body.value(QStringLiteral("visible")).toBool() &&
		answer.value(QStringLiteral("caps")).toArray().contains(QStringLiteral("visible")) == false)
	{
		error = QStringLiteral("на ПК старая версия Veyon CCU: установку с окнами он не умеет. Сначала «Обновить Veyon»");
	}
	if (error.isEmpty() && request.body.value(QStringLiteral("op")).toString() == QStringLiteral("key"))
	{
		const auto data = encryptFor(QByteArray::fromBase64(answer.value(QStringLiteral("key")).toString().toLatin1()),
									 request.secret);
		if (data.isEmpty() == false)
		{
			auto body = request.body;
			// после ключа идёт «password» (смена пароля) или «install» (установка из папки)
			body.insert(QStringLiteral("op"), request.body.value(QStringLiteral("then")).toString() == QStringLiteral("install") ?
												  QStringLiteral("install") : QStringLiteral("password"));
			body.insert(QStringLiteral("data"), QString::fromLatin1(data.toBase64()));
			m_waiting.prepend({QUuid::createUuid(), computer, body, request.batch});
			sendNext();
			Q_EMIT progressChanged();
			return;
		}
		error = QStringLiteral("на компьютере старая версия панели: пароль не отправлен");
	}
	complete(request, error, answer);
	sendNext();
	Q_EMIT progressChanged();
}



void RemoteSettingsManager::cancelPending()
{
	const auto waiting = std::exchange(m_waiting, {});
	for (const auto& request : waiting)
	{
		if (request.body.value(QStringLiteral("op")).toString() != QStringLiteral("query"))
		{
			complete(request, QStringLiteral("отменено до отправки"), {});
		}
		else
		{
			m_waiting.append(request);
		}
	}
	Q_EMIT progressChanged();
}



void RemoteSettingsManager::complete(const Request& request, const QString& error, const QJsonObject& answer)
{
	if (request.body.value(QStringLiteral("op")).toString() == QStringLiteral("query"))
	{
		const auto host = request.computer->computer().hostName();
		const auto category = request.body.value(QStringLiteral("category")).toString();
		if (error.isEmpty())
		{
			remember(host, category, answer);
		}
		Q_EMIT queried(host, category, error, answer);
		return;
	}
	forgetHost(request.computer ? request.computer->computer().hostName() : QString{});

	const auto op = request.body.value(QStringLiteral("op")).toString();
	if (op == QStringLiteral("install") || request.body.value(QStringLiteral("then")).toString() == QStringLiteral("install"))
	{
		// в журнал — имя файла и итог; ни пароля, ни параметров запуска
		QString message = error;
		if (error.isEmpty() && answer.value(QStringLiteral("reboot")).toBool())
		{
			message = QStringLiteral("установлено, нужна перезагрузка");
		}
		else if (error.isEmpty() && answer.value(QStringLiteral("started")).toBool())
		{
			message = QStringLiteral("обновление запущено на ПК; ПК ненадолго пропадёт из сети, итог не передаётся");
		}
		addHistory(request,
				   {{QStringLiteral("id"), QStringLiteral("prog.fromShare")},
					{QStringLiteral("title"), QStringLiteral("Установка «%1» из папки преподавателя")
												  .arg(request.body.value(QStringLiteral("file")).toString())}},
				   {{QStringLiteral("ok"), error.isEmpty()}, {QStringLiteral("message"), message},
					{QStringLiteral("reboot"), answer.value(QStringLiteral("reboot")).toBool()}});
		return;
	}
	if (op == QStringLiteral("key") || op == QStringLiteral("password"))
	{
		// в журнал идёт только сам факт смены
		addHistory(request,
				   {{QStringLiteral("id"), QStringLiteral("accounts.password")},
					{QStringLiteral("title"), QStringLiteral("Новый пароль учётной записи «%1»")
												  .arg(request.body.value(QStringLiteral("account")).toString())}},
				   {{QStringLiteral("ok"), error.isEmpty()}, {QStringLiteral("message"), error}});
		return;
	}

	const auto changes = request.body.value(QStringLiteral("changes")).toArray();
	const auto results = answer.value(QStringLiteral("results")).toArray();
	for (int i = 0; i < changes.size(); ++i)
	{
		// ответ идёт в том же порядке, что и запрос
		auto result = i < results.size() ? results.at(i).toObject() : QJsonObject{};
		if (error.isEmpty() && result.value(QStringLiteral("ok")).toBool() &&
			changes.at(i).toObject().value(QStringLiteral("id")).toString() == QStringLiteral("upd.start"))
		{
			// ПК скачивает обновления дальше сам: следующие ПК стартуют не сразу
			m_holds.append(QDateTime::currentDateTime().addSecs(HeavyPauseMinutes * 60));
			QTimer::singleShot(HeavyPauseMinutes * 60 * 1000 + 500, this, [this]() {
				sendNext();
				Q_EMIT progressChanged();
			});
		}
		if (error.isEmpty() == false)
		{
			result = {{QStringLiteral("message"), error}};
		}
		addHistory(request, changes.at(i).toObject(), result);
	}
}



void RemoteSettingsManager::addHistory(const Request& request, const QJsonObject& change, const QJsonObject& result)
{
	auto title = change.value(QStringLiteral("title")).toString();
	if (title.isEmpty())
	{
		title = change.value(QStringLiteral("id")).toString();
	}

	QJsonObject entry{
		{QStringLiteral("time"), QDateTime::currentDateTime().toString(Qt::ISODate)},
		{QStringLiteral("who"), qEnvironmentVariable("USERNAME")},
		{QStringLiteral("batch"), request.batch.toString()},
		{QStringLiteral("host"), request.computer ? request.computer->computer().hostName() : QString{}},
		{QStringLiteral("name"), request.computer ? request.computer->computerName()
												  : change.value(QStringLiteral("name")).toString()},
		{QStringLiteral("id"), change.value(QStringLiteral("id"))},
		{QStringLiteral("key"), change.value(QStringLiteral("key"))},
		{QStringLiteral("title"), title},
		{QStringLiteral("scope"), request.body.value(QStringLiteral("scope"))},
		{QStringLiteral("value"), forHistory(change.value(QStringLiteral("value")))},
		{QStringLiteral("ok"), result.value(QStringLiteral("ok")).toBool()},
		{QStringLiteral("reboot"), result.value(QStringLiteral("reboot")).toBool()},
		{QStringLiteral("message"), result.value(QStringLiteral("message"))}};
	if (result.contains(QStringLiteral("previous")))
	{
		entry.insert(QStringLiteral("previous"), result.value(QStringLiteral("previous")));
	}

	m_history.append(entry);
	while (m_history.size() > HistoryLimit)
	{
		m_history.removeFirst();
	}
	writeJson(directory() + QStringLiteral("/history.json"), QJsonDocument(m_history));
	Q_EMIT historyChanged();
}



void RemoteSettingsManager::recordSkipped(const ComputerControlInterface::Pointer& computer, const QJsonArray& changes,
										  const QString& scope, const QUuid& batch)
{
	Request request;
	request.computer = computer;
	request.batch = batch;
	request.body = QJsonObject{{QStringLiteral("scope"), scope}};
	for (const auto& value : changes)
	{
		addHistory(request, value.toObject(),
				   {{QStringLiteral("ok"), false}, {QStringLiteral("message"), QStringLiteral("пропущен: нет связи")}});
	}
}



void RemoteSettingsManager::clearHistory()
{
	m_history = {};
	writeJson(directory() + QStringLiteral("/history.json"), QJsonDocument(m_history));
	Q_EMIT historyChanged();
}



QStringList RemoteSettingsManager::profiles()
{
	auto names = QDir(directory() + QStringLiteral("/profiles"))
					 .entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name);
	for (auto& name : names)
	{
		name.chop(5);
	}
	return names;
}



QJsonObject RemoteSettingsManager::readProfile(const QString& name)
{
	return readJson(directory() + QStringLiteral("/profiles/") + name + QStringLiteral(".json")).object();
}



bool RemoteSettingsManager::writeProfile(const QString& name, const QJsonObject& profile)
{
	// имя профиля — имя файла: разделители путей не пропускаются
	if (name.isEmpty() || name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\')) ||
		name.contains(QLatin1Char(':')) || name.startsWith(QLatin1Char('.')))
	{
		return false;
	}
	// версия формата: файлы будущих версий не читаются вслепую
	auto stored = profile;
	stored.insert(QStringLiteral("format"), 1);
	return writeJson(directory() + QStringLiteral("/profiles/") + name + QStringLiteral(".json"),
					 QJsonDocument(stored));
}



void RemoteSettingsManager::removeProfile(const QString& name)
{
	QFile::remove(directory() + QStringLiteral("/profiles/") + name + QStringLiteral(".json"));
}
