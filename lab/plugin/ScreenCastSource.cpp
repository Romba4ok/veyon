// SPDX-License-Identifier: GPL-2.0-or-later

#include <QElapsedTimer>
#include <QTcpSocket>
#include <QThread>

#include <windows.h>
#include <mfapi.h>

#include <vector>

#include "Capture.h"
#include "MfEncoders.h"
#include "ScreenCastSource.h"


ScreenCastSource::ScreenCastSource(const QStringList& hosts, int port, const QString& token) :
	m_hosts(hosts),
	m_port(port),
	m_token(token)
{
}


ScreenCastSource::~ScreenCastSource()
{
	stop();
}


void ScreenCastSource::start()
{
	if (m_thread.joinable())
	{
		return;
	}
	m_stop = false;
	m_running = true;
	m_thread = std::thread([this]() { run(); });
}


void ScreenCastSource::stop()
{
	m_stop = true;
	if (m_thread.joinable())
	{
		m_thread.join();
	}
	m_running = false;
}


QString ScreenCastSource::status() const
{
	QMutexLocker locker(&m_m);
	return m_status;
}


void ScreenCastSource::setStatus(const QString& text)
{
	QMutexLocker locker(&m_m);
	m_status = text;
}


void ScreenCastSource::run()
{
	const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
	MFStartup(MF_VERSION, MFSTARTUP_LITE);
	{
		Capture::Grabber grab;
		Mf::H264Encoder encoder;
		std::vector<uchar> nv12;
		int encW = 0, encH = 0;
		LARGE_INTEGER frequency, start;
		QueryPerformanceFrequency(&frequency);
		QueryPerformanceCounter(&start);
		QElapsedTimer refused; // сколько ПК преподавателя отказывает (403)
		QElapsedTimer lastOk;  // когда ПК преподавателя последний раз принял поток
		lastOk.start();
		while (m_stop == false)
		{
			if (lastOk.elapsed() > 60000)
			{
				break; // минуту не принимают (ПК преподавателя выключен, Master закрыт): хватит
			}
			QTcpSocket socket;
			bool connected = false;
			for (const auto& host : m_hosts)
			{
				socket.connectToHost(host, quint16(m_port));
				if (socket.waitForConnected(3000))
				{
					connected = true;
					break;
				}
				socket.abort();
				if (m_stop)
				{
					break;
				}
			}
			if (connected == false)
			{
				setStatus(QStringLiteral("нет связи с ПК преподавателя"));
				for (int i = 0; i < 10 && m_stop == false; ++i)
				{
					QThread::msleep(100);
				}
				continue;
			}
			socket.setSocketOption(QAbstractSocket::LowDelayOption, 1);
			socket.write("POST /pcrelay?t=" + m_token.toLatin1() + " HTTP/1.0\r\nHost: " + socket.peerName().toLatin1() +
						 "\r\nContent-Type: application/x-caspian-frames\r\n\r\n");
			socket.flush();
			encW = 0; // новое соединение начинается с ключевого кадра: кодер заново
			// ПК преподавателя отвечает сразу: 200 - принимает поток, 403 - показ снят (ключ устарел)
			QByteArray head;
			for (int i = 0; i < 30 && m_stop == false && head.contains("\r\n") == false; ++i)
			{
				if (socket.waitForReadyRead(100) || socket.bytesAvailable() > 0)
				{
					head += socket.readAll();
				}
				else if (socket.state() != QAbstractSocket::ConnectedState)
				{
					break;
				}
			}
			if (head.startsWith("HTTP/1.0 200") == false && head.startsWith("HTTP/1.1 200") == false)
			{
				if (head.isEmpty() == false && refused.isValid() == false)
				{
					refused.start();
				}
				setStatus(head.isEmpty() ? QStringLiteral("ПК преподавателя не ответил") : QStringLiteral("ПК преподавателя отказал: показ снят"));
				socket.abort();
				if (refused.isValid() && refused.elapsed() > 15000)
				{
					break; // показ давно снят, а Master молчит (закрыт): хватит
				}
				for (int i = 0; i < 10 && m_stop == false; ++i)
				{
					QThread::msleep(100);
				}
				continue;
			}
			refused.invalidate();
			setStatus(QStringLiteral("экран передаётся"));
			const double period = 1.0 / Fps;
			LARGE_INTEGER t;
			QueryPerformanceCounter(&t);
			double next = double(t.QuadPart) / double(frequency.QuadPart);
			while (m_stop == false && socket.state() == QAbstractSocket::ConnectedState)
			{
				socket.waitForReadyRead(0);
				if (socket.bytesAvailable() > 0)
				{
					socket.readAll();
				}
				lastOk.start();
				// своя сеть не успевает - кадры не копятся, после затора - ключевой кадр
				if (socket.bytesToWrite() > 2 * 1024 * 1024)
				{
					socket.waitForBytesWritten(50);
					encW = 0;
					continue;
				}
				const auto monitors = Capture::monitors();
				if (monitors.isEmpty())
				{
					QThread::msleep(200);
					continue;
				}
				const auto& m = monitors.constFirst();
				if (grab.grab(Capture::Rect{m.x, m.y, m.w, m.h}, true))
				{
					int dw = std::min(MaxWidth, grab.width()) & ~1;
					int dh = int(qint64(grab.height()) * dw / std::max(grab.width(), 1)) & ~1;
					dw = std::max(dw, 64);
					dh = std::max(dh, 64);
					if (dw != encW || dh != encH)
					{
						QString error;
						// программный кодер: кодер видеокарты на ученических ПК не проверен и может зависнуть
						if (encoder.open(dw, dh, Fps, Kbps, Fps, &error, false) == false)
						{
							setStatus(QStringLiteral("кодер H.264 не запустился: ") + error);
							QThread::msleep(1000);
							continue;
						}
						encW = dw;
						encH = dh;
						nv12.assign(size_t(dw) * dh * 3 / 2, 0);
					}
					Capture::toNv12(grab.bgra(), grab.width(), grab.height(), encW, encH, nv12.data());
					QueryPerformanceCounter(&t);
					const qint64 pts100 = (t.QuadPart - start.QuadPart) * 10'000'000 / frequency.QuadPart;
					encoder.encode(nv12.data(), pts100, false, [&](const QByteArray& frame, bool key, qint64 time) {
						QByteArray head;
						head.reserve(14);
						head.append(char(1));
						head.append(char(key ? 1 : 0));
						const quint32 n = quint32(frame.size());
						const quint64 us = quint64(std::max<qint64>(time, 0) / 10);
						for (int i = 0; i < 4; ++i)
						{
							head.append(char((n >> (8 * i)) & 0xFF));
						}
						for (int i = 0; i < 8; ++i)
						{
							head.append(char((us >> (8 * i)) & 0xFF));
						}
						socket.write(head + frame);
						++m_sent;
					});
					socket.flush();
				}
				next += period;
				QueryPerformanceCounter(&t);
				const double wait = next - double(t.QuadPart) / double(frequency.QuadPart);
				if (wait > 0)
				{
					socket.waitForBytesWritten(int(wait * 1000));
					QueryPerformanceCounter(&t);
					const double rest = next - double(t.QuadPart) / double(frequency.QuadPart);
					if (rest > 0)
					{
						QThread::msleep(ulong(rest * 1000));
					}
				}
				else if (wait < -0.5)
				{
					next = double(t.QuadPart) / double(frequency.QuadPart);
				}
			}
			socket.abort();
			for (int i = 0; i < 10 && m_stop == false; ++i)
			{
				QThread::msleep(100);
			}
		}
	}
	MFShutdown();
	if (com)
	{
		CoUninitialize();
	}
	m_running = false;
	if (m_stop == false && onFinished)
	{
		onFinished();
	}
}
