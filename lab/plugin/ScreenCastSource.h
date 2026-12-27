// SPDX-License-Identifier: GPL-2.0-or-later
// «Показать экран ученика» видеопотоком: этот (ученический) ПК снимает свой экран, сжимает его в H.264
// (Media Foundation, захват и кодер - те же, что у caspian-host: lab/boards/host/src) и шлёт кадрами /stream2
// на POST /pcrelay?t=<ключ> ПК преподавателя; caspian-host раздаёт их остальным ученикам. Ключ и адреса
// присылает Master (ScreenCast::SourceStart, повторяется раз в 10 с). Связь пропала - подключается заново;
// ПК преподавателя отвечает 403 дольше 15 с (показ снят) - останавливается сам.
#pragma once

#include <QMutex>
#include <QString>
#include <QStringList>

#include <atomic>
#include <functional>
#include <thread>

class ScreenCastSource
{
public:
	ScreenCastSource(const QStringList& hosts, int port, const QString& token);
	~ScreenCastSource();

	void start();
	void stop();
	bool running() const
	{
		return m_running;
	}
	QString token() const
	{
		return m_token;
	}
	QString status() const;
	int framesSent() const
	{
		return m_sent;
	}
	// вызывается из потока источника, когда он остановился сам (показ снят)
	std::function<void()> onFinished;

	static constexpr int MaxWidth = 1600;
	static constexpr int Fps = 20;
	static constexpr int Kbps = 3500;

private:
	void run();
	void setStatus(const QString& text);

	const QStringList m_hosts;
	const int m_port;
	const QString m_token;
	std::thread m_thread;
	std::atomic<bool> m_stop{false}, m_running{false};
	std::atomic<int> m_sent{0};
	mutable QMutex m_m;
	QString m_status;
};
