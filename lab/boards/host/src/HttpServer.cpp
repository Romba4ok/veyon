#include "HttpServer.h"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <QMutex>
#include <QHash>

#include <algorithm>

namespace Http
{

static void wsaInit()
{
	static bool done = [] {
		WSADATA d;
		WSAStartup(MAKEWORD(2, 2), &d);
		return true;
	}();
	(void)done;
}

Conn::~Conn()
{
	if (m_sock != ~quintptr(0))
		closesocket(m_sock);
}

void Conn::setTimeout(int ms)
{
	DWORD t = DWORD(ms);
	setsockopt(m_sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&t), sizeof t);
	setsockopt(m_sock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&t), sizeof t);
}

void Conn::setSendBuffer(int bytes) { setsockopt(m_sock, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&bytes), sizeof bytes); }

void Conn::setNoDelay()
{
	int one = 1;
	setsockopt(m_sock, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&one), sizeof one);
}

bool Conn::send(const char* data, int n)
{
	while (n > 0)
	{
		const int r = ::send(m_sock, data, n, 0);
		if (r <= 0)
			return false;
		data += r;
		n -= r;
	}
	return true;
}

int Conn::readSome(char* buf, int max)
{
	if (!m_buf.isEmpty())
	{
		const int n = int(std::min<qint64>(max, m_buf.size()));
		memcpy(buf, m_buf.constData(), n);
		m_buf.remove(0, n);
		m_bodyRead += n;
		return n;
	}
	const int r = ::recv(m_sock, buf, max, 0);
	if (r > 0)
		m_bodyRead += r;
	return r > 0 ? r : 0;
}

QByteArray Conn::read(qint64 n)
{
	QByteArray out;
	out.reserve(int(std::min<qint64>(n, 1 << 20)));
	char tmp[16384];
	while (out.size() < n)
	{
		const int r = readSome(tmp, int(std::min<qint64>(sizeof tmp, n - out.size())));
		if (r <= 0)
			break;
		out.append(tmp, r);
	}
	return out;
}

QByteArray Conn::readBody(qint64 limit)
{
	const qint64 n = std::min(req.contentLength, limit);
	return n > 0 ? read(n) : QByteArray();
}

static const char* statusText(int code)
{
	switch (code)
	{
	case 200: return "OK";
	case 400: return "Bad Request";
	case 403: return "Forbidden";
	case 404: return "Not Found";
	case 409: return "Conflict";
	case 413: return "Payload Too Large";
	case 422: return "Unprocessable Entity";
	case 429: return "Too Many Requests";
	case 500: return "Internal Server Error";
	case 501: return "Not Implemented";
	case 507: return "Insufficient Storage";
	default: return "Status";
	}
}

void Conn::reply(int code, const QByteArray& body, const QString& ctype)
{
	QByteArray h = "HTTP/1.0 " + QByteArray::number(code) + " " + statusText(code) + "\r\nContent-Type: " + ctype.toUtf8() +
				   "\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\nCache-Control: no-store\r\nConnection: close\r\n";
	if (code == 429)
		h += "Retry-After: 60\r\n";
	h += "\r\n";
	send(h + body);
}

bool Conn::startResponse(int code, const QString& ctype)
{
	return send("HTTP/1.0 " + QByteArray::number(code) + " " + statusText(code) + "\r\nContent-Type: " + ctype.toUtf8() +
				"\r\nCache-Control: no-store\r\n\r\n");
}

void Conn::drain()
{
	qint64 left = std::min<qint64>(std::max<qint64>(req.contentLength - m_bodyRead, 0), 16 << 20);
	const DWORD end = GetTickCount() + 3000;
	char tmp[65536];
	while (left > 0)
	{
		const int rest = int(end - GetTickCount());
		if (rest <= 0)
			break;
		setTimeout(rest);
		const int r = readSome(tmp, int(std::min<qint64>(left, sizeof tmp)));
		if (r <= 0)
			break;
		left -= r;
	}
}

void Conn::shutdown() { ::shutdown(m_sock, SD_BOTH); }

// ---- сервер ----

static QMutex g_perIpM;
static QHash<QString, int> g_perIp;

int Server::listen(int first, int count, bool bindAny, Handler h, int maxPerIp)
{
	wsaInit();
	m_handler = std::move(h);
	m_maxPerIp = maxPerIp;
	for (int port = first; port < first + count; ++port)
	{
		SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		if (s == INVALID_SOCKET)
			return 0;
		sockaddr_in a{};
		a.sin_family = AF_INET;
		a.sin_port = htons(u_short(port));
		a.sin_addr.s_addr = htonl(bindAny ? INADDR_ANY : INADDR_LOOPBACK);
		// без SO_REUSEADDR: на Windows он разрешил бы второй копии занять тот же порт
		if (bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0 && ::listen(s, 64) == 0)
		{
			m_listen = s;
			m_run = true;
			m_thread = std::thread([this] { loop(); });
			return port;
		}
		closesocket(s);
	}
	return 0;
}

