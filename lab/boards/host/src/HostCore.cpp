#include "HostCore.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QJsonDocument>
#include <QNetworkInterface>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSaveFile>
#include <QThread>

#include <algorithm>

namespace HostCore
{

// управление ПК с доски включено всегда (24.12.2026, по просьбе пользователя): отдельной галочки в Master нет
const QStringList DefaultPerms = {"view", "audio", "control", "files_get", "files_put", "autoconnect"};
const QStringList TempPerms = {"view", "audio", "control"};

using HostCrypto::Guard;

static QString token(int bytes)
{
	QByteArray b(bytes, 0);
	for (int i = 0; i < bytes; ++i)
		b[i] = char(QRandomGenerator::system()->bounded(256));
	return QString::fromLatin1(b.toHex());
}

QJsonArray castPerms(const QJsonValue& stored)
{
	QJsonArray r;
	for (const auto& p : stored.toArray())
		if (p == QLatin1String("view") || p == QLatin1String("audio") || p == QLatin1String("autoconnect") || p == QLatin1String("control"))
			r << p;
	return r;
}

QString label(const QString& s, int n)
{
	QString r = s;
	for (QChar& c : r)
		if (c.unicode() < 0x20 || c.unicode() == 0x7f)
			c = QLatin1Char(' ');
	return r.trimmed().left(n);
}

double Host::now() { return QDateTime::currentMSecsSinceEpoch() / 1000.0; }

static QJsonArray toArray(const QStringList& l)
{
	QJsonArray a;
	for (const auto& s : l)
		a << s;
	return a;
}

static QStringList toList(const QJsonValue& v)
{
	QStringList l;
	for (const auto& x : v.toArray())
		l << x.toString();
	return l;
}

Host::Host(const QString& dir, Log log, std::function<QString()> name) : m_dir(dir), m_log(std::move(log)), m_name(std::move(name))
{
	QDir().mkpath(m_dir);
	QFile hf(m_dir + "/host.json");
	if (hf.open(QIODevice::ReadOnly))
	{
		const QString id = QJsonDocument::fromJson(hf.readAll()).object().value("host_id").toString();
		static const QRegularExpression rx("^[0-9a-f]{16}$");
		if (rx.match(id).hasMatch())
			m_hostId = id;
	}
	if (m_hostId.isEmpty())
	{
		m_hostId = token(8);
		QSaveFile f(m_dir + "/host.json");
		if (f.open(QIODevice::WriteOnly))
		{
			f.write(QJsonDocument(QJsonObject{{"host_id", m_hostId}}).toJson(QJsonDocument::Compact));
			f.commit();
		}
	}
	reload();
}

void Host::reload()
{
	QMutexLocker l(&m_m);
	QFile df(m_dir + "/devices.json");
	if (!df.open(QIODevice::ReadOnly))
		return;
	const QJsonObject o = QJsonDocument::fromJson(df.readAll()).object();
	m_devs.clear();
	for (auto it = o.begin(); it != o.end(); ++it)
	{
		QJsonObject d = it.value().toObject();
		QJsonArray perms = d.value("perms").toArray();
		if (!perms.contains(QStringLiteral("control"))) // доски, привязанные раньше, тоже управляют сразу
		{
			perms << QStringLiteral("control");
			d["perms"] = perms;
		}
		m_devs.insert(it.key(), d);
	}
}

void Host::log(const QString& kind, const QString& text)
{
	if (m_log)
		m_log(kind, text);
}

void Host::save()
{
	QJsonObject o;
	for (auto it = m_devs.begin(); it != m_devs.end(); ++it)
		o.insert(it.key(), it.value());
	QSaveFile f(m_dir + "/devices.json");
	if (f.open(QIODevice::WriteOnly))
	{
		f.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
		f.commit();
	}
}

QJsonObject Host::view(const QString& d, const QJsonObject& dev) const
{
	QJsonObject r;
	for (auto it = dev.begin(); it != dev.end(); ++it)
		if (it.key() != "key" && it.key() != "maxn")
			r.insert(it.key(), it.value());
	r.insert("dev_id", d);
	return r;
}

static QSet<QString> ownIps()
{
	static QSet<QString> ips;
	static qint64 t = 0;
	const qint64 n = QDateTime::currentSecsSinceEpoch();
	if (n - t > 60)
	{
		ips.clear();
		ips << "127.0.0.1";
		for (const auto& a : QNetworkInterface::allAddresses())
			if (a.protocol() == QAbstractSocket::IPv4Protocol)
				ips << a.toString();
		t = n;
	}
	return ips;
}

bool Host::addrOk(const QString& a, const QString& localIp, int localPort)
{
	const int i = a.lastIndexOf(':');
	if (i <= 0 || a.mid(i + 1) != QString::number(localPort))
		return false;
	const QString ip = a.left(i);
	if (ip == localIp)
		return true;
	const QHostAddress ha(ip), hl(localIp);
	if (ha.isNull())
		return false;
	if (ha.isLoopback() && !hl.isLoopback())
		return false;
	return ownIps().contains(ip);
}

void Host::fail(const QString& ip, const QString& why, const QString& kind)
{
	const double n = now();
	auto& q = m_fails[ip];
	q.append(n);
	while (!q.isEmpty() && q.first() < n - 60)
		q.removeFirst();
	log(kind, QStringLiteral("%1: отказ, %2").arg(ip, why));
	if (q.size() > 10)
	{
		m_banned[ip] = n + 60;
		q.clear();
		log("security", QStringLiteral("%1: больше 10 неудачных запросов за минуту, блок на минуту").arg(ip));
	}
}

void Host::checkIp(const QString& ip)
{
	QMutexLocker l(&m_m);
	if (m_banned.value(ip, 0) > now())
		throw Deny{429, "too many failures"};
}

QJsonObject Host::check(const QString& path, const QMap<QString, QString>& params, const QString& ip, const QString& perm,
						const std::function<QString()>& body, const QString& localIp, int localPort)
{
	QElapsedTimer waited;
	waited.start();
	QMutexLocker l(&m_m);
	if (waited.elapsed() > 300)
		log("auth", QStringLiteral("check ждал блокировку %1 мс").arg(waited.elapsed()));
	const double n0 = now();
	if (m_banned.value(ip, 0) > n0)
		throw Deny{429, "too many failures"};
	const QString d = params.value("d");
	auto it = m_devs.find(d);
	if (it == m_devs.end())
	{
		fail(ip, "неизвестное устройство");
		throw Deny{403, "unknown device"};
	}
	QJsonObject& dev = it.value();
	const QString n = params.value("n"), s = params.value("s");
	static const QRegularExpression nrx("^[0-9]{1,19}$"), hex64("^[0-9a-f]{64}$");
	bool ok = nrx.match(n).hasMatch() && hex64.match(s).hasMatch() &&
			  HostCrypto::equalHex(HostCrypto::sign(dev.value("key").toString(), path, params), s);
	if (ok && localPort && !addrOk(params.value("a"), localIp, localPort))
	{
		fail(ip, QStringLiteral("запрос «%1» адресован не этому ПК (a=%2)").arg(dev.value("name").toString(), label(params.value("a"), 40)), "security");
		throw Deny{403, "bad addr"}; // номер не тратим
	}
	if (ok && body)
	{
		const QString sha = body();
		const QString bh = params.value("bh");
		ok = hex64.match(bh).hasMatch() && HostCrypto::equalHex(sha, bh);
	}
	auto g = m_guards.find(d);
	if (g == m_guards.end())
		g = m_guards.insert(d, Guard(qint64(dev.value("maxn").toDouble())));
	bool accepted = false;
	if (ok)
	{
		bool conv = false;
		const qint64 nn = n.toLongLong(&conv);
		accepted = conv && g->accept(nn);
	}
	if (!ok || !accepted)
	{
		fail(ip, QStringLiteral("неверная подпись или повтор запроса от «%1»").arg(dev.value("name").toString()));
		throw Deny{403, "bad sig"};
	}
	if (g->maxn() - qint64(dev.value("maxn").toDouble()) >= 1'000'000)
	{
		dev["maxn"] = double(g->maxn());
		save();
	}
	dev["last_seen"] = n0;
	dev["last_ip"] = ip;
	if (dev.value("blocked").toBool())
		throw Deny{403, "blocked"};
	const double ex = dev.value("expires").toDouble();
	if (ex > 0 && n0 >= ex)
		throw Deny{403, "expired"};
	if (!perm.isEmpty() && !toList(dev.value("perms")).contains(perm))
		throw Deny{403, "no permission: " + perm};
	return view(d, dev);
}

bool Host::allowed(const QString& devId, const QString& perm)
{
	QMutexLocker l(&m_m);
	auto it = m_devs.find(devId);
	return it != m_devs.end() && !it->value("blocked").toBool() && toList(it->value("perms")).contains(perm);
}


// ---- соединения ----

int Host::registerConn(const QString& devId, const QString& need, std::function<void()> close)
{
	QMutexLocker l(&m_m);
	auto it = m_devs.find(devId);
	if (it == m_devs.end() || it->value("blocked").toBool() || !toList(it->value("perms")).contains(need))
		throw Deny{403, "revoked"};
	const int t = ++m_tok;
	m_conns.insert(t, {devId, need, std::move(close)});
	return t;
}

void Host::unregisterConn(int token)
{
	QMutexLocker l(&m_m);
	m_conns.remove(token);
}

int Host::kickWhere(const std::function<bool(const Conn&)>& pred)
{
	QList<std::function<void()>> hit;
	{
		QMutexLocker l(&m_m);
		for (auto it = m_conns.begin(); it != m_conns.end();)
			if (pred(it.value()))
			{
				hit << it->close;
				it = m_conns.erase(it);
			}
			else
				++it;
	}
	for (auto& c : hit) // вне блокировки: обратный вызов может звать Host
		if (c)
			c();
	return int(hit.size());
}

bool Host::setPerms(const QString& devId, const QStringList& perms)
{
	static const QStringList known = {"view", "audio", "control", "files_get", "files_put", "autoconnect"};
	QStringList clean;
	for (const auto& p : known)
		if (perms.contains(p) || p == QLatin1String("control")) // управление не выключается: оно есть у каждой привязанной доски
			clean << p;
	QString name;
	{
		QMutexLocker l(&m_m);
		auto it = m_devs.find(devId);
		if (it == m_devs.end())
			return false;
		(*it)["perms"] = toArray(clean);
		name = it->value("name").toString();
		save();
	}
	kickWhere([&](const Conn& c) { return c.dev == devId && !clean.contains(c.need); });
	log(QStringLiteral("device"), QStringLiteral("Права «%1»: %2").arg(name, clean.isEmpty() ? QStringLiteral("нет") : clean.join(", ")));
	return true;
}

void Host::throttle(const QString& devId, int perSec)
{
	QMutexLocker l(&m_m);
	const qint64 sec = qint64(now());
	auto& r = m_rates[devId];
	r = r.first == sec ? qMakePair(sec, r.second + 1) : qMakePair(sec, 1);
	if (r.second > perSec)
		throw Deny{429, "too fast"};
}

bool Host::controlFree()
{
	QMutexLocker l(&m_m);
	return !m_hasCtl;
}

QJsonObject Host::controlState()
{
	QMutexLocker l(&m_m);
	if (!m_hasCtl)
		return {};
	return {{"dev_id", m_ctl.dev}, {"name", m_ctl.name}, {"since", m_ctl.since}};
}

void Host::ctlBegin(const QString& devId, const QString& session, std::function<void(const QString&)> onClose)
{
	QString name;
	{
		QMutexLocker l(&m_m);
		if (m_hasCtl && m_ctl.dev != devId && now() - m_ctl.last <= CtlTimeout)
			throw Deny{409, "busy"};
		ctlEnd({}, {}, QStringLiteral("заменён новым сеансом"));
		const int tok = registerConn(devId, "control", [this, devId, session] { ctlEnd(devId, session, QStringLiteral("права отозваны")); });
		const double t = now();
		m_ctl = {devId, session, m_devs.value(devId).value("name").toString(), tok, t, t, std::move(onClose)};
		m_hasCtl = true;
		name = m_ctl.name;
	}
	log(QStringLiteral("control"), QStringLiteral("«%1» управляет ПК").arg(name));
}

bool Host::ctlTouch(const QString& devId, const QString& session)
{
	QMutexLocker l(&m_m);
	if (!m_hasCtl || m_ctl.dev != devId || m_ctl.session != session)
		return false;
	m_ctl.last = now();
	return true;
}

bool Host::ctlEnd(const QString& devId, const QString& session, const QString& why)
{
	Ctl c;
	{
		QMutexLocker l(&m_m);
		if (!m_hasCtl || (!devId.isEmpty() && m_ctl.dev != devId) || (!session.isEmpty() && m_ctl.session != session))
			return false;
		c = m_ctl;
		m_hasCtl = false;
		m_ctl = {};
		m_conns.remove(c.tok);
	}
	if (c.close)
		c.close(why); // вне блокировки: отпускает кнопки и клавиши
	log(QStringLiteral("control"), QStringLiteral("Управление завершено: «%1» (%2)").arg(c.name, why));
	return true;
}

int Host::kick(const QString& devId)
{
	return kickWhere([&](const Conn& c) { return c.dev == devId; });
}

void Host::sweep()
{
	const double n = now();
	QList<QPair<QString, QString>> gone;
	bool stale = false;
	{
		QMutexLocker l(&m_m);
		stale = m_hasCtl && n - m_ctl.last > CtlTimeout;
		for (auto it = m_devs.begin(); it != m_devs.end(); ++it)
		{
			const double ex = it->value("expires").toDouble();
			if (ex > 0 && n >= ex)
				gone << qMakePair(it.key(), it->value("name").toString());
		}
		for (auto it = m_banned.begin(); it != m_banned.end();)
			if (it.value() <= n)
			{
				m_fails.remove(it.key());
				it = m_banned.erase(it);
			}
			else
				++it;
		for (auto it = m_fails.begin(); it != m_fails.end();)
			{
				if (it->isEmpty() || it->last() < n - 60)
					it = m_fails.erase(it);
				else
					++it;
			}
		for (auto it = m_begins.begin(); it != m_begins.end();)
			{
				if (it->first < n - 60)
					it = m_begins.erase(it);
				else
					++it;
			}
		if (m_hasWin && m_win.expires <= n)
		{
			m_hasWin = false;
		}
	}
	for (const auto& g : gone)
		if (kick(g.first))
			log("device", QStringLiteral("Срок временного доступа «%1» истёк").arg(g.second));
	if (stale)
		ctlEnd({}, {}, QStringLiteral("нет сигналов от доски"));
}

QString Host::mutualX(const QString& devId, const QString& c, const QString& a)
{
	QMutexLocker l(&m_m);
	return HostCrypto::mutual(m_devs.value(devId).value("key").toString(), "host", c, a);
}

// ---- сопряжение ----

bool Host::winOpen() const { return m_hasWin && !m_win.used && m_win.expires > now(); }

QJsonObject Host::openPairing(int tempHours)
{
	QMutexLocker l(&m_m);
	m_win = {};
	m_win.code = QStringLiteral("%1").arg(QRandomGenerator::system()->bounded(1'000'000), 6, 10, QLatin1Char('0'));
	m_win.expires = now() + PairTtl;
	m_win.tempHours = tempHours;
	m_hasWin = true;
	m_sessions.clear();
	log("pair", "Окно сопряжения открыто");
	return {{"code", m_win.code}, {"expires", m_win.expires}};
}

void Host::closePairing()
{
	QMutexLocker l(&m_m);
	m_hasWin = false;
	m_sessions.clear();
}

bool Host::pairingOpen()
{
	QMutexLocker l(&m_m);
	return winOpen();
}

QJsonObject Host::pairingState()
{
	QMutexLocker l(&m_m);
	const bool o = winOpen();
	QJsonObject r{{"open", o}, {"code", o ? QJsonValue(m_win.code) : QJsonValue()}, {"expires", o ? m_win.expires : 0.0}};
	if (m_hasPending && !m_pending.decided)
	{
		const auto& p = m_pending;
		r.insert("pending", QJsonObject{{"pair_id", p.pairId}, {"name", p.name}, {"model", p.model}, {"ip", p.ip}, {"app", p.app},
										{"sas", p.sas}, {"replaces", p.replaces.isEmpty() ? QJsonValue() : QJsonValue(p.replaces)}});
	}
	else
		r.insert("pending", QJsonValue());
	return r;
}

QJsonObject Host::pairBegin(const QJsonObject& body, const QString& ip)
{
	checkIp(ip);
	const double n = now();
	QMutexLocker l(&m_m);
	if (!winOpen())
		throw Deny{403, "pairing off"};
	auto& b = m_begins[ip];
	b = (b.first > n - 60 && b.first != 0) ? qMakePair(b.first, b.second + 1) : qMakePair(n, 1);
	if (b.second > 10)
		throw Deny{429, "too many requests"};
	const QString d = body.value("dev_id").toString();
	static const QRegularExpression idrx("^[A-Za-z0-9_-]{1,32}$");
	if (!idrx.match(d).hasMatch())
		throw Deny{400, "bad dev_id"};
	if (m_devs.value(d).value("blocked").toBool())
		throw Deny{403, "blocked"};
	const QString A = body.value("A").toString();
	const auto key = HostCrypto::dhKeypair();
	const QByteArray S = HostCrypto::dhSecret(key.secret, A);
	if (S.isEmpty())
		throw Deny{400, "bad A"};
	if (m_win.bips.value(ip, 0) >= PairBegins || m_win.begins >= PairBeginsAll)
		throw Deny{403, "pairing busy"};
	m_win.bips[ip]++;
	m_win.begins++;
	for (auto it = m_sessions.begin(); it != m_sessions.end();)
		{
		if (it->t < n - 120 || it->ip == ip)
			it = m_sessions.erase(it);
		else
			++it;
	}
	if (m_sessions.size() >= 8)
		throw Deny{429, "too many requests"};
	const QString pid = token(8), nh = token(16);
	QString name = label(body.value("name").toString(), 60);
	m_sessions.insert(pid, {d, name.isEmpty() ? d : name, label(body.value("model").toString(), 60), label(body.value("app").toString(), 20), ip, n, S,
							HostCrypto::pairT(pid, nh, A, key.pub)});
	return {{"pair_id", pid}, {"nh", nh}, {"B", key.pub}, {"host_id", m_hostId}, {"host_name", this->name()}};
}

QJsonObject Host::pairFinish(const QJsonObject& body, const QString& ip)
{
	checkIp(ip);
	QString pid, name, model;
	{
		QMutexLocker l(&m_m);
		pid = body.value("pair_id").toString();
		auto it = m_sessions.find(pid);
		if (!winOpen())
			throw Deny{403, "pairing off"};
		if (it == m_sessions.end() || it->ip != ip)
			throw Deny{403, "bad code"};
		const Session s = *it;
		m_sessions.erase(it); // одна попытка на сеанс
		const QByteArray mk = HostCrypto::pairMk(s.S, m_win.code, s.T);
		if (!HostCrypto::equalHex(HostCrypto::pairProof(mk, s.T), body.value("proof").toString()))
		{
			if (++m_win.bad >= PairTries)
			{
				m_hasWin = false;
				m_sessions.clear();
				log("security", QStringLiteral("Окно сопряжения закрыто: %1 неверных кодов (последний с %2)").arg(PairTries).arg(ip));
			}
			else
				log("pair", "Неверный код сопряжения с " + ip);
			throw Deny{403, "bad code"};
		}
		m_win.used = true;
		m_pending = {};
		m_pending.pairId = pid;
		m_pending.name = s.name;
		m_pending.model = s.model;
		m_pending.ip = ip;
		m_pending.app = s.app;
		m_pending.devId = s.devId;
		m_pending.mk = mk;
		m_pending.T = s.T;
		m_pending.tempHours = m_win.tempHours;
		m_pending.sas = HostCrypto::pairSas(mk, s.T);
		auto old = m_devs.find(s.devId);
		if (old != m_devs.end())
			m_pending.replaces = {{"name", old->value("name").toString()}, {"ip", old->value("last_ip").toString()}};
		m_hasPending = true;
		name = s.name;
		model = s.model;
	}
	log("pair", QStringLiteral("«%1» (%2, %3) просит привязку").arg(name, model, ip));
	for (int i = 0; i < PairWait * 20; ++i) // ждём решения пользователя до 90 с
	{
		{
			QMutexLocker l(&m_m);
			if (m_hasPending && m_pending.pairId == pid && m_pending.decided)
			{
				const QJsonObject r = m_pending.result;
				m_hasPending = false;
				return r;
			}
			if (!m_hasPending || m_pending.pairId != pid)
				return {{"status", "timeout"}};
		}
		QThread::msleep(50);
	}
	QMutexLocker l(&m_m);
	if (m_hasPending && m_pending.pairId == pid)
	{
		if (m_pending.decided)
		{
			m_hasPending = false;
			return m_pending.result;
		}
		m_hasPending = false;
		m_hasWin = false;
		log("pair", QStringLiteral("«%1»: время на подтверждение вышло").arg(name));
	}
	return {{"status", "timeout"}};
}

bool Host::decide(const QString& pairId, bool ok)
{
	QString dev;
	{
		QMutexLocker l(&m_m);
		if (!m_hasPending || m_pending.decided || m_pending.pairId != pairId)
			return false;
		Pending& p = m_pending;
		if (!ok)
			p.result = {{"status", "denied"}};
		else
		{
			QByteArray K(32, 0);
			for (auto& c : K)
				c = char(QRandomGenerator::system()->bounded(256));
			const double n = now();
			const QJsonObject old = m_devs.value(p.devId);
			const bool temp = p.tempHours > 0;
			const QStringList perms = temp ? TempPerms : DefaultPerms; // права при повторной привязке не наследуются
			QJsonObject d{{"name", old.contains("name") ? old.value("name") : QJsonValue(p.name)},
						  {"room", old.value("room").toString()}, {"model", p.model}, {"app", p.app}, {"key", QString::fromLatin1(K.toHex())},
						  {"perms", toArray(perms)}, {"blocked", old.value("blocked").toBool()}, {"created", n}, {"last_seen", n},
						  {"last_ip", p.ip}, {"maxn", 0}, {"temp", temp}, {"expires", temp ? QJsonValue(n + p.tempHours * 3600.0) : QJsonValue()}};
			m_devs[p.devId] = d;
			m_guards.remove(p.devId);
			save();
			QString ct, tag;
			HostCrypto::pairWrap(p.mk, p.T, m_hostId, K, ct, tag);
			p.result = {{"status", "ok"}, {"ct", ct}, {"tag", tag}, {"host_id", m_hostId}, {"host_name", name()}, {"perms", castPerms(toArray(perms))}};
		}
		p.decided = true;
		m_hasWin = false;
		dev = p.devId;
	}
	if (ok)
	{
		kick(dev); // старые соединения жили на старом ключе и правах
		log("pair", "Доска привязана");
	}
	else
		log("pair", "Привязка отклонена");
	return true;
}

void Host::adopt(const QString& devId, const QString& boardName, const QString& model, const QString& app, const QString& keyHex, const QString& ip)
{
	{
		QMutexLocker l(&m_m);
		const double n = now();
		const QJsonObject old = m_devs.value(devId);
		QJsonObject d{{"name", old.contains("name") ? old.value("name") : QJsonValue(label(boardName, 60).isEmpty() ? devId : label(boardName, 60))},
					  {"room", old.value("room").toString()}, {"mac", old.value("mac").toString()}, {"model", label(model, 60)}, {"app", label(app, 20)},
					  {"key", keyHex}, {"perms", toArray(DefaultPerms)}, {"blocked", old.value("blocked").toBool()}, {"created", n}, {"last_seen", n},
					  {"last_ip", ip}, {"maxn", 0}, {"temp", false}, {"expires", QJsonValue()}, {"adopted", true}};
		m_devs[devId] = d;
		m_guards.remove(devId);
		save();
	}
	kick(devId);
	log("pair", QStringLiteral("«%1» (%2) привязана по ключу Veyon").arg(label(boardName, 60), ip));
}

bool Host::approve(const QString& pairId) { return decide(pairId, true); }
bool Host::deny(const QString& pairId) { return decide(pairId, false); }

// ---- устройства ----

bool Host::sign(const QString& devId, const QString& path, const QString& a, QMap<QString, QString>& params)
{
	QMutexLocker l(&m_m);
	const auto it = m_devs.constFind(devId);
	if (it == m_devs.constEnd())
		return false;
	m_outN = std::max(m_outN + 1, QDateTime::currentMSecsSinceEpoch() * 1000); // доска требует строгого роста
	params["h"] = m_hostId;
	params["n"] = QString::number(m_outN);
	params["a"] = a;
	params["s"] = HostCrypto::sign(it->value("key").toString(), path, params);
	return true;
}

bool Host::boardProves(const QString& devId, const QString& c, const QString& a, const QString& x)
{
	QMutexLocker l(&m_m);
	const auto it = m_devs.constFind(devId);
	return it != m_devs.constEnd() && x.size() == 64 && HostCrypto::equalHex(HostCrypto::mutual(it->value("key").toString(), "board", c, a), x);
}

QJsonArray Host::devices()
{
	QMutexLocker l(&m_m);
	QSet<QString> online;
	for (const auto& c : std::as_const(m_conns))
		online << c.dev;
	QList<QJsonObject> v;
	for (auto it = m_devs.begin(); it != m_devs.end(); ++it)
	{
		QJsonObject o = view(it.key(), it.value());
		o["online"] = online.contains(it.key());
		v << o;
	}
	std::sort(v.begin(), v.end(), [](const QJsonObject& a, const QJsonObject& b) {
		return a.value("name").toString().toLower() < b.value("name").toString().toLower();
	});
	QJsonArray r;
	for (const auto& o : v)
		r << o;
	return r;
}

bool Host::known(const QString& devId)
{
	QMutexLocker l(&m_m);
	return m_devs.contains(devId);
}

void Host::setMac(const QString& devId, const QString& mac)
{
	QMutexLocker l(&m_m);
	auto it = m_devs.find(devId);
	if (it == m_devs.end() || it->value("mac").toString() == mac)
		return;
	(*it)["mac"] = mac;
	save();
}

void Host::rename(const QString& devId, const QString& name, const QString& room)
{
	QMutexLocker l(&m_m);
	auto it = m_devs.find(devId);
	if (it == m_devs.end())
		return;
	const QString n = label(name, 60);
	(*it)["name"] = n.isEmpty() ? it->value("name") : QJsonValue(n);
	(*it)["room"] = label(room, 30);
	save();
}

void Host::block(const QString& devId, bool on)
{
	QString name;
	{
		QMutexLocker l(&m_m);
		auto it = m_devs.find(devId);
		if (it == m_devs.end())
			return;
		(*it)["blocked"] = on;
		save();
		name = it->value("name").toString();
	}
	if (on)
		kick(devId);
	log("device", QStringLiteral("«%1» %2").arg(name, on ? "заблокирована" : "разблокирована"));
}

bool Host::remove(const QString& devId)
{
	QString name;
	{
		QMutexLocker l(&m_m);
		auto it = m_devs.find(devId);
		if (it == m_devs.end())
			return false;
		name = it->value("name").toString();
		m_devs.erase(it);
		m_guards.remove(devId);
		save();
	}
	kick(devId);
	log("device", QStringLiteral("Привязка «%1» отозвана").arg(name));
	return true;
}

}
