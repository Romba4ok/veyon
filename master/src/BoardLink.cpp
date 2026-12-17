// SPDX-License-Identifier: GPL-2.0-or-later

#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QHostAddress>
#include <QMessageAuthenticationCode>
#include <QNetworkDatagram>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTimer>
#include <QUdpSocket>
#include <QUrl>

#include <chrono>
#include <cmath>
#include <memory>
#include <numeric>

#include "BoardLink.h"


namespace BoardProtocol
{

bool parseAnnounce(const QByteArray& data, Announce& out)
{
	const auto text = QString::fromUtf8(data);
	const bool v2 = text.startsWith(QLatin1String("CSBOARD2:"));
	const auto parts = text.split(QLatin1Char(':'), Qt::KeepEmptyParts);
	const int fields = v2 ? 6 : 5;
	if (parts.size() < fields || (parts[0] != QLatin1String("CSBOARD") && parts[0] != QLatin1String("CSBOARD2")))
	{
		return false;
	}

	bool ok = false;
	const int port = parts[1].toInt(&ok);
	if (ok == false || port <= 0 || port > 65535)
	{
		return false;
	}

	// имя последним, в нём бывают двоеточия
	out.port = port;
	out.flags = parts[2];
	out.android = parts[3];
	out.id = v2 ? parts[4] : QString();
	out.name = QStringList(parts.mid(fields - 1)).join(QLatin1Char(':'));
	return true;
}


QPair<QString, QString> plate(const QString& name)
{
	// число — только отдельное: в «POCO M4 Pro» и «Galaxy A52» цифры — часть модели
	static const QRegularExpression number(QStringLiteral(R"((?<![\p{L}\p{N}])\d+(?![\p{L}\p{N}]))"));
	QRegularExpressionMatch last;
	auto matches = number.globalMatch(name);
	while (matches.hasNext())
	{
		last = matches.next();
	}
	if (last.hasMatch() == false)
	{
		return {QString(), name};
	}

	auto before = name.left(last.capturedStart());
	while (before.isEmpty() == false && QStringLiteral(" -_№#").contains(before.back()))
	{
		before.chop(1);
	}
	auto after = name.mid(last.capturedEnd());
	while (after.isEmpty() == false && QStringLiteral(" -_").contains(after.front()))
	{
		after.remove(0, 1);
	}
	return {last.captured(), (before + QLatin1Char(' ') + after).trimmed()};
}


QString sign(const QString& path, const QMap<QString, QString>& params, const QString& key)
{
	QStringList pairs;
	for (auto it = params.constBegin(); it != params.constEnd(); ++it)
	{
		if (it.key() != QLatin1String("s"))
		{
			pairs.append(it.key() + QLatin1Char('=') + it.value());
		}
	}
	// QMap уже по порядку ключей (ASCII), как sorted() у ПК и доски
	const auto message = (path + QLatin1Char('\n') + pairs.join(QLatin1Char('&'))).toUtf8();
	return QString::fromLatin1(QMessageAuthenticationCode::hash(message, key.toUtf8(), QCryptographicHash::Sha256).toHex());
}


QMap<QString, QString> signed_(const QString& path, QMap<QString, QString> params, const QString& key, qint64 number)
{
	params.insert(QStringLiteral("n"), QString::number(number));
	params.insert(QStringLiteral("s"), sign(path, params, key));
	return params;
}


QByteArray queryString(const QMap<QString, QString>& params)
{
	QByteArrayList pairs;
	for (auto it = params.constBegin(); it != params.constEnd(); ++it)
	{
		pairs.append(QUrl::toPercentEncoding(it.key()) + '=' + QUrl::toPercentEncoding(it.value()));
	}
	return pairs.join('&');
}


QString directory()
{
	const auto base = qEnvironmentVariable("APPDATA");
	return QDir(base.isEmpty() ? QStringLiteral(".") : base).filePath(QStringLiteral("CaspianScreen"));
}


QString adminKey()
{
	const auto path = QDir(directory()).filePath(QStringLiteral("admin_key.txt"));
	QFile file(path);
	if (file.open(QIODevice::ReadOnly))
	{
		const auto key = QString::fromUtf8(file.readAll()).trimmed();
		if (key.isEmpty() == false)
		{
			return key;
		}
	}

	QDir().mkpath(directory());
	QByteArray bytes(16, 0);
	QRandomGenerator::system()->generate(reinterpret_cast<quint32*>(bytes.data()),
										 reinterpret_cast<quint32*>(bytes.data() + bytes.size()));
	const auto key = QString::fromLatin1(bytes.toHex());
	QSaveFile out(path);
	if (out.open(QIODevice::WriteOnly))
	{
		out.write(key.toUtf8());
		out.commit();
	}
	return key;
}

}


