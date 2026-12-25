// «Показать мой экран»: ПК сам включает показ на привязанных досках (PROTOCOL §8: /h/hello, /h/cast, /h/stop к агенту
// доски на порту 8790). Повторяет Caster из lab/boards/pc/cast.py; ответы /api/cast* в той же форме, что у Python-версии.
#pragma once

#include "HostCore.h"
#include "Stream.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QMutex>
#include <QStringList>

#include <atomic>
#include <functional>
#include <thread>

class Caster
{
public:
	static constexpr int BoardPort = 8790;

	Caster(HostCore::Host& host, Stream& stream, std::function<void(const QString&)> log);
	~Caster();

	QJsonObject state();                                             // доски, идущие показы, чем кончились команды
	QJsonArray start(const QStringList& devIds, int streamPort);     // параллельно; результат по каждой доске
	QJsonArray stop(const QString& devId);                           // пусто — всем
	// обновить приложение на досках: доска сама скачивает /update/<apk> с этого ПК (build — номер сборки после «+»)
	QJsonArray update(const QStringList& devIds, int streamPort, int build, const QString& version);
	static int apkBuild(QString* version = nullptr);                 // версия APK, которые раздаёт ПК; 0 — их нет
	static QString apkDir();
	// экран доски на ПК (окно «Экран доски» в Master): снимок JPEG, команда управления, состояние службы на доске.
	// Пустая строка - успех; подлинность доски по её адресу проверяется не реже раза в минуту (/h/hello)
	QString boardShot(const QString& devId, int width, QByteArray* jpeg);
	QString boardCmd(const QString& devId, const QMap<QString, QString>& params);
	QString boardState(const QString& devId, QByteArray* json);
	// включить доску по сети (Wake-on-LAN на её MAC): работает, если это разрешено в настройках самой доски
	// mac/ip из Configurator - если ПК ещё не узнал их сам; без devId - доска, ещё не привязанная к этому ПК
	QString wake(const QString& devId, const QString& mac = {}, const QString& ip = {});
	// привязать доску по ключу Veyon (§5а), без кода: адрес - ip или по MAC (таблица ARP, при нужде - опрос подсети).
	// Ответ {ok, dev_id, name, ip, error}
	QJsonObject adopt(const QString& ip, const QString& mac, int streamPort, const QString& hostName);
	static bool adoptKeyAvailable(QString* name = nullptr);           // есть ли на этом ПК закрытый ключ Veyon
	// передать уже привязанной доске открытые ключи Veyon этого ПК (к каждому своему закрытому): пустая строка - успех
	QString trust(const QString& devId, QStringList* names = nullptr);
	void tick();                                                     // раз в секунду: кто не подключился или ушёл
	void forget();                                                   // забыть показы, ничего не посылая доскам (смена учётной записи)

private:
	struct Session
	{
		double t = 0, gone = 0;
		bool live = false;
	};
	struct Result
	{
		bool ok = false;
		QString error;
		double t = 0;
	};

	QHash<QString, QJsonObject> devices(); // dev_id -> запись без ключа
	QString command(const QString& devId, const QString& ip, const QString& path, QMap<QString, QString> params, QByteArray* body = nullptr,
					int maxBody = 512, int timeout = 4000);
	QString boardReady(const QString& devId, QString* ip); // доска привязана, адрес известен и подтверждён
	QJsonObject result(const QString& devId, const QString& name, const QString& error);
	QString hello(const QString& devId, const QString& ip, const QString& name); // подлинность доски и версия её приложения
	// запрос без подписи к агенту доски (привязка по ключу): код HTTP (0 - нет связи) и тело
	int raw(const QString& ip, const QByteArray& method, const QByteArray& pathQuery, const QByteArray& body, QByteArray* reply, int timeout = 4000);
	static QString ipForMac(const QString& mac, bool sweep); // адрес по MAC из таблицы ARP; sweep - сперва опросить свои подсети

	HostCore::Host& m_host;
	Stream& m_stream;
	std::function<void(const QString&)> m_log;
	QMutex m_m;
	QHash<QString, Session> m_sessions;
	QHash<QString, Result> m_results;
	QHash<QString, QJsonObject> m_apps; // dev_id -> {v, vn}: версия приложения по последнему /h/hello
	QHash<QString, QPair<QString, double>> m_proven; // dev_id -> (адрес, когда доска по нему подтвердилась)
	// «в сети» для карты и списка: раз в 10 с - открывается ли соединение с приложением на доске (порт 8790, без запроса)
	QHash<QString, double> m_reachable; // dev_id -> когда соединение последний раз открылось
	std::thread m_probe;
	std::atomic<bool> m_probing{false};
	double m_probeAt = 0;
	void probe(const QList<QPair<QString, QString>>& targets);
};