void Server::stop()
{
	if (!m_run.exchange(false))
		return;
	closesocket(m_listen);
	m_listen = ~quintptr(0);
	if (m_thread.joinable())
		m_thread.join();
}

void Server::loop()
{
	while (m_run)
	{
		sockaddr_in peer{};
		int len = sizeof peer;
		SOCKET c = accept(m_listen, reinterpret_cast<sockaddr*>(&peer), &len);
		if (c == INVALID_SOCKET)
		{
			if (!m_run)
				break;
			Sleep(10);
			continue;
		}
		char ipbuf[64] = {};
		inet_ntop(AF_INET, &peer.sin_addr, ipbuf, sizeof ipbuf);
		const QString ip = QString::fromLatin1(ipbuf);
		{
			QMutexLocker l(&g_perIpM);
			if (g_perIp.value(ip) >= m_maxPerIp)
			{
				static const char busy[] = "HTTP/1.0 429 Too Many Requests\r\nRetry-After: 5\r\nContent-Length: 0\r\n\r\n";
				// отказ отдаём в отдельном потоке и закрываем вежливо: иначе непрочитанный запрос превращает
				// закрытие в RST, и клиент видит «соединение разорвано» вместо 429
				std::thread([c] {
					::send(c, busy, sizeof busy - 1, 0);
					::shutdown(c, SD_SEND);
					DWORD t = 300;
					setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&t), sizeof t);
					char tmp[2048];
					while (recv(c, tmp, sizeof tmp, 0) > 0)
					{
					}
					closesocket(c);
				}).detach();
				continue;
			}
			g_perIp[ip]++;
		}
		std::thread([this, c, ip] {
			Conn conn(c);
			conn.req.peerIp = ip;
			sockaddr_in la{};
			int ll = sizeof la;
			if (getsockname(c, reinterpret_cast<sockaddr*>(&la), &ll) == 0)
			{
				char b[64] = {};
				inet_ntop(AF_INET, &la.sin_addr, b, sizeof b);
				conn.req.localIp = QString::fromLatin1(b);
				conn.req.localPort = ntohs(la.sin_port);
			}
			conn.setTimeout(10000);
			// заголовки: до пустой строки, не больше 16 КБ
			QByteArray buf;
			char tmp[4096];
			bool ok = false;
			// заголовки целиком — не дольше 8 с (иначе «капающий» клиент держит поток и место в лимите бесконечно)
			const DWORD headersEnd = GetTickCount() + 8000;
			while (buf.size() <= 16384)
			{
				const int left = int(headersEnd - GetTickCount());
				if (left <= 0)
					break;
				conn.setTimeout(std::min(left, 10000));
				const int r = recv(c, tmp, sizeof tmp, 0);
				if (r <= 0)
					break;
				buf.append(tmp, r);
				const int i = buf.indexOf("\r\n\r\n");
				if (i >= 0)
				{
					const QList<QByteArray> lines = buf.left(i).split('\n');
					conn.m_buf = buf.mid(i + 4);
					const QList<QByteArray> first = lines.value(0).trimmed().split(' ');
					if (first.size() >= 2)
					{
						conn.req.method = QString::fromLatin1(first[0]);
						const QString target = QString::fromLatin1(first[1]);
						const int q = target.indexOf('?');
						conn.req.path = q < 0 ? target : target.left(q);
						conn.req.query = q < 0 ? QString() : target.mid(q + 1);
						for (int k = 1; k < lines.size(); ++k)
						{
							const int colon = lines[k].indexOf(':');
							if (colon > 0)
								conn.req.headers.insert(QString::fromLatin1(lines[k].left(colon)).trimmed().toLower(),
														QString::fromLatin1(lines[k].mid(colon + 1)).trimmed());
						}
						bool conv = false;
						const qint64 cl = conn.req.header("content-length").toLongLong(&conv);
						conn.req.contentLength = conv ? cl : -1;
						ok = true;
					}
					break;
				}
			}
			if (ok)
			{
				conn.setTimeout(10000);
				try
				{
					m_handler(conn);
				}
				catch (...)
				{
				}
			}
			{
				QMutexLocker l(&g_perIpM);
				if (--g_perIp[ip] <= 0)
					g_perIp.remove(ip);
			}
		}).detach();
	}
}

}
