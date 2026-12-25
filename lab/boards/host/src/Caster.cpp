#include "Caster.h"

#include <winsock2.h>
#include <iphlpapi.h>

#include "AdoptKey.h"

#include <QCoreApplication>
#include <QHostAddress>
#include <QNetworkInterface>
#include <QRegularExpression>
#include <QThread>
#include <QUdpSocket>
#include <QFile>
#include <QJsonDocument>
#include <QNetworkProxy>
#include <QRandomGenerator>
#include <QTcpSocket>
#include <QUrl>

#include <thread>
#include <vector>

namespace
{
constexpr double ConnectWait = 20; // с: после /h/cast доска должна сама открыть /stream
constexpr double GoneAfter = 8;    // с без соединения у уже показывавшей доски: меньше — это смена качества
constexpr double ResultTtl = 90;
constexpr int NetworkTimeout = 4000;

// ответ агента доски -> понятная причина
QString reason(int code, const QString& text)
{
	if (text == "bad sig")
		return QStringLiteral("Доска не признала этот ПК: привязка на доске удалена или устарела. Привяжите доску заново.");
	if (text == "bad port")
		return QStringLiteral("Доска отвергла порт трансляции.");
	if (text == "no install permission")
		return QStringLiteral("На доске не разрешена установка обновлений. На доске открылась настройка: включите «Разрешить установку из этого источника» для CaspianScreen и нажмите «Обновить» ещё раз.");
	if (text == "not found")
		return QStringLiteral("На доске старая версия приложения: обновите CaspianScreen на доске.");
	return QStringLiteral("Доска отказала: %1").arg(text.isEmpty() ? QStringLiteral("HTTP %1").arg(code) : text);
}
}

Caster::Caster(HostCore::Host& host, Stream& stream, std::function<void(const QString&)> log) :
	m_host(host), m_stream(stream), m_log(std::move(log))
{
}

// GET к агенту доски; пустая строка — доска ответила 200, body — тело ответа
Caster::~Caster()
{
	if (m_probe.joinable())
		m_probe.join();
}

void Caster::probe(const QList<QPair<QString, QString>>& targets)
{
	for (const auto& [id, ip] : targets)
	{
		QTcpSocket socket;
		socket.setProxy(QNetworkProxy::NoProxy);
		socket.connectToHost(ip, BoardPort);
		if (socket.waitForConnected(1500))
		{
			socket.abort(); // ничего не спрашиваем: агент доски молча закроет соединение без запроса
			{
				QMutexLocker l(&m_m);
				m_reachable[id] = HostCore::Host::now();
			}
			// MAC - из таблицы ARP: только что было соединение, запись свежая (Android сам MAC приложению не отдаёт)
			ULONG mac[2] = {};
			ULONG len = 6;
			const auto addr = inet_addr(ip.toLatin1().constData());
			if (addr != INADDR_NONE && SendARP(addr, 0, mac, &len) == NO_ERROR && len == 6)
			{
				const auto bytes = reinterpret_cast<const uchar*>(mac);
				QString text;
				for (int i = 0; i < 6; ++i)
					text += QStringLiteral("%1%2").arg(i ? QStringLiteral(":") : QString()).arg(bytes[i], 2, 16, QLatin1Char('0'));
				m_host.setMac(id, text.toUpper());
			}
		}
	}
	m_probing = false;
}

