// Трансляция: конвейер «захват -> H.264 -> TS» и зрители (по одному на открытый /stream).
// Правила доставки те же, что в pc/server.py: зритель начинает с ключевого кадра, не успевает принимать —
// очередь сбрасывается до следующего ключевого кадра, а при частых сбросах качество падает на ступень.
#pragma once

#include "Capture.h"
#include "TsMux.h"

#include <QByteArray>
#include <QList>
#include <QMutex>
#include <QString>
#include <QWaitCondition>

#include <atomic>
#include <deque>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

class Stream
{
public:
	struct Level { int width, fps, crf, kbps; };
	static const Level Levels[4];
	static const char* const LevelNames[4];

	class Viewer
	{
	public:
		QString dev;
		double started = 0;
		std::atomic<qint64> sent{0};
		// следующий кусок потока; false — зритель закрыт (поток кончился), timeoutMs прошёл — chunk пуст, closed=false
		bool pop(QByteArray& chunk, int timeoutMs, bool& closed);

	private:
		friend class Stream;
		QMutex m;
		QWaitCondition cv;
		std::deque<QByteArray> q;
		std::deque<double> qt; // /stream2: когда кадр встал в очередь (по нему, а не по объёму, решается сброс)
		qint64 size = 0;
		bool skip = true; // ждём ключевой кадр
		bool raw = false; // зритель нового потока /stream2: кадры H.264 и AAC по одному, без MPEG-TS
		bool closedFlag = false;
	};

	Stream(const QString& dataDir, std::function<void(const QString&)> log);
	~Stream();

	std::shared_ptr<Viewer> attach(const QString& dev, bool raw = false); // запускает конвейер, если он стоял
	void detach(const std::shared_ptr<Viewer>& v);      // последний ушёл — конвейер останавливается
	bool streaming() const { return m_running; }
	int viewers() const;
	QStringList viewerDevices() const;              // чьи доски сейчас смотрят
	void setPaused(bool p) { m_paused = p; }
	bool paused() const { return m_paused; }
	void setSound(bool on) { m_sound = on; }
	int level() const { return m_level; }
	void setFixedLevel(int level) { m_fixed = level; } // -1 — подстраивать под сеть
	void tick();                                       // раз в секунду: подстройка качества
	void closeDevice(const QString& dev);              // оборвать зрителей доски (отзыв, блок)
	void closeAll();                                   // оборвать всех: программа уходит в другую учётную запись
	QString sourceText() const;                        // что транслируется, для окна

private:
	void feed(const QByteArray& ts);
	// кадр для зрителей /stream2: type 1 - видео (Annex B, key - ключевой), 2 - звук (ADTS); pts100 - время в 100 нс от начала трансляции
	void feedRaw(int type, bool key, qint64 pts100, const QByteArray& payload);
	void pushRaw(Viewer& v, const QByteArray& frame, int type, bool key);
	void logDrop();
	void push(Viewer& v, const QByteArray* item);
	void start();                                      // вызывать под m_lock
	void stop();                                       // вызывать под m_lock, потоки останавливаются без неё
	void videoLoop(int generation);
	void audioLoop(int generation);
	void restartLevel(int level);

	QString m_dir;
	std::function<void(const QString&)> m_log;
	mutable QMutex m_lock;
	std::vector<std::shared_ptr<Viewer>> m_viewers;
	std::atomic<bool> m_running{false}, m_paused{false}, m_sound{true};
	std::atomic<int> m_level{0}, m_fixed{-1}, m_generation{0};
	std::atomic<bool> m_needKey{true};
	std::atomic<bool> m_hardwareFailed{false};
	std::atomic<bool> m_software{true}; // кодер видеокарты включается только по просьбе: на ПК 604 он зависал на минуту и дольше
	std::thread m_video, m_audio;
	Ts::Mux m_mux;
	QByteArray m_psi;
	std::vector<double> m_drops;
	double m_changed = 0, m_lastUp = 0, m_upAfter = 60;
	qint64 m_t0 = 0; // QPC в начале трансляции
};
