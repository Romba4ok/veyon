// SPDX-License-Identifier: GPL-2.0-or-later
// «Трансляция» на ученическом ПК: экран преподавателя видеопотоком H.264 вместо VNC «Демонстрации».
// Поток отдаёт caspian-host.exe на ПК преподавателя (GET /pcstream?t=<ключ>, кадры как у /stream2, PROTOCOL.md),
// ключ и адреса присылает Master по каналу Veyon. Декодирует штатный декодер Windows (Media Foundation),
// поэтому ffmpeg на ученическом ПК не нужен. Окно закрывается само, когда поток кончился (преподаватель
// остановил показ или 10 с нет связи): блокировка ввода на весь экран не может остаться навсегда.
// Если ПК преподавателя оборвал поток (сменил этому ученику качество), окно подключается заново.

#pragma once

#include <QImage>
#include <QMutex>
#include <QStringList>
#include <QWidget>

#include <atomic>
#include <thread>

class ScreenCastDecoder;
class CastAudio;
class CastAudio;

class ScreenCastView : public QWidget
{
	Q_OBJECT
public:
	// hosts - адреса ПК преподавателя (пробуются по очереди); fullscreen - на весь экран поверх всех окон
	ScreenCastView(const QStringList& hosts, int port, const QString& token, bool fullscreen, QWidget* parent = nullptr);
	~ScreenCastView() override;

	void start();
	void stop();
	int frames() const
	{
		return m_frames;
	}
	// раскодировано звука, байт PCM (проверка castview_test)
	qint64 audioBytes() const
	{
		return m_audioBytes;
	}
	int audioFrames() const
	{
		return m_audioFrames;
	}
	QString error() const;
	// последний показанный кадр (для проверки)
	QImage picture() const;

Q_SIGNALS:
	void finished();		// поток кончился: окно можно закрывать
	void frameShown();

protected:
	void paintEvent(QPaintEvent* event) override;
	void closeEvent(QCloseEvent* event) override;

private:
	enum Result { Again, Lost, Finished }; // поток шёл и оборвался / не подключились / показ кончился
	void run();
	Result session(ScreenCastDecoder& decoder, CastAudio& audio, bool& streamed);
	void showFrame(const QImage& image);

	const QStringList m_hosts;
	const int m_port;
	const QString m_token;
	const bool m_fullscreen;
	std::thread m_thread;
	std::atomic<bool> m_stop{false};
	std::atomic<int> m_frames{0};
	std::atomic<qint64> m_audioBytes{0};
	std::atomic<int> m_audioFrames{0};
	mutable QMutex m_m;
	QImage m_image;
	QString m_error;
	bool m_allowClose = false;
};