QString Caster::command(const QString& devId, const QString& ip, const QString& path, QMap<QString, QString> params, QByteArray* body,
						int maxBody, int timeout)
{
	const QString address = ip + ":" + QString::number(BoardPort);
	if (!m_host.sign(devId, path, address, params))
		return QStringLiteral("Устройство не привязано.");
	QByteArray query;
	for (auto it = params.cbegin(); it != params.cend(); ++it)
		query += (query.isEmpty() ? "" : "&") + it.key().toLatin1() + "=" + QUrl::toPercentEncoding(it.value());

	QTcpSocket socket;
	socket.setProxy(QNetworkProxy::NoProxy);
	socket.connectToHost(ip, BoardPort);
	if (!socket.waitForConnected(std::min(timeout, NetworkTimeout)))
		return socket.error() == QAbstractSocket::ConnectionRefusedError
				   ? QStringLiteral("Доска отказала в соединении: приложение CaspianScreen на ней, видимо, закрыто.")
				   : QStringLiteral("Доска не отвечает по адресу %1. Проверьте, что она включена и в той же сети; откройте на ней CaspianScreen.").arg(ip);
	socket.write("GET " + path.toLatin1() + "?" + query + " HTTP/1.0\r\nHost: " + address.toLatin1() + "\r\nConnection: close\r\n\r\n");
	QByteArray reply;
	while (reply.size() < maxBody + 4096 && socket.waitForReadyRead(timeout))
		reply += socket.readAll();
	reply += socket.readAll();
	const int head = reply.indexOf("\r\n\r\n");
	const int code = reply.startsWith("HTTP/") ? reply.mid(reply.indexOf(' ') + 1, 3).toInt() : 0;
	if (head < 0 || code == 0)
		return QStringLiteral("Доска не ответила на команду.");
	const QByteArray content = reply.mid(head + 4, maxBody);
	if (body)
		*body = content;
	return code == 200 ? QString() : reason(code, QString::fromUtf8(content).trimmed());
}

int Caster::raw(const QString& ip, const QByteArray& method, const QByteArray& pathQuery, const QByteArray& body, QByteArray* content, int timeout)
{
	QTcpSocket socket;
	socket.setProxy(QNetworkProxy::NoProxy);
	socket.connectToHost(ip, BoardPort);
	if (!socket.waitForConnected(std::min(timeout, NetworkTimeout)))
		return 0;
	const QByteArray address = ip.toLatin1() + ":" + QByteArray::number(BoardPort);
	socket.write(method + " " + pathQuery + " HTTP/1.0\r\nHost: " + address + "\r\nConnection: close\r\n" +
				 (body.isNull() ? QByteArray() : "Content-Type: application/json\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n") + "\r\n" + body);
	QByteArray reply;
	while (reply.size() < 65536 && socket.waitForReadyRead(timeout))
		reply += socket.readAll();
	reply += socket.readAll();
	const int head = reply.indexOf("\r\n\r\n");
	const int code = reply.startsWith("HTTP/") ? reply.mid(reply.indexOf(' ') + 1, 3).toInt() : 0;
	if (head < 0 || code == 0)
		return 0;
	if (content)
		*content = reply.mid(head + 4, 65536);
	return code;
}

QString Caster::ipForMac(const QString& wanted, bool sweep)
{
	QString mac = wanted.toUpper();
	mac.remove(QRegularExpression("[^0-9A-F]"));
	if (mac.size() != 12)
		return {};
	if (sweep)
	{
		// пакет на каждый адрес своих подсетей (не больше /22): Windows для этого спрашивает MAC по ARP, и таблица заполняется
		SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		if (s != INVALID_SOCKET)
		{
			for (const auto& iface : QNetworkInterface::allInterfaces())
			{
				if (!(iface.flags() & QNetworkInterface::IsUp) || (iface.flags() & QNetworkInterface::IsLoopBack))
					continue;
				for (const auto& entry : iface.addressEntries())
				{
					if (entry.ip().protocol() != QAbstractSocket::IPv4Protocol || entry.prefixLength() < 22 || entry.prefixLength() > 30)
						continue;
					const quint32 base = entry.ip().toIPv4Address() & (0xFFFFFFFFu << (32 - entry.prefixLength()));
					const quint32 count = 1u << (32 - entry.prefixLength());
					for (quint32 i = 1; i + 1 < count; ++i)
					{
						sockaddr_in to{};
						to.sin_family = AF_INET;
						to.sin_port = htons(BoardPort);
						to.sin_addr.s_addr = htonl(base + i);
						sendto(s, "?", 1, 0, reinterpret_cast<sockaddr*>(&to), sizeof(to));
					}
				}
			}
			closesocket(s);
			QThread::msleep(2500);
		}
	}
	ULONG size = 0;
	GetIpNetTable(nullptr, &size, FALSE);
	QByteArray buffer(int(size) + 4096, 0);
	size = ULONG(buffer.size());
	QString found;
	auto table = reinterpret_cast<PMIB_IPNETTABLE>(buffer.data());
	if (GetIpNetTable(table, &size, FALSE) == NO_ERROR)
	{
		for (DWORD i = 0; i < table->dwNumEntries && found.isEmpty(); ++i)
		{
			const auto& row = table->table[i];
			if (row.dwPhysAddrLen != 6 || row.dwType == 2) // 2 - запись недействительна
				continue;
			QString text;
			for (int b = 0; b < 6; ++b)
				text += QStringLiteral("%1").arg(row.bPhysAddr[b], 2, 16, QLatin1Char('0')).toUpper();
			if (text == mac)
			{
				in_addr a;
				a.s_addr = row.dwAddr;
				found = QString::fromLatin1(inet_ntoa(a));
			}
		}
	}
	return found;
}

