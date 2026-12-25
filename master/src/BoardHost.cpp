// SPDX-License-Identifier: GPL-2.0-or-later

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QProcess>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>

#include "BoardHost.h"
#include "BoardLink.h"


namespace
{

constexpr int StartWaitSeconds = 25;

QString savedFile()
{
	return BoardProtocol::directory() + QStringLiteral("/master-exe.txt");
}

QString read(const QString& path)
{
	QFile file(path);
	return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()).trimmed() : QString();
}

}


BoardHost::BoardHost(QObject* parent) :
	QObject(parent),
	m_network(new QNetworkAccessManager(qApp)),		// переживает окно: «закрыть окно сопряжения» уходит уже после его закрытия
	m_timer(new QTimer(this))
{
	m_timer->setInterval(1000);
	connect(m_timer, &QTimer::timeout, this, &BoardHost::poll);
}


QString BoardHost::urlFile()
{
	return BoardProtocol::directory() + QStringLiteral("/window.url");
}


bool BoardHost::castOnly()
{
	return QFileInfo::exists(QCoreApplication::applicationDirPath() + QStringLiteral("/caspian-host.exe"));
}


QString BoardHost::exePath()
{
	const auto here = QCoreApplication::applicationDirPath();
	// новый сервер трансляции рядом с Master важнее прежней программы, выбранной когда-то вручную
	const auto native = here + QStringLiteral("/caspian-host.exe");
	if (QFileInfo::exists(native))
	{
		return native;
	}
	const auto saved = read(savedFile());
	if (saved.isEmpty() == false && QFileInfo::exists(saved))
	{
		return saved;
	}
	const QString candidates[] = {
		here + QStringLiteral("/CaspianScreen.exe"),
		here + QStringLiteral("/CaspianScreen/CaspianScreen.exe"),
		here + QStringLiteral("/../CaspianScreen/CaspianScreen.exe"),
		qEnvironmentVariable("ProgramFiles") + QStringLiteral("/CaspianScreen/CaspianScreen.exe"),
		qEnvironmentVariable("LOCALAPPDATA") + QStringLiteral("/Programs/CaspianScreen/CaspianScreen.exe"),
	};
	for (const auto& candidate : candidates)
	{
		if (QFileInfo::exists(candidate))
		{
			return QDir::cleanPath(candidate);
		}
	}
	return {};
}


void BoardHost::setExePath(const QString& path)
{
	QDir().mkpath(BoardProtocol::directory());
	QFile file(savedFile());
	if (file.open(QIODevice::WriteOnly | QIODevice::Truncate))
	{
		file.write(path.toUtf8());
	}
}


bool BoardHost::readUrl()
{
	// http://127.0.0.1:51835/?t=<токен этого запуска>
	const QUrl url(read(urlFile()));
	const auto token = QUrlQuery(url).queryItemValue(QStringLiteral("t"));
	if (url.isValid() == false || url.host().isEmpty() || token.isEmpty())
	{
		return false;
	}
	m_base = QStringLiteral("http://%1:%2").arg(url.host()).arg(url.port(80));
	m_token = token;
	return true;
}


void BoardHost::request(const QString& path, const QByteArray& body, std::function<void(const QJsonObject&, const QString&)> done, int timeoutMs)
{
	QNetworkRequest req{QUrl(m_base + path)};
	req.setRawHeader("X-Token", m_token.toUtf8());
	req.setTransferTimeout(timeoutMs);
	QNetworkReply* reply;
	if (body.isNull())
	{
		reply = m_network->get(req);
	}
	else
	{
		req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
		reply = m_network->post(req, body);
	}
	QPointer<BoardHost> self(this);
	connect(reply, &QNetworkReply::finished, this, [self, reply, done]() {
		reply->deleteLater();
		if (self.isNull())
		{
			return;
		}
		const auto data = reply->readAll();
		const auto json = QJsonDocument::fromJson(data).object();
		if (reply->error() != QNetworkReply::NoError && json.isEmpty())
		{
			done({}, reply->errorString());
		}
		else if (json.contains(QStringLiteral("error")))
		{
			done({}, json.value(QStringLiteral("error")).toString());
		}
		else
		{
			done(json, QString());
		}
	});
}