namespace
{

const QStringList SimpleCommands = {QStringLiteral("back"), QStringLiteral("home"), QStringLiteral("recents"),
									QStringLiteral("wake"), QStringLiteral("sleep"), QStringLiteral("uncast"),
									QStringLiteral("reboot"), QStringLiteral("poweroff")};

QString metaPath()
{
	return QDir(BoardProtocol::directory()).filePath(QStringLiteral("boards.json"));
}

// boards.json общий с CaspianScreen.exe: {ключ: {alias, group}}; перечитывается, если файл изменили
QJsonObject loadMeta()
{
	static QJsonObject cache;
	static QDateTime stamp;
	static QString path;

	const QFileInfo info(metaPath());
	const auto modified = info.exists() ? info.lastModified() : QDateTime();
	if (path != info.filePath() || stamp != modified)
	{
		path = info.filePath();
		stamp = modified;
		QFile file(path);
		cache = file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
	}
	return cache;
}

}


BoardLink::BoardLink(QObject* parent) :
	QObject(parent),
	m_socket(new QUdpSocket(this)),
	m_network(new QNetworkAccessManager(this)),
	m_key(BoardProtocol::adminKey())
{
	// ShareAddress: тот же порт слушает CaspianScreen.exe, пока им ещё пользуются
	if (m_socket->bind(QHostAddress::AnyIPv4, BoardProtocol::AnnouncePort,
					   QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint))
	{
		m_listening = true;
		connect(m_socket, &QUdpSocket::readyRead, this, &BoardLink::onDatagram);
	}
	else
	{
		m_listenError = QStringLiteral("Порт UDP %1 занят: %2").arg(BoardProtocol::AnnouncePort).arg(m_socket->errorString());
	}

	auto timer = new QTimer(this);
	connect(timer, &QTimer::timeout, this, &BoardLink::tick);
	timer->start(2000);
}


void BoardLink::onDatagram()
{
	bool added = false;
	while (m_socket->hasPendingDatagrams())
	{
		QNetworkDatagram datagram = m_socket->receiveDatagram(512);
		BoardProtocol::Announce announce;
		if (BoardProtocol::parseAnnounce(datagram.data(), announce) == false)
		{
			continue;
		}

		bool ok = false;
		auto address = QHostAddress(datagram.senderAddress().toIPv4Address(&ok));
		if (ok == false)
		{
			continue;
		}
		const auto ip = address.toString();

		// доска сменила IP (другая сеть Wi-Fi, раздача): та же доска, старую запись убираем
		if (announce.id.isEmpty() == false)
		{
			for (auto it = m_boards.begin(); it != m_boards.end();)
			{
				it = (it->id == announce.id && it.key() != ip) ? m_boards.erase(it) : std::next(it);
			}
		}

		auto it = m_boards.find(ip);
		if (it == m_boards.end())
		{
			it = m_boards.insert(ip, Board{});
			it->ip = ip;
			added = true;
		}
		it->port = announce.port;
		it->flags = announce.flags;
		it->android = announce.android;
		it->name = announce.name;
		it->id = announce.id;
		it->seen = QDateTime::currentDateTime();
	}
	if (added)
	{
		emit changed();
	}
}