bool Caster::adoptKeyAvailable(QString* name)
{
	return !AdoptKey::privateKeyPath(name).isEmpty();
}

QJsonObject Caster::adopt(const QString& givenIp, const QString& mac, int streamPort, const QString& hostName)
{
	const auto fail = [](const QString& text) { return QJsonObject{{"ok", false}, {"error", text}}; };
	const auto keys = AdoptKey::privateKeys();
	if (keys.isEmpty())
		return fail(QStringLiteral("На этом ПК нет закрытого ключа Veyon (или к нему нет доступа): привязывать доски по ключу может только ПК администратора."));
	QStringList keyNames;
	for (const auto& k : keys)
		keyNames << k.first;

	// адрес: сперва по MAC из таблицы ARP (IP в Configurator мог устареть), потом указанный, потом опрос подсети
	QString ip = mac.isEmpty() ? QString() : ipForMac(mac, false);
	if (ip.isEmpty())
		ip = givenIp;
	if (ip.isEmpty() && !mac.isEmpty())
		ip = ipForMac(mac, true);
	if (ip.isEmpty() || QHostAddress(ip).protocol() != QAbstractSocket::IPv4Protocol)
		return fail(mac.isEmpty() ? QStringLiteral("Не указан адрес доски.") : QStringLiteral("Доска с MAC %1 не найдена в сети: включена ли она и открыто ли на ней CaspianScreen?").arg(mac));

	// каждым своим ключом по очереди: доска примет тот, чей открытый ключ в ней загружен (одна попытка на nonce)
	for (const auto& [keyName, keyPath] : keys)
	{
		QByteArray reply;
		int code = raw(ip, "GET", "/h/adopt/begin", QByteArray(), &reply);
		if (code == 0)
			return fail(QStringLiteral("Доска %1 не отвечает: включена ли она и открыто ли на ней CaspianScreen?").arg(ip));
		if (code == 404)
			return fail(QStringLiteral("На доске %1 старое приложение: обновите CaspianScreen.").arg(ip));
		if (code == 403 && reply.trimmed() == "no key")
			return fail(QStringLiteral("На доске %1 не загружен ключ: CaspianScreen → «Ключ администратора» → открытый ключ Veyon (%2).").arg(ip, keyNames.join(QStringLiteral(" или "))));
		if (code != 200)
			return fail(QStringLiteral("Доска %1 отказала: %2").arg(ip, QString::fromUtf8(reply).trimmed()));
		const QJsonObject begin = QJsonDocument::fromJson(reply).object();
		const QString nonce = begin.value("nonce").toString(), B = begin.value("B").toString(), devId = begin.value("dev_id").toString();
		static const QRegularExpression hexrx("^[0-9a-f]{32}$"), idrx("^[A-Za-z0-9_-]{1,32}$");
		if (!hexrx.match(nonce).hasMatch() || !idrx.match(devId).hasMatch())
			return fail(QStringLiteral("Доска %1 ответила непонятно: обновите CaspianScreen.").arg(ip));

		const auto dh = HostCrypto::dhKeypair();
		const QByteArray S = HostCrypto::dhSecret(dh.secret, B);
		if (S.isEmpty())
			return fail(QStringLiteral("Доска %1 прислала неверный ключ обмена.").arg(ip));
		const QString addr = ip + ":" + QString::number(BoardPort);
		const QString name = HostCore::label(hostName, 60);
		const QString T = AdoptKey::transcript(nonce, dh.pub, B, m_host.hostId(), name, streamPort, addr);
		QByteArray pem;
		{
			QFile file(keyPath);
			if (file.open(QIODevice::ReadOnly))
				pem = file.readAll();
		}
		const QByteArray signature = AdoptKey::sign(pem, T.toUtf8());
		pem.fill(0);
		if (signature.isEmpty())
		{
			m_log(QStringLiteral("не удалось подписать закрытым ключом Veyon «%1»").arg(keyName));
			continue;
		}

		const QJsonObject finish{{"nonce", nonce}, {"A", dh.pub}, {"host_id", m_host.hostId()}, {"host_name", name}, {"port", streamPort},
								 {"sig", QString::fromLatin1(signature.toBase64())}};
		code = raw(ip, "POST", "/h/adopt", QJsonDocument(finish).toJson(QJsonDocument::Compact), &reply, 8000);
		if (code == 403 && reply.trimmed() == "bad sig")
			continue; // на доске открытый ключ другой пары - пробуем следующий свой
		if (code != 200)
			return fail(code == 0 ? QStringLiteral("Доска %1 не ответила.").arg(ip) : QStringLiteral("Доска %1 отказала: %2").arg(ip, QString::fromUtf8(reply).trimmed()));
		const QString K = AdoptKey::deriveKey(S, T);
		if (!HostCrypto::equalHex(AdoptKey::boardProof(K, T), QJsonDocument::fromJson(reply).object().value("proof").toString()))
			return fail(QStringLiteral("Доска %1 не подтвердила ключ.").arg(ip));

		m_host.adopt(devId, begin.value("name").toString(), begin.value("model").toString(), begin.value("app").toString(), K, ip);
		if (!mac.isEmpty())
		{
			QString m = mac.toUpper();
			m.remove(QRegularExpression("[^0-9A-F]"));
			QString text;
			for (int i = 0; i < 12; i += 2)
				text += (i ? ":" : "") + m.mid(i, 2);
			m_host.setMac(devId, text);
		}
		{
			QMutexLocker l(&m_m);
			m_reachable[devId] = HostCore::Host::now();
		}
		return {{"ok", true}, {"dev_id", devId}, {"name", begin.value("name").toString()}, {"ip", ip}, {"key", keyName}};
	}
	return fail(QStringLiteral("Ключ на доске %1 не подходит ни к одному ключу этого ПК (%2): загрузите на доску открытый ключ из той же пары.").arg(ip, keyNames.join(QStringLiteral(", "))));
}

