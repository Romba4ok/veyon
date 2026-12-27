// Сервер для досок: маршруты PROTOCOL.md §6 на порту 8765.., поиск по UDP 41234, локальный интерфейс для окна/Master.
#pragma once

#include "Caster.h"
#include "HostCore.h"
#include "InputCtl.h"
#include "HttpServer.h"
#include "Relay.h"
#include "Stream.h"

#include <QMutex>
#include <QSet>
#include <QString>
#include <atomic>
#include <memory>
#include <thread>

class HostServer
{
public:
	// dataDir — папка этой учётной записи (журнал, окно, источник), sharedDir — общая для всех записей (привязки досок)
	HostServer(const QString& dataDir, const QString& sharedDir);
	~HostServer();
	// порты: first.. для досок; udp — 41234. Возвращает порт досок или 0
	int start(int firstPort, int udpPort);
	void stop();
	bool listening() const { return m_run; }
	QString localUrl() const { return m_localUrl; }
	QString name() const;
	QString lanIp() const;
	HostCore::Host& host() { return *m_host; }
	void tick(); // раз в секунду
	void setHardware(bool on);
	void note(const QString& text) { log(text); }

private:
	void board(Http::Conn& c);
	void local(Http::Conn& c);
	void info(Http::Conn& c);
	void stream(Http::Conn& c, bool raw = false);
	// GET /pcstream?t=<ключ>: тот же поток /stream2 для ученических ПК (окно Veyon CCU), без звука; ключ выдаёт Master
	// через /api/pc/start и отзывает /api/pc/stop (все ПК отключаются)
	void pcStream(Http::Conn& c);
	// POST /pcrelay?t=<ключ источника>: ученический ПК шлёт свой экран кадрами /stream2 («Показать экран ученика»)
	void pcRelay(Http::Conn& c);
	static bool sameToken(const QString& given, const QString& expected);
	void ctl(Http::Conn& c);
	void apk(Http::Conn& c); // GET /update/<файл>.apk: обновление приложения для привязанных досок
	void announce();
	QJsonObject hostState();
	void log(const QString& text);
	QJsonObject auth(Http::Conn& c, const QString& perm, const std::function<QString()>& body = {});

	QString m_dir, m_token, m_localUrl;
	std::unique_ptr<HostCore::Host> m_host;
	std::unique_ptr<Stream> m_stream;
	std::unique_ptr<Caster> m_caster;
	Input::Controller m_input;
	Http::Server m_boards, m_local;
	int m_port = 0, m_udpPort = 41234;
	std::thread m_udpThread;
	std::atomic<bool> m_run{false};
	quintptr m_udp = ~quintptr(0);
	QMutex m_logM;
	QMutex m_pcM;
	QString m_pcToken;			// пусто - показ на ПК выключен
	QSet<QString> m_pcDevs;		// «pc:<адрес>» подключённых ПК
	bool m_pcRelay = false;		// показ экрана ученика: зрители /pcstream получают кадры из m_relay
	QString m_relayToken;		// ключ источника (ученического ПК), свой, не тот, что у зрителей
	int m_relayGen = 0;			// новый источник обрывает прежний
	Relay m_relay;
	qint64 m_pcRenewed = 0;		// Master продлевает показ раз в 10 с; 30 с без продления - показ снят (Master упал)
	void stopPc();
	bool m_failLogged = false; // «порт занят» пишем один раз, а не при каждой попытке
};