void BoardLink::tick()
{
	// пропажа и возвращение тоже меняют вид карточек
	emit changed();
}


QList<Board> BoardLink::boards() const
{
	QList<Board> list = m_boards.values();
	std::sort(list.begin(), list.end(), [this](const Board& a, const Board& b) {
		return QString::localeAwareCompare(title(a), title(b)) < 0;
	});
	return list;
}


bool BoardLink::find(const QString& ip, Board& out) const
{
	const auto it = m_boards.constFind(ip);
	if (it == m_boards.constEnd())
	{
		return false;
	}
	out = *it;
	return true;
}


BoardLink::State BoardLink::state(const Board& board) const
{
	if (board.isLost())
	{
		return {QStringLiteral("offline"), QStringLiteral("Нет сигнала больше 10 секунд")};
	}
	if (board.error.isEmpty() == false)
	{
		return {QStringLiteral("failed"), board.error};
	}
	if (board.flags.contains(QLatin1Char('c')) == false)
	{
		return {QStringLiteral("waiting"), QStringLiteral("Нет картинки: на устройстве нажмите «Начать» в запросе записи экрана")};
	}
	if (board.flags.contains(QLatin1Char('a')) == false)
	{
		return {QStringLiteral("waiting"), QStringLiteral("Управление выключено: на устройстве откройте «Удалённое управление»")};
	}
	return {QStringLiteral("online"), QStringLiteral("На связи")};
}


QString BoardLink::title(const Board& board) const
{
	const auto alias = loadMeta().value(board.key()).toObject().value(QStringLiteral("alias")).toString();
	if (alias.isEmpty() == false)
	{
		return alias;
	}
	const auto [number, room] = BoardProtocol::plate(board.name);
	return number.isEmpty() ? board.name : QStringLiteral("%1 %2").arg(room.isEmpty() ? QStringLiteral("Кабинет") : room, number);
}


QString BoardLink::alias(const Board& board) const
{
	return loadMeta().value(board.key()).toObject().value(QStringLiteral("alias")).toString();
}


QString BoardLink::stateTitle(const QString& kind)
{
	return kind == QLatin1String("online") ? QStringLiteral("Онлайн")
		   : (kind == QLatin1String("waiting") || kind == QLatin1String("failed")) ? QStringLiteral("Проблема")
		   : QStringLiteral("Офлайн");
}


QString BoardLink::group(const Board& board) const
{
	return loadMeta().value(board.key()).toObject().value(QStringLiteral("group")).toString();
}


void BoardLink::rename(const Board& board, const QString& alias, const QString& group)
{
	auto meta = loadMeta();
	const auto a = alias.trimmed().left(40);
	const auto g = group.trimmed().left(30);
	if (a.isEmpty() && g.isEmpty())
	{
		meta.remove(board.key());
	}
	else
	{
		meta.insert(board.key(), QJsonObject{{QStringLiteral("alias"), a}, {QStringLiteral("group"), g}});
	}

	QDir().mkpath(BoardProtocol::directory());
	QSaveFile file(metaPath());
	if (file.open(QIODevice::WriteOnly))
	{
		file.write(QJsonDocument(meta).toJson(QJsonDocument::Compact));
		file.commit();
	}
	emit changed();
}


QString BoardLink::friendly(const QString& raw) const
{
	if (raw.contains(QLatin1String("bad key")))
	{
		return QStringLiteral("Не настроено: устройство не знает ключ этого ПК");
	}
	if (raw.contains(QLatin1String("no capture")))
	{
		return QStringLiteral("Нет картинки: на устройстве нажмите «Начать» в запросе записи экрана");
	}
	return raw;
}