QString Caster::trust(const QString& devId, QStringList* names)
{
	QString ip;
	if (const QString e = boardReady(devId, &ip); !e.isEmpty())
		return e;
	const QString root = qEnvironmentVariable("ProgramData", QStringLiteral("C:/ProgramData")) + QStringLiteral("/Veyon/keys/public/");
	int sent = 0;
	for (const auto& [name, path] : AdoptKey::privateKeys())
	{
		QByteArray pem;
		for (const auto& file : {QStringLiteral("/key"), QStringLiteral("/key.pem")})
		{
			QFile f(root + name + file);
			if (f.open(QIODevice::ReadOnly) && (pem = f.read(16384)).contains("BEGIN PUBLIC KEY"))
				break;
			pem.clear();
		}
		if (pem.isEmpty())
			continue;
		if (const QString e = command(devId, ip, "/h/trust", {{"qpem", QString::fromLatin1(pem)}, {"qname", name}}); !e.isEmpty())
			return e;
		++sent;
		if (names)
			*names << name;
	}
	return sent ? QString() : QStringLiteral("На этом ПК нет открытого ключа Veyon к закрытому (keys\\public\\<имя>\\key).");
}

QHash<QString, QJsonObject> Caster::devices()
{
	QHash<QString, QJsonObject> map;
	for (const auto& value : m_host.devices())
		map.insert(value.toObject().value("dev_id").toString(), value.toObject());
	return map;
}