void BoardHost::call(const QString& path, const QByteArray& body, std::function<void(const QJsonObject&, const QString&)> done, int timeoutMs)
{
	request(path, body, std::move(done), timeoutMs);
}


void BoardHost::callRaw(const QString& path, const QByteArray& body, std::function<void(const QByteArray&, const QString&)> done, int timeoutMs)
{
	QNetworkRequest req{QUrl(m_base + path)};
	req.setRawHeader("X-Token", m_token.toUtf8());
	req.setTransferTimeout(timeoutMs);
	req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
	auto reply = m_network->post(req, body);
	QPointer<BoardHost> self(this);
	connect(reply, &QNetworkReply::finished, this, [self, reply, done]() {
		reply->deleteLater();
		if (self.isNull())
		{
			return;
		}
		const auto data = reply->readAll();
		if (reply->header(QNetworkRequest::ContentTypeHeader).toString().startsWith(QLatin1String("image/")))
		{
			done(data, QString());
			return;
		}
		const auto json = QJsonDocument::fromJson(data).object();
		const auto error = json.value(QStringLiteral("error")).toString();
		done({}, error.isEmpty() ? (reply->error() != QNetworkReply::NoError ? reply->errorString() : QStringLiteral("Программа трансляции не ответила.")) : error);
	});
}


void BoardHost::begin(bool pairing)
{
	m_pairing = pairing;
	m_running = true;
	m_problem.clear();
	m_attempts = 0;
	m_state = {};
	emit changed();
	connectNow();
}


void BoardHost::connectNow()
{
	if (m_running == false)
	{
		return;
	}
	QPointer<BoardHost> self(this);
	const auto retry = [self]() {
		if (self.isNull() || self->m_running == false)
		{
			return;
		}
		if (self->m_launched == false)
		{
			const auto exe = exePath();
			if (exe.isEmpty())
			{
				self->fail(QStringLiteral("Не найдена программа трансляции (caspian-host.exe или CaspianScreen.exe). Положите её рядом с veyon-master.exe или выберите файл."));
				return;
			}
			self->m_launched = QProcess::startDetached(exe, {QStringLiteral("--service")}, QFileInfo(exe).absolutePath());
			if (self->m_launched == false)
			{
				self->fail(QStringLiteral("Не удалось запустить %1.").arg(QDir::toNativeSeparators(exe)));
				return;
			}
		}
		if (++self->m_attempts > StartWaitSeconds * 2)
		{
			self->fail(QStringLiteral("Программа трансляции запущена, но не отвечает. Перезайдите в Windows и повторите."));
			return;
		}
		QTimer::singleShot(500, self, [self]() { self->connectNow(); });
	};
	if (readUrl() == false)
	{
		retry();
		return;
	}
	request(QStringLiteral("/api/host"), {}, [self, retry](const QJsonObject& host, const QString& error) {
		if (self.isNull() || self->m_running == false)
		{
			return;
		}
		if (error.isEmpty() == false || host.value(QStringLiteral("available")).toBool() == false)
		{
			// файл мог остаться от прошлого запуска: программа ещё стартует
			retry();
			return;
		}
		self->apply(host);
		if (self->m_pairing == false)
		{
			return;
		}
		if (self->m_state.open == false)
		{
			self->open();
		}
		self->m_timer->start();
	});
}


void BoardHost::open()
{
	if (m_opening)
	{
		return;
	}
	m_opening = true;
	QPointer<BoardHost> self(this);
	request(QStringLiteral("/api/host/pair/open"), QByteArrayLiteral("{}"), [self](const QJsonObject&, const QString& error) {
		if (self.isNull())
		{
			return;
		}
		self->m_opening = false;
		if (error.isEmpty() == false)
		{
			self->fail(error);
			return;
		}
		self->poll();
	});
}


