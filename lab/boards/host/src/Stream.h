// Трансляция: конвейер «захват -> H.264 -> TS» и зрители (по одному на открытый /stream).
// Правила доставки те же, что в pc/server.py: зритель начинает с ключевого кадра, не успевает принимать —
// очередь сбрасывается до следующего ключевого кадра, а при частых сбросах качество падает на ступень.
// Качество своё у каждого устройства (dev): захват общий, кодер — на каждую ступень, которую кто-то смотрит;
// при смене ступени обрывается только этот зритель, при переподключении он получает поток новой ступени.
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
#include <map>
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
		int level = 0; // ступень качества, с которой зритель подключён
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
		std::vector<double> drops; // когда сбрасывалась очередь (забирает tick)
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
	void setHardware(bool on) { if (!m_hardwareFailed) m_software = !on; } // HwProbe: кодер видеокарты проверен; действует на кодеры, открытые после
	int level() const;                                 // лучшая ступень среди зрителей (для окна)
	int levelOf(const QString& dev) const;             // ступень устройства
	void setFixedLevel(int level);                     // -1 — подстраивать под сеть каждого зрителя
	void tick();                                       // раз в секунду: подстройка качества
	void closeDevice(const QString& dev);              // оборвать зрителей доски (отзыв, блок)
	void closeAll();                                   // оборвать всех: программа уходит в другую учётную запись
	QString sourceText() const;                        // что транслируется, для окна
	// что снимать: временный источник «Демонстрации» (пока она идёт), иначе source.json
	Capture::Source source() const;
	void setTemporarySource(const Capture::Source& s);
	void clearTemporarySource();
	bool hasTemporarySource() const;

private:
	struct DevState { int level = 0; std::vector<double> drops; double changed = 0, lastUp = 0, upAfter = 60; };
	void feed(int level, const QByteArray& ts);       // зрителям MPEG-TS этой ступени
	// кадр для зрителей /stream2 ступени level (-1 — всем, это звук): type 1 - видео (Annex B, key - ключевой), 2 - звук (ADTS); pts100 - время в 100 нс от начала трансляции
	// кому кадр /stream2: всем, только доскам или только ученическим ПК (зрители «pc:», /pcstream)
	enum class Audience { All, Boards, Pcs };
	void feedRaw(int level, int type, bool key, qint64 pts100, const QByteArray& payload, Audience audience = Audience::All);
	void pushRaw(Viewer& v, const QByteArray& frame, int type, bool key);
	void logDrop(const QString& dev);
	void usedLevels(bool used[4], bool ts[4]) const;
	void closeLevelChanged();                          // оборвать зрителей, чья ступень устарела
	void push(Viewer& v, const QByteArray* item);
	void start();                                      // вызывать под m_lock
	void stop();                                       // вызывать под m_lock, потоки останавливаются без неё
	void videoLoop(int generation);
	void audioLoop(int generation);

	QString m_dir;
	std::function<void(const QString&)> m_log;
	mutable QMutex m_lock;
	mutable QMutex m_sourceM;
	bool m_tempOn = false;
	Capture::Source m_temp;
	std::vector<std::shared_ptr<Viewer>> m_viewers;
	std::atomic<bool> m_running{false}, m_paused{false}, m_sound{true};
	std::atomic<int> m_fixed{-1}, m_generation{0};
	std::atomic<bool> m_needKey[4] = {true, true, true, true};
	std::atomic<bool> m_hardwareFailed{false};
	std::atomic<bool> m_software{true}; // кодер видеокарты - только после проверки HwProbe: на ПК 604 он зависал на минуту и дольше
	std::thread m_video, m_audio;
	Ts::Mux m_mux[4];
	QByteArray m_psi[4];
	std::map<QString, DevState> m_devs; // под m_lock
	qint64 m_t0 = 0; // QPC в начале трансляции
};