QJsonObject Caster::result(const QString& devId, const QString& name, const QString& error)
{
	QMutexLocker l(&m_m);
	m_results[devId] = {error.isEmpty(), error, HostCore::Host::now()};
	return {{"dev_id", devId}, {"name", name}, {"ok", error.isEmpty()}, {"error", error}};
}

QJsonArray Caster::start(const QStringList& devIds, int streamPort)
{
	const auto known = devices();
	const QStringList ids = devIds.mid(0, 50);
	std::vector<QJsonObject> results(ids.size());
	std::vector<std::thread> threads;
	for (int i = 0; i < ids.size(); ++i)
		threads.emplace_back([&, i] {
			const QString id = ids[i];
			const QJsonObject dev = known.value(id);
			const QString name = dev.value("name").toString(), ip = dev.value("last_ip").toString();
			QString error;
			if (dev.isEmpty())
				error = QStringLiteral("Устройство не привязано: возможно, привязка уже отозвана.");
			else if (dev.value("blocked").toBool())
				error = QStringLiteral("Заблокирована.");
			else if (!m_host.allowed(id, "view"))
				error = QStringLiteral("Выключено право «Просмотр экрана».");
			else if (ip.isEmpty())
				error = QStringLiteral("Адрес доски неизвестен: откройте на ней CaspianScreen.");
			else
			{
				error = hello(id, ip, name);
				if (error.isEmpty())
					error = command(id, ip, "/h/cast", {{"p", QString::number(streamPort)}});
				if (error.isEmpty())
				{
					QMutexLocker l(&m_m);
					m_sessions[id] = {HostCore::Host::now(), 0, false};
					m_log(QStringLiteral("[device] Трансляция на «%1» запущена с ПК").arg(name));
				}
			}
			results[i] = result(id, name, error);
		});
	for (auto& t : threads)
		t.join();
	QJsonArray list;
	for (const auto& r : results)
		list << r;
	return list;
}

// сначала по этому адресу должна подтвердиться именно эта доска: адрес мог достаться другому устройству
QString Caster::hello(const QString& id, const QString& ip, const QString& name)
{
	const QString c = QString::fromLatin1(QByteArray::number(QRandomGenerator::system()->generate64(), 16).rightJustified(16, '0')
										   + QByteArray::number(QRandomGenerator::system()->generate64(), 16).rightJustified(16, '0'));
	QByteArray body;
	QString error = command(id, ip, "/h/hello", {{"c", c}}, &body);
	const QJsonObject o = QJsonDocument::fromJson(body).object();
	if (error.isEmpty() && !m_host.boardProves(id, c, ip + ":" + QString::number(BoardPort), o.value("x").toString()))
	{
		error = QStringLiteral("Доска не подтвердила подлинность: по её адресу отвечает другое устройство.");
		m_log(QStringLiteral("[security] по адресу %1 отвечает не доска «%2»").arg(ip, name));
	}
	if (error.isEmpty() && o.contains("v"))
	{
		QMutexLocker l(&m_m);
		m_apps[id] = {{"v", o.value("v")}, {"vn", o.value("vn")}};
	}
	return error;
}

QString Caster::boardReady(const QString& id, QString* ip)
{
	const QJsonObject dev = devices().value(id);
	*ip = dev.value("last_ip").toString();
	if (dev.isEmpty())
		return QStringLiteral("Устройство не привязано.");
	if (dev.value("blocked").toBool())
		return QStringLiteral("Заблокирована.");
	if (ip->isEmpty())
		return QStringLiteral("Адрес доски неизвестен: откройте на ней CaspianScreen.");
	{
		QMutexLocker l(&m_m);
		const auto p = m_proven.value(id);
		if (p.first == *ip && HostCore::Host::now() - p.second < 60)
			return {};
	}
	const QString error = hello(id, *ip, dev.value("name").toString());
	if (error.isEmpty())
	{
		QMutexLocker l(&m_m);
		m_proven[id] = {*ip, HostCore::Host::now()};
	}
	return error;
}