void BoardLink::get(const QString& ip, const QString& path, QMap<QString, QString> params, int timeoutMs, Reply done)
{
	Board board;
	if (find(ip, board) == false)
	{
		done({}, QStringLiteral("Устройство не найдено. Возможно, оно пропало из сети."));
		return;
	}

	// номер растёт строго: доска отвергает повторы и запросы старше 2 минут от последнего
	const auto now = std::chrono::duration_cast<std::chrono::microseconds>(
						 std::chrono::system_clock::now().time_since_epoch()).count();
	m_lastNumber = std::max<qint64>(m_lastNumber + 1, now);

	const auto query = BoardProtocol::queryString(BoardProtocol::signed_(path, params, m_key, m_lastNumber));
	const auto url = QUrl::fromEncoded(QStringLiteral("http://%1:%2%3?").arg(ip).arg(board.port).arg(path).toLatin1() + query);
	fetch(url, timeoutMs, [this, done = std::move(done)](const QByteArray& body, int status) {
		if (status == 200)
		{
			done(body, QString());
			return;
		}
		auto error = status != 0 ? friendly(QString::fromUtf8(body).trimmed()) : QStringLiteral("Устройство не отвечает");
		if (error.isEmpty())
		{
			error = QStringLiteral("HTTP %1").arg(status);
		}
		done({}, error);
	});
}


void BoardLink::fetch(const QUrl& url, int timeoutMs, std::function<void(const QByteArray&, int status)> done)
{
	QNetworkRequest request(url);
	request.setTransferTimeout(timeoutMs);
	auto reply = m_network->get(request);
	connect(reply, &QNetworkReply::finished, this, [reply, done = std::move(done)]() {
		reply->deleteLater();
		const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
		done(reply->readAll(), status);
	});
}


void BoardLink::pair(const QString& ip, const QString& code, Reply done)
{
	Board board;
	if (find(ip, board) == false)
	{
		done({}, QStringLiteral("Устройство не найдено. Возможно, оно пропало из сети."));
		return;
	}

	QString digits = code;
	digits.remove(QRegularExpression(QStringLiteral("\\s")));
	if (QRegularExpression(QStringLiteral("^\\d{6}$")).match(digits).hasMatch() == false)
	{
		done({}, QStringLiteral("Введите 6 цифр кода с экрана устройства."));
		return;
	}

	const auto query = BoardProtocol::queryString({{QStringLiteral("code"), digits}, {QStringLiteral("k"), m_key}});
	const auto url = QUrl::fromEncoded(QStringLiteral("http://%1:%2/pair?").arg(ip).arg(board.port).toLatin1() + query);
	// shortcut (как у CaspianScreen.exe): ключ в этом единственном запросе идёт открытым текстом, его защищают только
	// код на экране доски и 10 минут; в недоверенной сети подключайте по ADB
	fetch(url, 5000, [this, ip, done = std::move(done)](const QByteArray& body, int status) {
		if (status == 200)
		{
			forgetError(ip);
			done(body, QString());
			return;
		}
		if (status == 0)
		{
			done({}, QStringLiteral("Устройство не отвечает"));
			return;
		}

		const auto text = QString::fromUtf8(body).trimmed();
		static const QMap<QString, QString> known{
			{QStringLiteral("bad code"), QStringLiteral("Неверный код. Сверьте цифры с экраном устройства.")},
			{QStringLiteral("pairing off"), QStringLiteral("На устройстве нет действующего кода: откройте там «Удалённое управление» → «Показать код».")},
			{QStringLiteral("bad key format"), QStringLiteral("Ключ администратора повреждён: удалите admin_key.txt и перезапустите программу.")},
			{QStringLiteral("bad key"), QStringLiteral("На устройстве старая версия CaspianScreen без подключения по коду: обновите приложение или подключите по ADB.")}};
		done({}, known.value(text, text.isEmpty() ? QStringLiteral("HTTP %1").arg(status) : text));
	});
}


void BoardLink::forgetError(const QString& ip)
{
	const auto it = m_boards.find(ip);
	if (it != m_boards.end() && it->error.isEmpty() == false)
	{
		it->error.clear();
		emit changed();
	}
}


