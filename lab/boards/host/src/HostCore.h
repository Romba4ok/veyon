// Ядро сервера показа: привязанные доски, права, сопряжение, проверка запросов, сеанс управления
// (повторяет lab/boards/pc/host.py; формат devices.json и host.json тот же). Потокобезопасно.
#pragma once

#include "HostCrypto.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QMutex>
#include <QRecursiveMutex>
#include <QSet>
#include <QString>

#include <functional>

namespace HostCore
{

constexpr int Proto = 1;
extern const QStringList DefaultPerms; // так записывается в devices.json: тот же файл читает Python-версия
extern const QStringList TempPerms;
constexpr double CtlTimeout = 5; // нет событий и hb дольше - сеанс управления закрывается
constexpr int PairTtl = 300, PairWait = 90, PairTries = 5, PairBegins = 3, PairBeginsAll = 10;

// отказ с HTTP-кодом и коротким текстом (PROTOCOL §2)
struct Deny
{
	int code;
	QString text;
};

QJsonArray castPerms(const QJsonValue& stored); // что из записанных прав относится к трансляции
QString label(const QString& s, int n); // подпись от доски: без управляющих символов, ограничена

class Host
{
public:
	using Log = std::function<void(const QString& kind, const QString& text)>;

	// dir — общая папка: host.json и devices.json (привязки досок) одни на все учётные записи этого ПК
	explicit Host(const QString& dir, Log log = {}, std::function<QString()> name = {});
	void reload(); // перечитать devices.json: пока работала программа другой учётной записи, привязки могли измениться

	QString hostId() const { return m_hostId; }
	QString name() const { return m_name ? m_name() : QStringLiteral("PC"); }
	static double now();

	// проверка подписанного запроса (§2); body — функция, читающая тело (после верной подписи по query), вернёт sha256 hex
	QJsonObject check(const QString& path, const QMap<QString, QString>& params, const QString& ip, const QString& perm = {},
					  const std::function<QString()>& body = {}, const QString& localIp = {}, int localPort = 0);
	void checkIp(const QString& ip);
	bool allowed(const QString& devId, const QString& perm);

	// соединения: отзыв закрывает их сразу
	int registerConn(const QString& devId, const QString& need, std::function<void()> close);
	void unregisterConn(int token);
	int kick(const QString& devId);
	void sweep(); // раз в секунду

	QString mutualX(const QString& devId, const QString& c, const QString& a);

	// запросы ПК -> доска (§8): дописывает h, n, a и подпись s ключом этой доски; false — не привязана
	bool sign(const QString& devId, const QString& path, const QString& a, QMap<QString, QString>& params);
	// ответ /h/hello доказывает, что по адресу a именно эта доска
	bool boardProves(const QString& devId, const QString& c, const QString& a, const QString& x);

	// сопряжение (§5)
	QJsonObject openPairing(int tempHours = 0);
	void closePairing();
	bool pairingOpen();
	QJsonObject pairingState();
	QJsonObject pairBegin(const QJsonObject& body, const QString& ip);
	QJsonObject pairFinish(const QJsonObject& body, const QString& ip); // блокируется до решения пользователя
	bool approve(const QString& pairId);
	bool deny(const QString& pairId);
	// привязка по ключу Veyon (§5а): доска уже вывела тот же K; записываем её, как после подтверждённого сопряжения
	void adopt(const QString& devId, const QString& name, const QString& model, const QString& app, const QString& keyHex, const QString& ip);

	// устройства
	QJsonArray devices();
	void rename(const QString& devId, const QString& name, const QString& room);
	// MAC-адрес доски (по таблице ARP, пока доска в сети): для включения по сети «волшебным пакетом»
	void setMac(const QString& devId, const QString& mac);
	void block(const QString& devId, bool on);
	bool remove(const QString& devId);
	bool known(const QString& devId);

	// права: набор из известных (view, audio, control, files_get, files_put, autoconnect); потерянные закрывают соединения сразу
	bool setPerms(const QString& devId, const QStringList& perms);

	// управление ПК с доски: один управляющий за раз
	void throttle(const QString& devId, int perSec = 150);
	bool controlFree();
	QJsonObject controlState(); // пусто, если никто не управляет
	void ctlBegin(const QString& devId, const QString& session, std::function<void(const QString&)> onClose);
	bool ctlTouch(const QString& devId, const QString& session);
	bool ctlEnd(const QString& devId = {}, const QString& session = {}, const QString& why = QStringLiteral("закрыт"));

	void log(const QString& kind, const QString& text);

private:
	struct Session { QString devId, name, model, app, ip; double t; QByteArray S; QString T; };
	struct Pending
	{
		QString pairId, name, model, ip, app, devId, T, sas;
		QByteArray mk;
		int tempHours = 0;
		QJsonObject replaces, result;
		bool decided = false;
	};
	struct Window { QString code; double expires; int bad = 0; bool used = false; int tempHours = 0; int begins = 0; QHash<QString, int> bips; };
	struct Conn { QString dev, need; std::function<void()> close; };

	void save();
	bool winOpen() const;
	void fail(const QString& ip, const QString& why, const QString& kind = QStringLiteral("auth"));
	bool addrOk(const QString& a, const QString& localIp, int localPort);
	bool decide(const QString& pairId, bool ok);
	QJsonObject view(const QString& d, const QJsonObject& dev) const;
	int kickWhere(const std::function<bool(const Conn&)>& pred);

	QString m_dir, m_hostId;
	Log m_log;
	std::function<QString()> m_name;
	mutable QRecursiveMutex m_m;
	QMap<QString, QJsonObject> m_devs;
	QHash<QString, HostCrypto::Guard> m_guards;
	QHash<QString, QList<double>> m_fails;
	QHash<QString, double> m_banned;
	QHash<QString, QPair<double, int>> m_begins;
	bool m_hasWin = false;
	Window m_win;
	QHash<QString, Session> m_sessions;
	bool m_hasPending = false;
	Pending m_pending;
	QHash<int, Conn> m_conns;
	struct Ctl { QString dev, session, name; int tok = 0; double last = 0, since = 0; std::function<void(const QString&)> close; };
	bool m_hasCtl = false;
	Ctl m_ctl;
	QHash<QString, QPair<qint64, int>> m_rates;
	int m_tok = 0;
	qint64 m_outN = 0;
};

}