static QString boardError(const QString& e)
{
	if (e.contains(QStringLiteral("control off")))
		return QStringLiteral("На доске выключена служба управления. На доске открылись «Спец. возможности»: включите «CaspianScreen: управление с ПК».");
	if (e.contains(QStringLiteral("capture starting")))
		return QStringLiteral("Доска включает запись экрана: если на ней появился вопрос «Начать запись», нажмите «Начать».");
	return e;
}

QString Caster::boardShot(const QString& id, int width, QByteArray* jpeg)
{
	QString ip;
	QString e = boardReady(id, &ip);
	if (e.isEmpty())
		e = command(id, ip, "/h/shot", {{"w", QString::number(std::clamp(width, 64, 1920))}}, jpeg, 4 * 1024 * 1024, 5000);
	if (e.isEmpty() && !jpeg->startsWith("\xFF\xD8"))
		e = QStringLiteral("Доска прислала не картинку.");
	return boardError(e);
}

QString Caster::boardCmd(const QString& id, const QMap<QString, QString>& params)
{
	static const QStringList known = {"c", "x", "y", "x2", "y2", "ms", "t", "kc", "v", "u", "p", "pts"}; // pts - точки штриха «x,y;x,y»
	QMap<QString, QString> clean;
	for (auto it = params.cbegin(); it != params.cend(); ++it)
		if (known.contains(it.key()))
			// «q» - чтобы не задеть служебные поля подписи (a, n, s); строка запроса к доске не длиннее 8 КБ
			clean.insert(QStringLiteral("q") + it.key(), it.value().left(it.key() == QLatin1String("pts") ? 5000 : 2000));
	QString ip;
	QString e = boardReady(id, &ip);
	if (e.isEmpty())
		e = command(id, ip, "/h/cmd", clean);
	return boardError(e);
}

QString Caster::boardState(const QString& id, QByteArray* json)
{
	QString ip;
	QString e = boardReady(id, &ip);
	if (e.isEmpty())
		e = command(id, ip, "/h/state", {}, json, 4096);
	return boardError(e);
}

QString Caster::wake(const QString& id, const QString& givenMac, const QString& givenIp)
{
	const QJsonObject dev = id.isEmpty() ? QJsonObject{{"name", QStringLiteral("доска")}, {"last_ip", givenIp}} : devices().value(id);
	if (dev.isEmpty())
		return QStringLiteral("Устройство не привязано.");
	QString mac = dev.value("mac").toString();
	if (mac.isEmpty() && givenMac.size() == 12)
	{
		for (int i = 0; i < 12; i += 2)
			mac += (i ? QStringLiteral(":") : QString()) + givenMac.mid(i, 2);
	}
	if (mac.isEmpty())
		return QStringLiteral("Неизвестен MAC-адрес доски: укажите его в Configurator у записи доски или включите её один раз кнопкой и подождите минуту.");
	QByteArray packet(6, char(0xFF));
	QByteArray raw;
	for (const auto& part : mac.split(QLatin1Char(':')))
		raw += char(part.toInt(nullptr, 16));
	for (int i = 0; i < 16; ++i)
		packet += raw;
	QUdpSocket udp;
	// широковещательно и на последний адрес доски: роутер мог бы не пропустить общий broadcast
	const QString ip = dev.value("last_ip").toString().isEmpty() ? givenIp : dev.value("last_ip").toString();
	QList<QHostAddress> targets{QHostAddress(QHostAddress::Broadcast)};
	if (QHostAddress(ip).protocol() == QAbstractSocket::IPv4Protocol)
		targets << QHostAddress(ip.section(QLatin1Char('.'), 0, 2) + QStringLiteral(".255")) << QHostAddress(ip);
	for (const auto& target : targets)
		for (const quint16 port : {quint16(9), quint16(7)})
			udp.writeDatagram(packet, target, port);
	m_log(QStringLiteral("[device] «%1»: отправлен пакет включения (Wake-on-LAN, %2)").arg(dev.value("name").toString(), mac));
	return {};
}

QString Caster::apkDir()
{
	const QString env = qEnvironmentVariable("CASPIAN_APK_DIR");
	return env.isEmpty() ? QCoreApplication::applicationDirPath() : env;
}

