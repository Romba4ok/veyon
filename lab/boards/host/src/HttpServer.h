// Небольшой HTTP/1.0-сервер на блокирующих сокетах Windows: поток на соединение, Connection: close.
// Нужен потому, что поток MPEG-TS идёт в сокет без остановки, а Qt-сокеты привязаны к потоку и тут мешают.
#pragma once

#include <QByteArray>
#include <QMap>
#include <QString>

#include <atomic>
#include <functional>
#include <thread>

namespace Http
{

struct Request
{
	QString method, path, query, peerIp, localIp;
	int localPort = 0;
	QMap<QString, QString> headers; // ключи строчными
	qint64 contentLength = -1;
	QString header(const QString& k) const { return headers.value(k.toLower()); }
};

class Conn
{
public:
	explicit Conn(quintptr sock) : m_sock(sock) {}
	~Conn();
	Request req;
	void setTimeout(int ms);
	void setSendBuffer(int bytes);
	void setNoDelay();
	bool send(const char* data, int n); // false — соединение разорвано
	bool send(const QByteArray& b) { return send(b.constData(), int(b.size())); }
	QByteArray read(qint64 n);          // ровно n байт или меньше при обрыве
	int readSome(char* buf, int max);   // сколько пришло (0 — конец)
	void reply(int code, const QByteArray& body = {}, const QString& ctype = QStringLiteral("text/plain; charset=utf-8"));
	void json(const QByteArray& body, int code = 200) { reply(code, body, QStringLiteral("application/json; charset=utf-8")); }
	void drain();            // слить остаток тела (не больше 16 МБ и 3 с): иначе закрытие сокета рвёт ответ клиенту
	void shutdown();         // из другого потока: разбудить и оборвать
	bool startResponse(int code, const QString& ctype); // заголовки потока без Content-Length
	qint64 bodyRead() const { return m_bodyRead; }
	QByteArray readBody(qint64 limit); // тело по Content-Length (Deny 400/413 выше по стеку проверяет вызывающий)

private:
	friend class Server;
	quintptr m_sock;
	QByteArray m_buf; // уже прочитанное после заголовков
	qint64 m_bodyRead = 0;
};

class Server
{
public:
	using Handler = std::function<void(Conn&)>;
	Server() = default;
	~Server() { stop(); }
	// слушает первый свободный порт из [first, first+count); bindAny=false — только 127.0.0.1. Возвращает порт или 0.
	int listen(int first, int count, bool bindAny, Handler h, int maxPerIp = 64);
	void stop();

private:
	void loop();
	quintptr m_listen = ~quintptr(0);
	std::thread m_thread;
	std::atomic<bool> m_run{false};
	Handler m_handler;
	int m_maxPerIp = 64;
};

}