void BoardHost::poll()
{
	if (m_running == false || m_deciding)
	{
		return;
	}
	QPointer<BoardHost> self(this);
	request(QStringLiteral("/api/host"), {}, [self](const QJsonObject& host, const QString& error) {
		if (self.isNull() || self->m_running == false)
		{
			return;
		}
		if (error.isEmpty())
		{
			self->apply(host);
		}
		else
		{
			// программу закрыли: попробовать запустить снова
			self->m_state.ready = false;
			self->m_timer->stop();
			self->m_launched = false;
			self->m_attempts = 0;
			emit self->changed();
			self->connectNow();
		}
	});
}


void BoardHost::apply(const QJsonObject& host)
{
	const auto pairing = host.value(QStringLiteral("pairing")).toObject();
	State next;
	next.ready = true;
	next.name = host.value(QStringLiteral("name")).toString();
	next.ip = host.value(QStringLiteral("ip")).toString();
	next.port = host.value(QStringLiteral("port")).toInt();
	next.open = pairing.value(QStringLiteral("open")).toBool();
	next.code = pairing.value(QStringLiteral("code")).toString();
	next.secondsLeft = qMax(0, qRound(pairing.value(QStringLiteral("expires")).toDouble() - host.value(QStringLiteral("now")).toDouble()));
	const auto pending = pairing.value(QStringLiteral("pending")).toObject();
	if (pending.isEmpty() == false)
	{
		next.hasRequest = true;
		next.request = {pending.value(QStringLiteral("pair_id")).toString(), pending.value(QStringLiteral("name")).toString(),
						pending.value(QStringLiteral("model")).toString(), pending.value(QStringLiteral("ip")).toString(),
						pending.value(QStringLiteral("app")).toString(), pending.value(QStringLiteral("sas")).toString()};
	}
	m_state = next;
	m_problem.clear();
	emit changed();
}


void BoardHost::fail(const QString& text)
{
	m_state = {};
	m_problem = text;
	m_timer->stop();
	emit changed();
}


void BoardHost::renew()
{
	if (m_state.ready)
	{
		open();
	}
	else
	{
		begin();
	}
}


void BoardHost::approve()
{
	if (m_state.hasRequest == false)
	{
		return;
	}
	const auto id = m_state.request.id;
	const auto name = m_state.request.name;
	m_deciding = true;
	QPointer<BoardHost> self(this);
	request(QStringLiteral("/api/host/pair/approve"), QJsonDocument(QJsonObject{{QStringLiteral("pair_id"), id}}).toJson(QJsonDocument::Compact),
			[self, name](const QJsonObject&, const QString& error) {
		if (self.isNull())
		{
			return;
		}
		self->m_deciding = false;
		if (error.isEmpty())
		{
			emit self->paired(name);
		}
		else
		{
			self->m_problem = error;
			self->poll();
			emit self->changed();
		}
	});
}


void BoardHost::deny()
{
	if (m_state.hasRequest == false)
	{
		return;
	}
	m_deciding = true;
	QPointer<BoardHost> self(this);
	request(QStringLiteral("/api/host/pair/deny"), QJsonDocument(QJsonObject{{QStringLiteral("pair_id"), m_state.request.id}}).toJson(QJsonDocument::Compact),
			[self](const QJsonObject&, const QString&) {
		if (self.isNull())
		{
			return;
		}
		self->m_deciding = false;
		self->open();	// отклонили: прежний код сгорел, нужен новый
	});
}


void BoardHost::end()
{
	m_timer->stop();
	if (m_running && m_state.ready && m_state.open)
	{
		QNetworkRequest req{QUrl(m_base + QStringLiteral("/api/host/pair/close"))};
		req.setRawHeader("X-Token", m_token.toUtf8());
		req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
		req.setTransferTimeout(3000);
		const auto reply = m_network->post(req, QByteArrayLiteral("{}"));
		connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
	}
	m_running = false;
}