// CaspianScreen.version рядом с APK: «1.4.0+9» (кладёт установщик из pubspec.yaml)
int Caster::apkBuild(QString* version)
{
	QFile f(apkDir() + "/CaspianScreen.version");
	if (!f.open(QIODevice::ReadOnly))
		return 0;
	const QString s = QString::fromUtf8(f.read(64)).trimmed();
	if (version)
		*version = s.section('+', 0, 0);
	if (!QFile::exists(apkDir() + "/CaspianScreen.apk") && !QFile::exists(apkDir() + "/CaspianScreen-arm64.apk"))
		return 0;
	return s.section('+', 1, 1).toInt();
}

QJsonArray Caster::update(const QStringList& devIds, int streamPort, int build, const QString& version)
{
	const auto known = devices();
	const QStringList ids = devIds.mid(0, 50);
	std::vector<QJsonObject> results(ids.size());
	std::vector<std::thread> threads;
	for (int i = 0; i < ids.size(); ++i)
		threads.emplace_back([&, i] {
			const QString id = ids[i];
			const QJsonObject dev = known.value(id);
			const QString name = dev.value("name").toString(), ip = dev.value("last_ip").toString();
			QString error, note;
			if (build <= 0)
				error = QStringLiteral("На этом ПК нет файла приложения для досок: переустановите Veyon CCU.");
			else if (dev.isEmpty())
				error = QStringLiteral("Устройство не привязано: возможно, привязка уже отозвана.");
			else if (dev.value("blocked").toBool())
				error = QStringLiteral("Заблокирована.");
			else if (ip.isEmpty())
				error = QStringLiteral("Адрес доски неизвестен: откройте на ней CaspianScreen.");
			else
				error = hello(id, ip, name);
			if (error.isEmpty())
			{
				QByteArray body;
				error = command(id, ip, "/h/update", {{"p", QString::number(streamPort)}, {"v", QString::number(build)}}, &body);
				const QByteArray b = body.trimmed();
				if (error.isEmpty())
					note = b == "current" ? QStringLiteral("Уже стоит версия %1 или новее.").arg(version)
						   : b == "busy"  ? QStringLiteral("Обновление уже скачивается.")
										  : QStringLiteral("Доска скачивает версию %1 и ставит её; приложение перезапустится само. "
														   "Если на доске появится окно «Установить» — нажмите его (только в первый раз).").arg(version);
				if (error.isEmpty() && b != "current")
					m_log(QStringLiteral("[device] «%1»: обновление приложения до %2 запущено с ПК").arg(name, version));
			}
			QJsonObject r = result(id, name, error);
			r["note"] = note;
			results[i] = r;
		});
	for (auto& t : threads)
		t.join();
	QJsonArray list;
	for (const auto& r : results)
		list << r;
	return list;
}

QJsonArray Caster::stop(const QString& devId)
{
	const auto known = devices();
	QStringList ids;
	if (!devId.isEmpty())
		ids << devId;
	else
	{
		ids = m_stream.viewerDevices();
		QMutexLocker l(&m_m);
		ids += m_sessions.keys();
		ids.removeDuplicates();
	}
	std::vector<QJsonObject> results(ids.size());
	std::vector<std::thread> threads;
	for (int i = 0; i < ids.size(); ++i)
		threads.emplace_back([&, i] {
			const QString id = ids[i];
			const QJsonObject dev = known.value(id);
			const QString ip = dev.value("last_ip").toString();
			const QString error = dev.isEmpty() ? QStringLiteral("Устройство не привязано.") :
								  command(id, ip, "/h/stop", {});
			// доска без связи всё равно отключается от ПК
			m_host.kick(id);
			m_stream.closeDevice(id);
			{
				QMutexLocker l(&m_m);
				m_sessions.remove(id);
				m_results.remove(id);
			}
			results[i] = {{"dev_id", id}, {"name", dev.value("name").toString()}, {"ok", error.isEmpty()}, {"error", error}};
		});
	for (auto& t : threads)
		t.join();
	if (devId.isEmpty())
		m_stream.setPaused(false);
	QJsonArray list;
	for (const auto& r : results)
		list << r;
	return list;
}

void Caster::forget()
{
	QMutexLocker l(&m_m);
	m_sessions.clear();
	m_results.clear();
}