void BoardLink::shot(const QString& ip, int width, Reply done)
{
	get(ip, QStringLiteral("/shot"), {{QStringLiteral("w"), QString::number(qBound(64, width, 1920))}}, 3000,
		[this, ip, done = std::move(done)](const QByteArray& body, const QString& error) {
			const auto it = m_boards.find(ip);
			if (it != m_boards.end())
			{
				const bool changedState = it->error != error;
				it->error = error;
				if (changedState)
				{
					emit changed();
				}
			}
			done(body, error);
		});
}


QString BoardLink::build(const QVariantMap& command, QMap<QString, QString>& params)
{
	const auto c = command.value(QStringLiteral("c")).toString();
	params.clear();

	if (command.contains(QStringLiteral("x")) && (c == QLatin1String("tap") || c == QLatin1String("swipe")))
	{
		// касание и свайп: координаты 0..1 внутри картинки экрана
		params.insert(QStringLiteral("c"), c);
		for (const char* name : {"x", "y", "x2", "y2", "ms"})
		{
			if (command.contains(QLatin1String(name)))
			{
				params.insert(QLatin1String(name), command.value(QLatin1String(name)).toString());
			}
		}
		return {};
	}
	if (SimpleCommands.contains(c))
	{
		params.insert(QStringLiteral("c"), c);
		return {};
	}
	if (c == QLatin1String("text") || c == QLatin1String("type"))
	{
		// text заменяет содержимое поля, type вставляет у курсора (клавиатура ПК)
		params.insert(QStringLiteral("c"), c);
		params.insert(QStringLiteral("t"), command.value(QStringLiteral("t")).toString().left(2000));
		return {};
	}
	if (c == QLatin1String("key"))
	{
		static const QStringList keys{QStringLiteral("Backspace"), QStringLiteral("Delete"), QStringLiteral("Enter"), QStringLiteral("Tab"),
									  QStringLiteral("Escape"), QStringLiteral("ArrowLeft"), QStringLiteral("ArrowRight"),
									  QStringLiteral("Home"), QStringLiteral("End")};	// те же в ControlService.kt
		const auto key = command.value(QStringLiteral("k")).toString();
		if (keys.contains(key) == false)
		{
			return QStringLiteral("Неизвестная клавиша");
		}
		params.insert(QStringLiteral("c"), c);
		params.insert(QStringLiteral("kc"), key);
		return {};
	}
	if (c == QLatin1String("vol") || c == QLatin1String("bright"))
	{
		params.insert(QStringLiteral("c"), c);
		params.insert(QStringLiteral("v"), QString::number(qBound(0, command.value(QStringLiteral("v")).toInt(), 100)));
		return {};
	}
	if (c == QLatin1String("open"))
	{
		auto url = command.value(QStringLiteral("u")).toString().trimmed();
		if (url.isEmpty() == false && QRegularExpression(QStringLiteral("^[a-z][a-z0-9+.-]*:"), QRegularExpression::CaseInsensitiveOption).match(url).hasMatch() == false)
		{
			url = QStringLiteral("https://") + url;
		}
		if (QRegularExpression(QStringLiteral(R"(^https?://\S+$)"), QRegularExpression::CaseInsensitiveOption).match(url).hasMatch() == false ||
			url.size() > 2000)
		{
			return QStringLiteral("Введите адрес сайта, например school.ru или https://school.ru/page.");
		}
		params.insert(QStringLiteral("c"), c);
		params.insert(QStringLiteral("u"), url);
		return {};
	}
	if (c == QLatin1String("launch"))
	{
		const auto package = command.value(QStringLiteral("p")).toString();
		if (QRegularExpression(QStringLiteral(R"(^[A-Za-z][\w.]{1,200}$)")).match(package).hasMatch() == false)
		{
			return QStringLiteral("Выберите приложение из списка.");
		}
		params.insert(QStringLiteral("c"), c);
		params.insert(QStringLiteral("p"), package);
		return {};
	}
	if (c == QLatin1String("msgclear"))
	{
		params.insert(QStringLiteral("c"), QStringLiteral("msg"));
		params.insert(QStringLiteral("t"), QString());
		return {};
	}
	if (c == QLatin1String("msg"))
	{
		const auto text = command.value(QStringLiteral("t")).toString().trimmed().left(300);
		if (text.isEmpty())
		{
			return QStringLiteral("Введите текст сообщения.");
		}
		params.insert(QStringLiteral("c"), c);
		params.insert(QStringLiteral("t"), text);
		params.insert(QStringLiteral("min"), QString::number(qBound(0, command.value(QStringLiteral("min")).toInt(), 600)));
		return {};
	}
	return QStringLiteral("Неизвестная команда");
}


