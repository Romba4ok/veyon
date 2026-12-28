#include "HostServer.h"
#include <QNetworkInterface>

#include <winsock2.h>
#include <ws2tcpip.h>

#include "AudioCapture.h"
#include "Capture.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QDateTime>
#include <QElapsedTimer>

using HostCore::Deny;

namespace
{
const char* Version = "2.0.0";
QByteArray jsonBytes(const QJsonObject& o) { return QJsonDocument(o).toJson(QJsonDocument::Compact); }
}

static std::atomic<int> g_dryRecords{0}; // записей ввода, «отправленных» в режиме проверки

// CASPIAN_CTL_DRY=1: события разбираются и считаются, но мышь и клавиатура этого ПК не трогаются (проверки)
static Input::Controller::Sender inputSender()
{
	if (!qEnvironmentVariableIsSet("CASPIAN_CTL_DRY"))
		return {};
	return [](const std::vector<INPUT>& r) {
		g_dryRecords += int(r.size());
		return int(r.size());
	};
}

HostServer::HostServer(const QString& dataDir, const QString& sharedDir) : m_dir(dataDir), m_input(inputSender())
{
	QDir().mkpath(m_dir);
	m_host.reset(new HostCore::Host(
		sharedDir, [this](const QString& kind, const QString& text) { log(QStringLiteral("[%1] %2").arg(kind, text)); }, [this] { return name(); }));
	m_stream.reset(new Stream(m_dir, [this](const QString& t) { log(t); }));
	m_caster.reset(new Caster(*m_host, *m_stream, [this](const QString& t) { log(t); }));
}

HostServer::~HostServer() { stop(); }

void HostServer::setHardware(bool on)
{
	m_stream->setHardware(on);
}