void Caster::tick()
{
	const QStringList live = m_stream.viewerDevices();
	const double now = HostCore::Host::now();
	if (now - m_probeAt >= 10 && m_probing == false)
	{
		m_probeAt = now;
		QList<QPair<QString, QString>> targets;
		for (const auto& value : m_host.devices())
		{
			const auto dev = value.toObject();
			if (dev.value("last_ip").toString().isEmpty() == false && dev.value("blocked").toBool() == false)
				targets.append({dev.value("dev_id").toString(), dev.value("last_ip").toString()});
		}
		if (m_probe.joinable())
			m_probe.join();
		m_probing = true;
		m_probe = std::thread([this, targets] { probe(targets); });
	}
	QMutexLocker l(&m_m);
	for (auto it = m_sessions.begin(); it != m_sessions.end();)
	{
		bool end = false;
		if (live.contains(it.key()))
		{
			it->live = true;
			it->gone = 0;
		}
		else if (it->live)
		{
			if (it->gone == 0)
				it->gone = now;
			end = now - it->gone > GoneAfter;
		}
		else if (now - it->t > ConnectWait)
		{
			m_results[it.key()] = {false,
								   QStringLiteral("Доска приняла команду, но не подключилась к трансляции за 20 секунд. "
												  "Проверьте на доске CaspianScreen и брандмауэр ПК (порты 8765–8784)."),
								   now};
			end = true;
		}
		it = end ? m_sessions.erase(it) : std::next(it);
	}
	for (auto it = m_results.begin(); it != m_results.end();)
		it = now - it->t > ResultTtl ? m_results.erase(it) : std::next(it);
}

QJsonObject Caster::state()
{
	const QStringList live = m_stream.viewerDevices();
	const QJsonArray paired = m_host.devices();
	QJsonArray rows, active;
	QJsonObject results;
	QMutexLocker l(&m_m);
	for (const auto& value : paired)
	{
		const QJsonObject dev = value.toObject();
		const QString id = dev.value("dev_id").toString(), ip = dev.value("last_ip").toString();
		const QJsonArray perms = dev.value("perms").toArray();
		const bool viewing = live.contains(id);
		const QString why = dev.value("blocked").toBool() ? QStringLiteral("Заблокирована") :
							!perms.contains(QStringLiteral("view")) ? QStringLiteral("Выключено право «Просмотр экрана»") :
							ip.isEmpty() ? QStringLiteral("Адрес неизвестен: откройте на доске CaspianScreen") : QString();
		rows << QJsonObject{{"dev_id", id}, {"name", dev.value("name")}, {"room", dev.value("room")}, {"model", dev.value("model")},
							{"ip", ip}, {"last_seen", dev.value("last_seen")}, {"viewing", viewing}, {"selectable", why.isEmpty()}, {"reason", why},
							{"perms", perms}, {"control", perms.contains(QStringLiteral("control"))},
							{"app", m_apps.contains(id) ? QJsonValue(m_apps.value(id)) : QJsonValue(QJsonValue::Null)},
							{"mac", dev.value("mac")},
							// в сети: смотрит показ, держит соединение (управление) или приложение отвечало в последние 25 с
							{"online", viewing || dev.value("online").toBool() || HostCore::Host::now() - m_reachable.value(id, 0) < 25}};
		if (viewing || m_sessions.contains(id))
			active << QJsonObject{{"dev_id", id}, {"name", dev.value("name")}, {"state", viewing ? "live" : "connecting"}};
	}
	for (auto it = m_results.cbegin(); it != m_results.cend(); ++it)
		results.insert(it.key(), QJsonObject{{"ok", it->ok}, {"error", it->error}});
	const QJsonObject controlling = m_host.controlState();
	QString version;
	const int build = apkBuild(&version);
	return {{"available", true}, {"devices", rows},
			{"update", build > 0 ? QJsonValue(QJsonObject{{"version", version}, {"build", build}}) : QJsonValue(QJsonValue::Null)}, {"active", active}, {"results", results}, {"paused", m_stream.paused()},
			{"controlling", controlling.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(controlling)}};
}