void BoardLink::command(const QString& ip, const QVariantMap& command, Reply done)
{
	QMap<QString, QString> params;
	if (const auto error = build(command, params); error.isEmpty() == false)
	{
		done({}, error);
		return;
	}
	get(ip, QStringLiteral("/cmd"), params, 8000, std::move(done));
}


void BoardLink::state(const QString& ip, std::function<void(const QJsonObject&, const QString&)> done)
{
	get(ip, QStringLiteral("/state"), {}, 4000, [done = std::move(done)](const QByteArray& body, const QString& error) {
		done(error.isEmpty() ? QJsonDocument::fromJson(body).object() : QJsonObject(), error);
	});
}


void BoardLink::apps(const QString& ip, std::function<void(const QJsonArray&, const QString&)> done)
{
	get(ip, QStringLiteral("/apps"), {}, 8000, [done = std::move(done)](const QByteArray& body, const QString& error) {
		done(error.isEmpty() ? QJsonDocument::fromJson(body).array() : QJsonArray(), error);
	});
}


void BoardLink::linkTest(const QString& ip, std::function<void(const LinkTest&)> done)
{
	struct Run
	{
		QList<int> rtts;
		int lost = 0;
		int step = 0;
	};
	auto run = std::make_shared<Run>();
	auto next = std::make_shared<std::function<void()>>();
	*next = [this, ip, run, next, done = std::move(done)]() {
		if (run->step < 10)
		{
			++run->step;
			auto timer = std::make_shared<QElapsedTimer>();
			timer->start();
			get(ip, QStringLiteral("/ping"), {{QStringLiteral("kb"), QStringLiteral("0")}}, 2000,
				[run, next, timer](const QByteArray&, const QString& error) {
					if (error.isEmpty())
					{
						run->rtts.append(int(timer->elapsed()));
					}
					else
					{
						++run->lost;
					}
					(*next)();
				});
			return;
		}

		auto timer = std::make_shared<QElapsedTimer>();
		timer->start();
		get(ip, QStringLiteral("/ping"), {{QStringLiteral("kb"), QStringLiteral("1024")}}, 20000,
			[run, timer, done](const QByteArray& body, const QString& error) {
				LinkTest result;
				result.lost = run->lost;
				if (run->rtts.isEmpty() == false)
				{
					result.rttMin = *std::min_element(run->rtts.begin(), run->rtts.end());
					result.rttMax = *std::max_element(run->rtts.begin(), run->rtts.end());
					result.rttAverage = std::accumulate(run->rtts.begin(), run->rtts.end(), 0) / int(run->rtts.size());
				}
				if (error.isEmpty() && timer->elapsed() > 0)
				{
					result.mbps = std::round(body.size() * 8.0 / (timer->elapsed() / 1000.0) / 1e6 * 10) / 10;
				}

				const bool known = result.mbps >= 0;
				result.verdict = run->rtts.isEmpty() ? QStringLiteral("Связи нет")
								 : (result.lost >= 3 || (known && result.mbps < 2) || result.rttAverage > 150)
								   ? QStringLiteral("Плохо: картинка будет рваться")
								 : (result.lost > 0 || (known && result.mbps < 8) || result.rttAverage > 60)
								   ? QStringLiteral("Терпимо: возможны рывки")
								 : QStringLiteral("Хорошо");
				done(result);
			});
	};
	(*next)();
}