void HostServer::log(const QString& text)
{
	QMutexLocker l(&m_logM);
	const QString path = m_dir + "/log.txt";
	QFile f(path);
	if (f.size() > (2 << 20))
	{
		QFile::remove(path + ".1");
		f.rename(path + ".1");
	}
	QFile out(path);
	if (out.open(QIODevice::Append))
		out.write((QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss ") + text.left(4000) + "\n").toUtf8());
}

QString HostServer::name() const
{
	QFile f(m_dir + "/name.txt");
	if (f.open(QIODevice::ReadOnly))
	{
		const QString n = QString::fromUtf8(f.readAll()).trimmed().left(40);
		if (!n.isEmpty())
			return n;
	}
	char buf[256] = {};
	gethostname(buf, sizeof buf);
	return QString::fromLocal8Bit(buf);
}

QString HostServer::lanIp() const
{
	SOCKET s = socket(AF_INET, SOCK_DGRAM, 0);
	QString ip = "127.0.0.1";
	sockaddr_in a{};
	a.sin_family = AF_INET;
	a.sin_port = htons(1);
	inet_pton(AF_INET, "10.255.255.255", &a.sin_addr);
	if (connect(s, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0) // пакет не уходит, просто выбирает интерфейс
	{
		sockaddr_in l{};
		int len = sizeof l;
		getsockname(s, reinterpret_cast<sockaddr*>(&l), &len);
		char b[64] = {};
		inet_ntop(AF_INET, &l.sin_addr, b, sizeof b);
		ip = QString::fromLatin1(b);
	}
	closesocket(s);
	return ip;
}

int HostServer::start(int firstPort, int udpPort)
{
	m_udpPort = udpPort;
	WSADATA d;
	WSAStartup(MAKEWORD(2, 2), &d);
	// сначала UDP: занят — значит копия уже работает
	SOCKET u = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	sockaddr_in a{};
	a.sin_family = AF_INET;
	a.sin_port = htons(u_short(udpPort));
	a.sin_addr.s_addr = htonl(INADDR_ANY);
	if (bind(u, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0)
	{
		closesocket(u);
		if (!m_failLogged)
			log(QStringLiteral("порт поиска UDP %1 занят: показ уже ведёт другая учётная запись или программа; жду").arg(udpPort));
		m_failLogged = true;
		return 0;
	}
	m_udp = u;
	m_failLogged = false;
	m_host->reload();
	Audio::restorePc(m_dir + "/muted.flag"); // прошлую копию могли убить, пока колонки были заглушены
	m_port = m_boards.listen(firstPort, 20, true, [this](Http::Conn& c) { board(c); }, 16);
	if (!m_port)
	{
		log("не нашёл свободный TCP-порт");
		closesocket(u);
		return 0;
	}
	m_token = QString::fromLatin1(QByteArray::number(QRandomGenerator::system()->generate64(), 16) + QByteArray::number(QRandomGenerator::system()->generate64(), 16));
	const int lp = m_local.listen(8890, 40, false, [this](Http::Conn& c) { local(c); }, 32);
	if (lp)
	{
		m_localUrl = QStringLiteral("http://127.0.0.1:%1/?t=%2").arg(lp).arg(m_token);
		QFile f(m_dir + "/window.url");
		if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
			f.write(m_localUrl.toUtf8());
	}
	m_run = true;
	m_udpThread = std::thread([this] { announce(); });
	log(QStringLiteral("слушаю TCP %1, UDP %2 (caspian-host %3)").arg(m_port).arg(udpPort).arg(Version));
	return m_port;
}

void HostServer::stop()
{
	if (!m_run.exchange(false))
		return;
	m_host->ctlEnd({}, {}, QStringLiteral("показ ушёл в другую учётную запись"));
	m_stream->closeAll();
	m_caster->forget();
	closesocket(m_udp);
	if (m_udpThread.joinable())
		m_udpThread.join();
	m_boards.stop();
	m_local.stop();
	QFile::remove(m_dir + "/window.url");
}

void HostServer::announce()
{
	char buf[64];
	while (m_run)
	{
		sockaddr_in from{};
		int len = sizeof from;
		const int n = recvfrom(m_udp, buf, sizeof buf, 0, reinterpret_cast<sockaddr*>(&from), &len);
		if (n <= 0)
		{
			if (!m_run)
				break;
			continue; // Windows отдаёт ConnectionReset, если доска исчезла до ответа
		}
		const QByteArray q(buf, n);
		QByteArray reply;
		if (q == "SCREENCAST?")
			reply = "SCREENCAST:" + QByteArray::number(m_port) + ":" + name().toUtf8();
		else if (q == "SCREENCAST2?")
			reply = "CSHOST2:" + QByteArray::number(m_port) + ":" + m_host->hostId().toLatin1() + ":" + (m_host->pairingOpen() ? "p" : "") + ":" + name().toUtf8();
		if (!reply.isEmpty())
			sendto(m_udp, reply.constData(), int(reply.size()), 0, reinterpret_cast<sockaddr*>(&from), len);
	}
}

void HostServer::tick()
{
	try
	{
		m_host->sweep();
	}
	catch (...)
	{
	}
	m_stream->tick();
	m_caster->tick();
	bool expired = false;
	{
		QMutexLocker l(&m_pcM);
		expired = !m_pcToken.isEmpty() && QDateTime::currentMSecsSinceEpoch() - m_pcRenewed > 30000;
	}
	if (expired)
	{
		log(QStringLiteral("показ на ПК снят: Master 30 с не продлевал его"));
		stopPc();
	}
}

void HostServer::stopPc()
{
	// источник, выбранный для «Демонстрации», только на время показа
	if (m_stream->hasTemporarySource())
	{
		m_stream->clearTemporarySource();
		log(QStringLiteral("показ на ПК закончен, источник снова: %1").arg(m_stream->sourceText()));
	}
	QSet<QString> devs;
	{
		QMutexLocker l(&m_pcM);
		m_pcToken.clear();
		m_relayToken.clear();
		m_pcRelay = false;
		++m_relayGen;
		devs.swap(m_pcDevs);
	}
	for (const auto& d : devs)
		m_stream->closeDevice(d);
	m_relay.closeAll();
}

// ---- маршруты для досок ----

QJsonObject HostServer::auth(Http::Conn& c, const QString& perm, const std::function<QString()>& body)
{
	QMap<QString, QString> params;
	if (!HostCrypto::parseQuery(c.req.query, params))
		throw Deny{403, "bad sig"};
	return m_host->check(c.req.path, params, c.req.peerIp, perm, body, c.req.localIp, c.req.localPort);
}

void HostServer::board(Http::Conn& c)
{
	QElapsedTimer total;
	total.start();
	struct SlowLog
	{
		HostServer* s;
		Http::Conn& c;
		QElapsedTimer& t;
		~SlowLog()
		{
			if (t.elapsed() > 500 && c.req.path != "/stream" && c.req.path != "/stream2" && !c.req.path.startsWith("/update/"))
				s->log(QStringLiteral("медленный запрос %1 %2 — %3 мс").arg(c.req.method, c.req.path).arg(t.elapsed()));
		}
	} slowLog{this, c, total};
	try
	{
		const QString& p = c.req.path;
		if (c.req.method == "POST" && p == "/pcrelay")
			return pcRelay(c);
		if (c.req.method == "GET")
		{
			if (p == "/host/info")
				return info(c);
			if (p == "/stream")
				return stream(c);
			if (p == "/stream2")
				return stream(c, true);
			if (p == "/pcstream")
				return pcStream(c);
			if (p.startsWith("/update/"))
				return apk(c);
			auth(c, {}); // аноним получит 403 unknown device, привязанный — 404
			return c.reply(404, "not found");
		}
		if (c.req.method == "POST")
		{
			if (p == "/pair/begin" || p == "/pair/finish")
			{
				if (c.req.contentLength < 0 || c.req.contentLength > 8192)
					throw Deny{c.req.contentLength < 0 ? 400 : 413, c.req.contentLength < 0 ? "no length" : "too large"};
				m_host->checkIp(c.req.peerIp);
				if (!m_host->pairingOpen())
					throw Deny{403, "pairing off"};
				QJsonParseError e;
				const auto doc = QJsonDocument::fromJson(c.readBody(8192), &e);
				if (e.error != QJsonParseError::NoError || !doc.isObject())
					throw Deny{400, "bad json"};
				const QJsonObject r = p == "/pair/begin" ? m_host->pairBegin(doc.object(), c.req.peerIp) : m_host->pairFinish(doc.object(), c.req.peerIp);
				return c.json(jsonBytes(r));
			}
			if (p == "/ctl/open" || p == "/ctl/events" || p == "/ctl/close")
				return ctl(c);
			auth(c, {});
			c.reply(404, "not found");
			return c.drain(); // иначе закрытие с непрочитанным телом даёт сброс вместо ответа
		}
		c.reply(404, "not found");
	}
	catch (const Deny& d)
	{
		c.reply(d.code, d.text.toUtf8());
		c.drain();
	}
	catch (...)
	{
		c.reply(500, "error");
	}
}

void HostServer::info(Http::Conn& c)
{
	const QJsonObject dev = auth(c, {});
	QMap<QString, QString> q;
	HostCrypto::parseQuery(c.req.query, q);
	static const QRegularExpression hex32("^[0-9a-f]{32}$");
	if (!hex32.match(q.value("c")).hasMatch()) // §2а: без случайного c доска не сможет проверить, что отвечает её ПК
		throw Deny{400, "bad c"};
	QJsonArray features{"view", "audio", "control", "stream2"};
	c.json(jsonBytes({{"host_id", m_host->hostId()}, {"name", name()}, {"version", Version}, {"proto", HostCore::Proto},
					  {"perms", HostCore::castPerms(dev.value("perms"))}, {"expires", dev.value("expires")}, {"blocked", false}, {"streaming", m_stream->streaming()}, {"control_free", m_host->controlFree()},
					  {"x", m_host->mutualX(dev.value("dev_id").toString(), q.value("c"), q.value("a"))},
					  {"features", features}}));
}

// управление ПК с доски (§6-7): тело читается только после проверки подписи по query
// APK раздаётся без подписи (доска качает его обычным GET), но только адресам привязанных досок. Подмена файла
// ничего не даст: Android ставит обновление, только если оно подписано тем же ключом, что и стоящее приложение.
void HostServer::apk(Http::Conn& c)
{
	static const QStringList names = {"CaspianScreen.apk", "CaspianScreen-arm64.apk", "CaspianScreen-x86_64.apk"};
	const QString name = c.req.path.mid(int(strlen("/update/")));
	if (!names.contains(name))
		return c.reply(404, "not found");
	bool known = false;
	for (const auto& v : m_host->devices())
		known = known || (v.toObject().value("last_ip").toString() == c.req.peerIp && !v.toObject().value("blocked").toBool());
	if (!known)
		return c.reply(403, "unknown device");
	QFile f(Caster::apkDir() + "/" + name);
	if (!f.open(QIODevice::ReadOnly))
		return c.reply(404, "no update");
	c.setTimeout(30000);
	const QByteArray head = "HTTP/1.0 200 OK\r\nContent-Type: application/vnd.android.package-archive\r\nContent-Length: " + QByteArray::number(f.size()) +
							"\r\nConnection: close\r\n\r\n";
	if (!c.send(head))
		return;
	qint64 sent = 0;
	while (!f.atEnd())
	{
		const QByteArray b = f.read(64 * 1024);
		if (b.isEmpty() || !c.send(b))
			break;
		sent += b.size();
	}
	log(QStringLiteral("[update] %1 -> %2: %3 из %4 байт").arg(name, c.req.peerIp).arg(sent).arg(f.size()));
}

void HostServer::ctl(Http::Conn& c)
{
	if (c.req.contentLength < 0 || c.req.contentLength > 65536)
		throw Deny{c.req.contentLength < 0 ? 400 : 413, c.req.contentLength < 0 ? "no length" : "too large"};
	QByteArray raw;
	const QJsonObject dev = auth(c, "control", [&] {
		raw = c.readBody(65536);
		return QString::fromLatin1(QCryptographicHash::hash(raw, QCryptographicHash::Sha256).toHex());
	});
	QJsonParseError e;
	const auto doc = QJsonDocument::fromJson(raw, &e);
	if (e.error != QJsonParseError::NoError || !doc.isObject())
		throw Deny{400, "bad json"};
	const QJsonObject data = doc.object();
	const QString d = dev.value("dev_id").toString(), session = data.value("session").toString().left(64);
	if (session.isEmpty())
		throw Deny{400, "no session"};
	const QString& p = c.req.path;
	if (p == "/ctl/open")
	{
		m_host->ctlBegin(d, session, [this](const QString&) {
			log(QStringLiteral("[control] событий ввода применено %1, отброшено %2").arg(m_input.applied()).arg(m_input.dropped()));
			m_input.close();
		});
		const auto r = Capture::sourceInputRect(m_stream->source());
		if (!m_input.open({double(r.x), double(r.y), double(r.w), double(r.h)}))
		{
			m_host->ctlEnd(d, session, "ошибка запуска");
			throw Deny{400, "bad source"};
		}
		// размер транслируемой области: по нему доска считает чёрные поля, даже если плеер не отдал размер картинки
		return c.json(jsonBytes({{"ok", true}, {"session", session}, {"source", QJsonObject{{"w", r.w}, {"h", r.h}}}}));
	}
	if (p == "/ctl/close")
	{
		m_host->ctlEnd(d, session, "закрыт доской");
		return c.json(jsonBytes({{"ok", true}}));
	}
	m_host->throttle(d);
	if (!m_host->ctlTouch(d, session))
		throw Deny{409, "no session"};
	c.json(jsonBytes({{"ok", true}, {"applied", m_input.apply(data.value("events").toArray())}}));
}

void HostServer::stream(Http::Conn& c, bool raw)
{
	const QJsonObject dev = auth(c, "view");
	const QString devId = dev.value("dev_id").toString();
	c.setNoDelay();
	c.setSendBuffer(131072); // маленький буфер отправки: иначе ОС копит мегабайты и картинка отстаёт на секунды
	c.setTimeout(10000);
	auto viewer = m_stream->attach(devId, raw);
	int tok = 0;
	try
	{
		tok = m_host->registerConn(devId, "view", [viewer, this] {
			m_stream->closeDevice(viewer->dev);
		});
	}
	catch (...)
	{
		m_stream->detach(viewer);
		throw;
	}
	if (c.startResponse(200, raw ? "application/x-caspian-frames" : "video/MP2T"))
	{
		static const QByteArray nullTs = QByteArray::fromHex("471fff10") + QByteArray(184, char(0xFF)); // пустой пакет: держит соединение на паузе
		double lastData = 0;
		QByteArray chunk;
		bool closed = false;
		const auto now = [] { return QDateTime::currentMSecsSinceEpoch() / 1000.0; };
		lastData = now();
		for (;;)
		{
			if (!viewer->pop(chunk, 2000, closed))
			{
				if (closed)
					break;
			}
			if (chunk.isEmpty())
			{
				if (raw)
				{
					// пустой кадр type 0: доска видит, что поток жив, даже когда картинка стоит или идёт пауза
					static const QByteArray beat = QByteArray("\0\0", 2) + QByteArray(12, '\0');
					if (!c.send(beat))
						break;
					if (!m_stream->paused() && now() - lastData > 10)
						break;
					continue;
				}
				if (m_stream->paused())
				{
					if (!c.send(nullTs))
						break;
					lastData = now();
				}
				else if (now() - lastData > 10)
					break; // кодер молчит 10 с
				continue;
			}
			lastData = now();
			if (raw)
			{
				if (chunk.size() >= 1 && chunk[0] == 2 && !m_host->allowed(devId, "audio"))
					continue; // без права audio звук не уходит
			}
			else if (!m_host->allowed(devId, "audio"))
				chunk = Ts::stripAudio(chunk); // без права audio звук не уходит
			if (!c.send(chunk))
				break;
			viewer->sent += chunk.size();
		}
	}
	m_host->unregisterConn(tok);
	m_stream->detach(viewer);
}

void HostServer::pcStream(Http::Conn& c)
{
	m_host->checkIp(c.req.peerIp);
	QString token;
	for (const auto& part : c.req.query.split('&'))
	{
		if (part.startsWith("t="))
			token = part.mid(2);
	}
	QString dev;
	bool relay = false;
	{
		QMutexLocker l(&m_pcM);
		if (!sameToken(token, m_pcToken))
			throw Deny{403, "no access"};
		dev = QStringLiteral("pc:") + c.req.peerIp;
		relay = m_pcRelay;
		if (!relay)
			m_pcDevs.insert(dev);
	}
	c.setNoDelay();
	c.setSendBuffer(262144);
	c.setTimeout(10000);
	const auto alive = [this, &token, relay] {
		QMutexLocker l(&m_pcM);
		return m_pcToken == token && m_pcRelay == relay; // сменился показ (свой экран / экран ученика) - переподключиться
	};
	if (relay)
	{
		// экран ученика: кадры из m_relay; пока источник не подключился - пустые кадры, окно ждёт
		auto viewer = m_relay.attach();
		if (c.startResponse(200, "application/x-caspian-frames"))
		{
			QByteArray chunk;
			static const QByteArray beat = QByteArray("\0\0", 2) + QByteArray(12, '\0');
			while (viewer->pop(chunk, 2000) && alive())
			{
				if (!c.send(chunk.isEmpty() ? beat : chunk))
					break;
			}
		}
		m_relay.detach(viewer);
		return;
	}
	auto viewer = m_stream->attach(dev, true);
	if (c.startResponse(200, "application/x-caspian-frames"))
	{
		const auto now = [] { return QDateTime::currentMSecsSinceEpoch() / 1000.0; };
		double lastData = now();
		QByteArray chunk;
		bool closed = false;
		for (;;)
		{
			if (!viewer->pop(chunk, 2000, closed) && closed)
				break;
			if (!alive())
				break; // показ на ПК остановлен
			if (chunk.isEmpty())
			{
				static const QByteArray beat = QByteArray("\0\0", 2) + QByteArray(12, '\0');
				if (!c.send(beat))
					break;
				if (!m_stream->paused() && now() - lastData > 10)
					break;
				continue;
			}
			// звук (кадры 2, AAC) тоже: ученический ПК играет его вместе с картинкой (lab/plugin/CastAudio.h)
			lastData = now();
			if (!c.send(chunk))
				break;
			viewer->sent += chunk.size();
		}
	}
	m_stream->detach(viewer);
}

// сравнение без раннего выхода: по времени ответа ключ не подобрать
bool HostServer::sameToken(const QString& a, const QString& b)
{
	bool same = !b.isEmpty() && a.size() == b.size();
	int diff = 0;
	for (int i = 0; same && i < a.size(); ++i)
		diff |= a[i].unicode() ^ b[i].unicode();
	return same && diff == 0;
}

void HostServer::pcRelay(Http::Conn& c)
{
	m_host->checkIp(c.req.peerIp);
	QString token;
	for (const auto& part : c.req.query.split('&'))
	{
		if (part.startsWith("t="))
			token = part.mid(2);
	}
	int gen = 0;
	{
		QMutexLocker l(&m_pcM);
		if (!m_pcRelay || !sameToken(token, m_relayToken))
			throw Deny{403, "no access"};
		gen = ++m_relayGen; // источник один: прежний (переподключение) отваливается
	}
	m_relay.reset();
	log(QStringLiteral("экран ученика %1 подключён").arg(c.req.peerIp));
	c.setTimeout(15000);
	if (!c.startResponse(200, "text/plain"))
		return;
	const auto alive = [this, gen] {
		QMutexLocker l(&m_pcM);
		return m_pcRelay && m_relayGen == gen;
	};
	QByteArray buf;
	char tmp[65536];
	bool bad = false;
	while (alive())
	{
		const int n = c.readSome(tmp, sizeof(tmp));
		if (n <= 0)
			break;
		buf.append(tmp, n);
		qsizetype off = 0;
		while (buf.size() - off >= 14)
		{
			const auto* h = reinterpret_cast<const uchar*>(buf.constData() + off);
			const quint32 len = quint32(h[2]) | quint32(h[3]) << 8 | quint32(h[4]) << 16 | quint32(h[5]) << 24;
			if (len > 16 * 1024 * 1024 || h[0] > 2)
			{
				bad = true;
				break;
			}
			if (buf.size() - off < 14 + qsizetype(len))
				break;
			if (h[0] == 1 && len > 0)
				m_relay.frame(buf.mid(off, 14 + len), (h[1] & 1) != 0);
			off += 14 + qsizetype(len);
		}
		buf.remove(0, off);
		if (bad)
			break;
	}
	log(bad ? QStringLiteral("экран ученика %1: испорченный поток, отключён").arg(c.req.peerIp)
			: QStringLiteral("экран ученика %1 отключился").arg(c.req.peerIp));
}

// ---- локальный интерфейс (Master / окно): 127.0.0.1, токен в X-Token ----

QJsonObject HostServer::hostState()
{
	QElapsedTimer t;
	t.start();
	auto slow = [&](const char* what) {
		if (t.elapsed() > 300)
			log(QStringLiteral("медленно: %1 — %2 мс").arg(QString::fromLatin1(what)).arg(t.elapsed()));
		t.restart();
	};
	QJsonObject o;
	o["available"] = true;
	o["devices"] = m_host->devices();
	slow("devices");
	o["pairing"] = m_host->pairingState();
	slow("pairing");
	o["now"] = HostCore::Host::now();
	o["name"] = name();
	slow("name");
	o["ip"] = lanIp();
	slow("lanIp");
	o["port"] = m_port;
	o["streaming"] = m_stream->streaming();
	o["viewers"] = m_stream->viewers();
	slow("stream");
	o["source"] = m_stream->sourceText();
	slow("source");
	o["level"] = QString::fromUtf8(Stream::LevelNames[m_stream->level()]);
	o["control"] = m_host->controlState().isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(m_host->controlState());
	if (qEnvironmentVariableIsSet("CASPIAN_CTL_DRY"))
		o["dry_records"] = g_dryRecords.load();
	return o;
}

void HostServer::local(Http::Conn& c)
{
	try
	{
		if (c.req.header("x-token") != m_token)
			return c.reply(403, "forbidden");
		const QString& p = c.req.path;
		QJsonObject body;
		if (c.req.method == "POST" && c.req.contentLength > 0 && c.req.contentLength <= 65536)
			body = QJsonDocument::fromJson(c.readBody(65536)).object();
		auto ok = [&](QJsonObject extra = {}) {
			extra["ok"] = true;
			c.json(jsonBytes(extra));
		};
		const QString dev = body.value("dev_id").toString();
		if (p == "/api/host")
			return c.json(jsonBytes(hostState()));
		if (p == "/api/host/pair/open")
			return ok(m_host->openPairing(body.value("temp_hours").toInt(0)));
		if (p == "/api/host/pair/close")
		{
			m_host->closePairing();
			return ok();
		}
		if (p == "/api/host/pair/approve")
			return ok({{"done", m_host->approve(body.value("pair_id").toString())}});
		if (p == "/api/host/pair/deny")
			return ok({{"done", m_host->deny(body.value("pair_id").toString())}});
		if (p == "/api/host/rename")
		{
			m_host->rename(dev, body.value("name").toString(), body.value("room").toString());
			return ok();
		}
		if (p == "/api/host/block")
		{
			m_host->block(dev, body.value("on").toBool(true));
			return ok();
		}
		if (p == "/api/host/perms")
		{
			QStringList perms;
			for (const auto& v : body.value("perms").toArray())
				perms << v.toString();
			return ok({{"done", m_host->setPerms(dev, perms)}});
		}
		if (p == "/api/host/control/stop")
			return ok({{"done", m_host->ctlEnd({}, {}, QStringLiteral("прекращено на ПК"))}});
		if (p == "/api/host/remove")
		{
			m_host->remove(dev);
			return ok();
		}
		if (p == "/api/host/kick")
		{
			m_host->kick(dev);
			m_stream->closeDevice(dev);
			return ok();
		}
		if (p == "/api/cast")
			return c.json(jsonBytes(m_caster->state()));
		if (p == "/api/cast/start")
		{
			QStringList ids;
			for (const auto& v : body.value("dev_ids").toArray())
				ids << v.toString();
			ids.removeDuplicates();
			return ok({{"results", m_caster->start(ids, m_port)}});
		}
		if (p == "/api/cast/update")
		{
			QStringList ids;
			for (const auto& v : body.value("dev_ids").toArray())
				ids << v.toString();
			ids.removeDuplicates();
			QString version;
			const int build = Caster::apkBuild(&version);
			return ok({{"results", m_caster->update(ids, m_port, build, version)}});
		}
		if (p == "/api/board/shot")
		{
			QByteArray jpeg;
			const QString e = m_caster->boardShot(dev, body.value("w").toInt(960), &jpeg);
			if (!e.isEmpty())
				return c.json(jsonBytes({{"ok", false}, {"error", e}}));
			return c.reply(200, jpeg, QStringLiteral("image/jpeg"));
		}
		if (p == "/api/board/cmd")
		{
			QMap<QString, QString> params;
			const QJsonObject cmd = body.value("cmd").toObject();
			for (auto it = cmd.begin(); it != cmd.end(); ++it)
				params.insert(it.key(), it->isString() ? it->toString() : QString::number(it->toDouble(), 'g', 6));
			const QString e = m_caster->boardCmd(dev, params);
			return c.json(jsonBytes({{"ok", e.isEmpty()}, {"error", e}}));
		}
		if (p == "/api/board/adopt")
		{
			// привязать по ключу Veyon (Master: доски из Configurator, ещё не привязанные к этому ПК)
			const auto r = m_caster->adopt(body.value("ip").toString(), body.value("mac").toString(), m_port, name());
			log(r.value("ok").toBool() ? QStringLiteral("доска %1 привязана по ключу").arg(r.value("ip").toString())
									   : QStringLiteral("привязка по ключу не вышла: %1").arg(r.value("error").toString()));
			return c.json(jsonBytes(r));
		}
		if (p == "/api/board/trust")
		{
			QStringList names;
			const QString e = m_caster->trust(dev, &names);
			return c.json(jsonBytes({{"ok", e.isEmpty()}, {"error", e}, {"keys", QJsonArray::fromStringList(names)}}));
		}
		if (p == "/api/board/adoptkey")
		{
			QString keyName;
			const bool has = Caster::adoptKeyAvailable(&keyName);
			return c.json(jsonBytes({{"available", has}, {"name", keyName}}));
		}
		if (p == "/api/board/wake")
		{
			const QString e = m_caster->wake(dev, body.value("mac").toString().toUpper().remove(QRegularExpression("[^0-9A-F]")), body.value("ip").toString());
			return c.json(jsonBytes({{"ok", e.isEmpty()}, {"error", e}}));
		}
		if (p == "/api/board/state")
		{
			QByteArray json;
			const QString e = m_caster->boardState(dev, &json);
			return c.json(jsonBytes({{"ok", e.isEmpty()}, {"error", e}, {"state", QJsonDocument::fromJson(json).object()}}));
		}
		if (p == "/api/cast/stop")
			return ok({{"results", m_caster->stop(body.value("dev_id").toString())}});
		if (p == "/api/pc/start")
		{
			// relay: true - показ экрана ученика (источник присылает его на /pcrelay), иначе - экран этого ПК
			const bool relay = body.value("relay").toBool();
			QString token, relayToken;
			bool switched = false;
			{
				QMutexLocker l(&m_pcM);
				const auto randomHex = [] {
					QByteArray random(16, 0);
					for (auto& b : random)
						b = char(QRandomGenerator::system()->bounded(256));
					return QString::fromLatin1(random.toHex());
				};
				if (m_pcToken.isEmpty())
					m_pcToken = randomHex();
				switched = m_pcRelay != relay;
				m_pcRelay = relay;
				if (relay && m_relayToken.isEmpty())
					m_relayToken = randomHex();
				if (!relay)
					m_relayToken.clear();
				token = m_pcToken;
				relayToken = m_relayToken;
				m_pcRenewed = QDateTime::currentMSecsSinceEpoch(); // повтор /api/pc/start продлевает показ
			}
			if (switched)
				log(relay ? QStringLiteral("показ на ПК: экран ученика") : QStringLiteral("показ на ПК: экран этого ПК"));
			QJsonArray addresses;
			for (const auto& a : QNetworkInterface::allAddresses())
				if (a.protocol() == QAbstractSocket::IPv4Protocol && !a.isLoopback() && !a.isLinkLocal())
					addresses.append(a.toString());
			QJsonObject answer{{"token", token}, {"port", m_port}, {"addresses", addresses}};
			if (relay)
				answer["relay"] = relayToken;
			return ok(answer);
		}
		if (p == "/api/pc/stop")
		{
			stopPc();
			return ok();
		}
		if (p == "/api/pc")
		{
			QMutexLocker l(&m_pcM);
			int viewers = 0;
			for (const auto& d : m_stream->viewerDevices())
				viewers += d.startsWith("pc:") ? 1 : 0;
			viewers += m_relay.viewers();
			const bool source = m_pcRelay && Relay::now() - m_relay.lastFrame() < 5;
			return c.json(jsonBytes({{"active", !m_pcToken.isEmpty()}, {"viewers", viewers}, {"relay", m_pcRelay}, {"source", source}}));
		}
		if (p == "/api/sources")
		{
			// что можно показать (экраны и окна с миниатюрами) и что выбрано сейчас: окно выбора в Master, как в Discord
			const int thumbW = std::clamp(body.value("thumb").toInt(320), 64, 640);
			const auto src = m_stream->source();
			QJsonArray monitors, windows;
			const auto ms = Capture::monitors();
			for (int i = 0; i < ms.size(); ++i)
				monitors.append(QJsonObject{{"index", i}, {"w", ms[i].w}, {"h", ms[i].h}, {"primary", ms[i].primary},
											{"thumb", QString::fromLatin1(Capture::monitorThumb(ms[i], thumbW).toBase64())}});
			for (const auto& w : Capture::shareableWindows())
				windows.append(QJsonObject{{"hwnd", QString::number(qulonglong(quintptr(w.hwnd)))}, {"title", w.title}, {"exe", w.exe},
										   {"w", w.rect.w}, {"h", w.rect.h}, {"minimized", w.minimized}, {"other_desktop", w.otherDesktop},
										   {"thumb", QString::fromLatin1(Capture::windowThumb(w.hwnd, thumbW).toBase64())}});
			HWND chosen = Capture::sourceWindow(src);
			QJsonObject current{{"mode", src.mode == Capture::Source::WindowMode ? "window" : src.mode == Capture::Source::AreaMode ? "area" : "monitor"},
								{"monitor", src.monitor}, {"title", src.window},
								{"hwnd", QString::number(qulonglong(quintptr(chosen)))}, {"text", m_stream->sourceText()}};
			return ok({{"current", current}, {"monitors", monitors}, {"windows", windows}});
		}
		if (p == "/api/source")
		{
			// {mode:"monitor", monitor:n} или {mode:"window", hwnd, title}; поток видео подхватывает со следующего кадра.
			// temporary: true - выбор «Демонстрации» учеников: действует, пока идёт показ на ПК, потом снова source.json (доски
			// не остаются на окне, выбранном для учеников)
			const bool temporary = body.value("temporary").toBool();
			auto src = temporary ? m_stream->source() : Capture::loadSource(m_dir + "/source.json");
			const QString mode = body.value("mode").toString();
			if (mode == "monitor")
			{
				src.mode = Capture::Source::MonitorMode;
				src.monitor = std::clamp(body.value("monitor").toInt(0), 0, int(Capture::monitors().size()) - 1);
			}
			else if (mode == "window")
			{
				const auto hwnd = quintptr(body.value("hwnd").toString().toULongLong());
				if (!hwnd || !IsWindow(reinterpret_cast<HWND>(hwnd)))
					return c.json(jsonBytes({{"ok", false}, {"error", "Окно уже закрыто"}}));
				// свёрнутое окно не рисуется - развернуть, не забирая фокус (окно снимается и под другими окнами)
				if (IsIconic(reinterpret_cast<HWND>(hwnd)))
					ShowWindowAsync(reinterpret_cast<HWND>(hwnd), SW_SHOWNOACTIVATE);
				src.mode = Capture::Source::WindowMode;
				src.hwnd = hwnd;
				src.window = body.value("title").toString().left(255);
			}
			else
				return c.json(jsonBytes({{"ok", false}, {"error", "bad mode"}}));
			if (temporary)
				m_stream->setTemporarySource(src);
			else
			{
				if (!Capture::saveSource(m_dir + "/source.json", src))
					return c.json(jsonBytes({{"ok", false}, {"error", "не удалось сохранить source.json"}}));
				m_stream->clearTemporarySource();
			}
			log(QStringLiteral("источник показа: %1").arg(m_stream->sourceText()));
			return ok({{"text", m_stream->sourceText()}});
		}
		if (p == "/api/stream/pause")
		{
			m_stream->setPaused(body.value("on").toBool(true));
			return ok();
		}
		if (p == "/api/stream/level")
		{
			m_stream->setFixedLevel(body.contains("level") ? body.value("level").toInt(-1) : -1);
			return ok();
		}
		if (p == "/api/stream/sound")
		{
			m_stream->setSound(body.value("on").toBool(true));
			return ok();
		}
		c.reply(404, "not found");
	}
	catch (...)
	{
		c.reply(500, "error");
	}
}
