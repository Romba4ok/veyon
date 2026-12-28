#include "Stream.h"

#include "AudioCapture.h"
#include "HwProbe.h"
#include "MfEncoders.h"

#include <QDateTime>
#include <QFile>
#include <QMutexLocker>

#include <algorithm>
#include <chrono>

const Stream::Level Stream::Levels[4] = {{1920, 25, 23, 6000}, {1280, 25, 24, 3000}, {960, 20, 26, 1500}, {640, 15, 28, 700}};
const char* const Stream::LevelNames[4] = {"максимальное", "высокое", "среднее", "низкое"};

static double nowSec() { return QDateTime::currentMSecsSinceEpoch() / 1000.0; }
static double mono()
{
	using namespace std::chrono;
	return duration<double>(steady_clock::now().time_since_epoch()).count();
}

bool Stream::Viewer::pop(QByteArray& chunk, int timeoutMs, bool& closed)
{
	QMutexLocker l(&m);
	if (q.empty() && !closedFlag)
		cv.wait(&m, unsigned(timeoutMs));
	closed = false;
	if (closedFlag) // отзыв и остановка обрывают сразу, накопленное не досылается
	{
		closed = true;
		return false;
	}
	if (!q.empty())
	{
		chunk = std::move(q.front());
		q.pop_front();
		if (!qt.empty())
			qt.pop_front();
		size -= chunk.size();
		return true;
	}
	chunk.clear();
	return true;
}

Stream::Stream(const QString& dataDir, std::function<void(const QString&)> log) : m_dir(dataDir), m_log(std::move(log)) {}

Stream::~Stream()
{
	{
		QMutexLocker l(&m_lock);
		for (auto& v : m_viewers)
			push(*v, nullptr);
		m_viewers.clear();
		stop();
	}
	if (m_video.joinable())
		m_video.join();
	if (m_audio.joinable())
		m_audio.join();
}

int Stream::viewers() const
{
	QMutexLocker l(&m_lock);
	return int(m_viewers.size());
}

QStringList Stream::viewerDevices() const
{
	QMutexLocker l(&m_lock);
	QStringList list;
	for (const auto& v : m_viewers)
		list << v->dev;
	return list;
}

Capture::Source Stream::source() const
{
	{
		QMutexLocker l(&m_sourceM);
		if (m_tempOn)
			return m_temp;
	}
	return Capture::loadSource(m_dir + "/source.json");
}

void Stream::setTemporarySource(const Capture::Source& s)
{
	QMutexLocker l(&m_sourceM);
	m_temp = s;
	m_tempOn = true;
}

void Stream::clearTemporarySource()
{
	QMutexLocker l(&m_sourceM);
	m_tempOn = false;
}

bool Stream::hasTemporarySource() const
{
	QMutexLocker l(&m_sourceM);
	return m_tempOn;
}

QString Stream::sourceText() const
{
	const auto s = source();
	const auto ms = Capture::monitors();
	const int n = std::clamp(s.monitor, 0, int(ms.size()) - 1);
	if (s.mode == Capture::Source::WindowMode)
		return QStringLiteral("Окно «%1»").arg(s.window);
	if (s.mode == Capture::Source::AreaMode)
		return QStringLiteral("Область %1×%2 на мониторе %3").arg(s.w).arg(s.h).arg(n + 1);
	return QStringLiteral("Монитор %1%2, %3×%4").arg(n + 1).arg(ms[n].primary ? QStringLiteral(" (основной)") : QString()).arg(ms[n].w).arg(ms[n].h);
}

// зритель не успевает — сбросить очередь до ключевого кадра: лучше мигнуть, чем копить задержку
void Stream::push(Viewer& v, const QByteArray* item)
{
	QMutexLocker l(&v.m);
	if (!item)
	{
		v.closedFlag = true;
		v.cv.wakeAll();
		return;
	}
	if (v.closedFlag)
		return;
	QByteArray data = *item;
	if (v.skip)
	{
		const int i = Ts::keyAt(data);
		if (i < 0)
			return;
		data = m_psi[v.level] + data.mid(i);
		v.skip = false;
	}
	const qint64 limit = qint64(Levels[v.level].kbps) * 1000 / 8 * 3 / 2; // около полутора секунд потока
	if (v.size + data.size() > limit)
	{
		v.q.clear();
		v.size = 0;
		v.skip = true;
		v.drops.push_back(mono());
		logDrop(v.dev);
		return;
	}
	v.size += data.size();
	v.q.push_back(std::move(data));
	v.cv.wakeOne();
}

void Stream::feed(int level, const QByteArray& ts)
{
	for (int i = 0; i + Ts::Packet <= ts.size(); i += Ts::Packet)
	{
		const int pid = Ts::pidOf(ts.constData() + i);
		if (pid == 0 || pid == Ts::PidPmt)
		{
			// последние PAT и PMT: без них декодер не поймёт поток, начатый с середины
			QMutexLocker l(&m_lock);
			QByteArray& psi = m_psi[level];
			if (pid == 0)
				psi = QByteArray(ts.constData() + i, Ts::Packet) + (psi.size() > Ts::Packet ? psi.mid(Ts::Packet) : QByteArray());
			else
				psi = psi.left(Ts::Packet) + QByteArray(ts.constData() + i, Ts::Packet);
		}
	}
	if (m_paused)
		return;
	std::vector<std::shared_ptr<Viewer>> list;
	{
		QMutexLocker l(&m_lock);
		list = m_viewers;
	}
	for (auto& v : list)
		if (!v->raw && v->level == level)
			push(*v, &ts);
}

// Кадр /stream2: 14 байт заголовка (type u8, flags u8 [бит 0 - ключевой], длина u32, время мкс u64, всё little-endian) и данные.
void Stream::feedRaw(int level, int type, bool key, qint64 pts100, const QByteArray& payload, Audience audience)
{
	if (m_paused)
		return;
	std::vector<std::shared_ptr<Viewer>> list;
	{
		QMutexLocker l(&m_lock);
		for (auto& v : m_viewers)
		{
			const bool pc = v->dev.startsWith("pc:");
			if (v->raw && (level < 0 || v->level == level) &&
				(audience == Audience::All || (audience == Audience::Pcs) == pc))
				list.push_back(v);
		}
	}
	if (list.empty())
		return;
	QByteArray f;
	f.reserve(14 + payload.size());
	f.append(char(type));
	f.append(char(key ? 1 : 0));
	const quint32 n = quint32(payload.size());
	const quint64 us = quint64(std::max<qint64>(pts100, 0) / 10);
	for (int i = 0; i < 4; ++i)
		f.append(char((n >> (8 * i)) & 0xFF));
	for (int i = 0; i < 8; ++i)
		f.append(char((us >> (8 * i)) & 0xFF));
	f.append(payload);
	for (auto& v : list)
		pushRaw(*v, f, type, key);
}

// очередь зрителя /stream2 короткая (около полусекунды): лучше пропустить до ключевого кадра, чем копить задержку
void Stream::pushRaw(Viewer& v, const QByteArray& frame, int type, bool key)
{
	QMutexLocker l(&v.m);
	if (v.closedFlag)
		return;
	if (type == 1)
	{
		if (v.skip)
		{
			if (!key)
				return;
			v.skip = false;
		}
	}
	// сброс - только если доска не забрала кадр 1 с (Wi-Fi телефона замирает на доли секунды); ключевой кадр в пустую очередь проходит всегда, каким бы большим он ни был
	// (по объёму нельзя: ключевой кадр экрана 1080p сам больше полсекунды потока, и сброс шёл по кругу)
	const double t = mono();
	if (!v.qt.empty() && t - v.qt.front() > 1.0)
	{
		v.q.clear();
		v.qt.clear();
		v.size = 0;
		v.skip = true;
		m_needKey[v.level] = true; // следующий ключевой кадр сразу, не через секунду
		v.drops.push_back(mono());
		logDrop(v.dev);
		return;
	}
	v.size += frame.size();
	v.q.push_back(frame);
	v.qt.push_back(t);
	v.cv.wakeOne();
}

// одинаковые строки о сбросе - не чаще раза в 5 с, со счётом пропущенных
void Stream::logDrop(const QString& dev)
{
	static std::atomic<double> last{0};
	static std::atomic<int> skipped{0};
	const double t = mono();
	if (t - last.load() < 5)
	{
		++skipped;
		return;
	}
	last = t;
	const int n = skipped.exchange(0);
	m_log(QStringLiteral("зритель %1 не успевает принимать (сеть/Wi-Fi), сброс до ключевого кадра").arg(dev) + (n ? QStringLiteral(" (ещё %1 раз за 5 с)").arg(n) : QString()));
}

std::shared_ptr<Stream::Viewer> Stream::attach(const QString& dev, bool raw)
{
	auto v = std::make_shared<Viewer>();
	v->dev = dev;
	v->raw = raw;
	v->started = nowSec();
	// потоки прошлого запуска (кодер мог умереть сам) дожидаемся вне блокировки: на выходе они берут её сами
	std::thread vt, at;
	{
		QMutexLocker l(&m_lock);
		if (!m_running)
		{
			vt = std::move(m_video);
			at = std::move(m_audio);
		}
	}
	if (vt.joinable())
		vt.join();
	if (at.joinable())
		at.join();
	QMutexLocker l(&m_lock);
	v->level = m_fixed >= 0 ? std::clamp(m_fixed.load(), 0, 3) : m_devs[dev].level;
	m_viewers.push_back(v);
	m_needKey[v->level] = true; // новому зрителю не ждать до секунды: кодер выдаст ключевой кадр сразу
	if (!m_running)
		start();
	return v;
}

void Stream::detach(const std::shared_ptr<Viewer>& v)
{
	std::thread vt, at;
	{
		QMutexLocker l(&m_lock);
		m_viewers.erase(std::remove(m_viewers.begin(), m_viewers.end(), v), m_viewers.end());
		if (m_viewers.empty() && m_running)
		{
			stop();
			m_paused = false; // пауза не должна пережить трансляцию
			vt = std::move(m_video);
			at = std::move(m_audio);
		}
	}
	if (vt.joinable())
		vt.join();
	if (at.joinable())
		at.join();
}

void Stream::closeDevice(const QString& dev)
{
	std::vector<std::shared_ptr<Viewer>> hit;
	{
		QMutexLocker l(&m_lock);
		for (auto& v : m_viewers)
			if (v->dev == dev)
				hit.push_back(v);
	}
	for (auto& v : hit)
		push(*v, nullptr);
}

void Stream::closeAll()
{
	std::vector<std::shared_ptr<Viewer>> all;
	{
		QMutexLocker l(&m_lock);
		all = m_viewers;
	}
	for (auto& v : all)
		push(*v, nullptr);
}

void Stream::start()
{
	m_running = true;
	const int gen = ++m_generation;
	LARGE_INTEGER c;
	QueryPerformanceCounter(&c);
	m_t0 = c.QuadPart;
	m_video = std::thread([this, gen] { videoLoop(gen); });
	m_audio = std::thread([this, gen] { audioLoop(gen); });
	m_log(QStringLiteral("трансляция началась"));
}

void Stream::stop()
{
	m_running = false;
	++m_generation;
}

static qint64 qpcNow()
{
	LARGE_INTEGER c;
	QueryPerformanceCounter(&c);
	return c.QuadPart;
}

static qint64 qpcFreq()
{
	static const qint64 f = [] {
		LARGE_INTEGER x;
		QueryPerformanceFrequency(&x);
		return x.QuadPart;
	}();
	return f;
}

// какие ступени кто-то смотрит; ts - среди них есть зрители MPEG-TS (им нужен свой мультиплексор со звуком)
void Stream::usedLevels(bool used[4], bool ts[4]) const
{
	for (int i = 0; i < 4; ++i)
		used[i] = ts[i] = false;
	QMutexLocker l(&m_lock);
	for (const auto& v : m_viewers)
	{
		used[v->level] = true;
		if (!v->raw)
			ts[v->level] = true;
	}
}

// Один захват на всех, кодер - на каждую ступень, которую смотрят. Ступень без зрителей закрывается сразу.
void Stream::videoLoop(int gen)
{
	struct Lane
	{
		Mf::H264Encoder enc;
		std::vector<uchar> nv12;
		int w = 0, h = 0, fails = 0;
		int sinceKey = 0;                    // кадров подано кодеру после последнего ключевого на выходе
		double next = 0, lastEncode = 0, lastKey = 0;
		double keyAsked = 0, reopenAt = 0;   // когда попросили ключевой кадр (0 - он уже пришёл) и когда последний раз открывали кодер ради него
		bool reopenQuiet = false;            // кодер открывается заново ради ключевого кадра: в журнал не писать
		bool dirty = true;                   // картинка менялась после последнего кадра этой ступени
		qint64 encFails = 0;
		double unused = 0;                   // с какого времени ступень никто не смотрит (0 - смотрят)
		int frames = 0;
		int sinceOpen = 0;                   // кадров с открытия кодера (первые могут идти дольше)
		double tConv = 0, tEnc = 0;
	};
	Capture::Grabber grab;
	std::unique_ptr<Lane> lanes[4];
	qint64 grabFails = 0;
	int skipped = 0, grabs = 0;
	static const bool profile = qEnvironmentVariableIsSet("CASPIAN_PROFILE"); // в журнал раз в 4 с: сколько мс на кадр тратит захват, пересчёт цвета и кодер
	double tGrab = 0, tLog = mono();
	const auto ms = [] { return double(qpcNow()) * 1000.0 / double(qpcFreq()); };
	bool dead = false;
	while (m_running && m_generation == gen && !dead)
	{
		bool used[4], ts[4];
		usedLevels(used, ts);
		const double now = mono();
		double due = 1e300;
		for (int level = 0; level < 4; ++level)
		{
			if (!used[level])
			{
				// зритель переподключается (сменил ступень, мигнула сеть) - кодер держим 5 с, открывать его заново дорого
				if (lanes[level] && lanes[level]->unused == 0)
					lanes[level]->unused = now;
				else if (lanes[level] && now - lanes[level]->unused > 5)
				{
					m_log(QStringLiteral("качество «%1» больше никто не смотрит, кодер закрыт").arg(LevelNames[level]));
					lanes[level].reset();
				}
				continue;
			}
			if (!lanes[level])
			{
				lanes[level] = std::make_unique<Lane>();
				lanes[level]->next = now;
			}
			lanes[level]->unused = 0;
			due = std::min(due, lanes[level]->next);
		}
		if (due > 1e299)
		{
			Sleep(20); // зрители ушли, конвейер вот-вот остановят
			continue;
		}
		if (due > now)
		{
			Sleep(DWORD(std::max(1.0, (due - now) * 1000)));
			continue;
		}
		const auto src = source();
		auto rect = Capture::sourceRect(src);
		const double a0 = ms();
		bool grabbed = false;
		if (src.mode == Capture::Source::WindowMode)
		{
			// одно окно, даже перекрытое; закрыто или свёрнуто - последний кадр, а не весь экран
			grabbed = grab.grabWindow(Capture::sourceWindow(src), src.cursor);
			rect.w = grab.width();
			rect.h = grab.height();
		}
		else
			grabbed = grab.grab(rect, src.cursor);
		tGrab += ms() - a0;
		++grabs;
		if (!grabbed && grabFails++ % 50 == 0)
			m_log(QStringLiteral("захват экрана не удался (%1×%2 в %3,%4), ошибка Windows %5").arg(rect.w).arg(rect.h).arg(rect.x).arg(rect.y).arg(GetLastError()));
		const bool changed = grabbed && grab.changed();
		for (int level = 0; level < 4 && !dead; ++level)
		{
			if (!lanes[level])
				continue;
			Lane& lane = *lanes[level];
			if (changed)
				lane.dirty = true;
			if (lane.next > now || lane.unused > 0)
				continue;
			const Level lv = Levels[level];
			lane.next += 1.0 / lv.fps;
			if (lane.next < mono() - 0.5)
				lane.next = mono(); // отстали больше чем на полсекунды: не догонять пачкой кадров
			if (!grabbed)
				continue;
			int dw = std::min(lv.width, rect.w) & ~1;
			int dh = int(qint64(rect.h) * dw / std::max(rect.w, 1)) & ~1;
			dw = std::max(dw, 64);
			dh = std::max(dh, 64);
			if (dw != lane.w || dh != lane.h)
			{
				QString err;
				const double o0 = ms();
				if (!lane.enc.open(dw, dh, lv.fps, lv.kbps, lv.fps, &err, !m_software))
				{
					m_log("кодер H.264 не запустился: " + err);
					if (++lane.fails > 3)
						dead = true;
					lane.next = mono() + 0.5;
					continue;
				}
				if (lane.reopenQuiet && ms() - o0 > 150)
					m_log(QStringLiteral("кодер открывался ради ключевого кадра %1 мс").arg(ms() - o0, 0, 'f', 0));
				if (!lane.reopenQuiet)
					m_log(QStringLiteral("кодер H.264: %1, %2×%3, качество «%4»").arg(lane.enc.hardware() ? QStringLiteral("видеокарты") : QStringLiteral("программный")).arg(dw).arg(dh).arg(LevelNames[level]));
				lane.reopenQuiet = false;
				lane.sinceKey = 0;
				lane.sinceOpen = 0;
				lane.w = dw;
				lane.h = dh;
				lane.nv12.assign(size_t(dw) * dh * 3 / 2, 0);
				m_needKey[level] = true;
			}
			// картинка и курсор не менялись (слайд, текст): пересчёт цвета и кодер не нужны. Раз в 0,4 с кадр всё же уходит (жизнь потока),
			// ключевой - не реже раза в 1,2 с (новому зрителю и после сброса очереди)
			const double tNow = mono();
			if (!lane.dirty && !m_needKey[level] && tNow - lane.lastEncode < 0.4 && tNow - lane.lastKey < 1.2)
			{
				++skipped;
				continue;
			}
			lane.dirty = false;
			lane.lastEncode = tNow;
			const double c0 = ms();
			Capture::toNv12(grab.bgra(), grab.width(), grab.height(), lane.w, lane.h, lane.nv12.data());
			lane.tConv += ms() - c0;
			const qint64 pts100 = (qpcNow() - m_t0) * 10'000'000 / qpcFreq();
			const bool key = m_needKey[level].exchange(false) || tNow - lane.lastKey >= 1.2;
			if (key && lane.keyAsked == 0)
				lane.keyAsked = tNow;
			const auto ready = [this, &lane, level](const QByteArray& f, bool k, qint64 t) {
				if (k)
				{
					lane.keyAsked = 0;
					lane.sinceKey = 0;
					lane.lastKey = mono();
				}
				bool u[4], hasTs[4];
				usedLevels(u, hasTs);
				if (hasTs[level])
					feed(level, m_mux[level].video(f, t * 9 / 1000, k));
				feedRaw(level, 1, k, t, f);
			};
			const double e0 = ms();
			if (!lane.enc.encode(lane.nv12.data(), pts100, key, ready) && lane.encFails++ % 50 == 0)
				m_log("кодер H.264 отказал на кадре");
			lane.tEnc += ms() - e0;
			++lane.frames;
			// кодер видеокарты задумался больше чем на секунду: картинка встала бы у всех - дальше программный
			if (lane.enc.hardware() && ++lane.sinceOpen > 5 && ms() - e0 > 1000)
			{
				m_log(QStringLiteral("кодер видеокарты отвечал %1 мс, перехожу на программный").arg(ms() - e0, 0, 'f', 0));
				m_software = true;
				m_hardwareFailed = true;
				HwProbe::markFailed(m_dir, QStringLiteral("во время трансляции отвечал дольше секунды"));
				for (auto& other : lanes)
					if (other)
						other->w = 0;
				continue;
			}
			// программный кодер Windows просьбу о ключевом кадре не слушает, а период ключевых считает в кадрах:
			// на неподвижном экране (кадр раз в 0,4 с) ключевой выходил раз в ~10 с, и доска после потери кадра
			// столько ждала картинку. Тогда кодер открывается заново: первый кадр нового - ключевой (выходит не сразу,
			// поэтому не чаще раза в 1,5 с)
			if (lane.keyAsked > 0 && !lane.enc.hardware() && tNow - lane.keyAsked > 0.5 && tNow - lane.reopenAt > 1.5)
			{
				lane.w = 0;
				lane.reopenQuiet = true;
				lane.reopenAt = tNow;
			}
			// кодер видеокарты бывает открывается и молчит; без ключевых кадров доска не получает вообще ничего
			if (++lane.sinceKey == lv.fps * 2) // два периода ключевых кадров
			{
				if (lane.enc.hardware())
				{
					m_log("кодер видеокарты не отдаёт кадры, перехожу на программный");
					m_software = true;
					m_hardwareFailed = true;
					HwProbe::markFailed(m_dir, QStringLiteral("во время трансляции не отдавал кадры"));
					for (auto& other : lanes)
						if (other)
							other->w = 0; // открыть заново
				}
				else
					m_log("кодер H.264 не отдаёт кадры");
			}
		}
		if (profile && mono() - tLog >= 4 && grabs > 0)
		{
			QString parts;
			for (int level = 0; level < 4; ++level)
				if (lanes[level])
				{
					Lane& lane = *lanes[level];
					parts += QStringLiteral("; «%1»: кадров %2, цвет %3, кодер %4").arg(LevelNames[level]).arg(lane.frames).arg(lane.tConv / std::max(lane.frames, 1), 0, 'f', 1).arg(lane.tEnc / std::max(lane.frames, 1), 0, 'f', 1);
					lane.frames = 0;
					lane.tConv = lane.tEnc = 0;
				}
			m_log(QStringLiteral("[профиль] захват %1, %2 раз за %3 с, на захват %4 мс (пропущено без изменений %5)%6").arg(grab.usesDxgi() ? QStringLiteral("DXGI") : QStringLiteral("GDI")).arg(grabs).arg(mono() - tLog, 0, 'f', 1).arg(tGrab / grabs, 0, 'f', 1).arg(skipped).arg(parts));
			tGrab = 0;
			grabs = skipped = 0;
			tLog = mono();
		}
	}
	if (m_generation == gen)
	{
		// кодер умер сам: зрители переподключатся
		QMutexLocker l(&m_lock);
		if (m_generation == gen)
		{
			m_running = false;
			for (auto& v : m_viewers)
				push(*v, nullptr);
		}
	}
}

void Stream::audioLoop(int gen)
{
	Audio::Loopback loop;
	Mf::AacEncoder aac;
	QString err;
	bool haveAudio = false, complained = false, muting = false;
	float gain = 1.0f;
	double nextGain = 0;
	const QString muteFlag = m_dir + "/muted.flag";
	int rate = 48000;
	double nextCheck = 0;
	qint64 produced = 0; // отсчётов (на канал), поданных кодеру
	const qint64 t0 = m_t0;
	while (m_running && m_generation == gen)
	{
		// раз в секунду: Windows могла переключить вывод на другое устройство — берём звук с того, что играет сейчас
		if (mono() >= nextCheck)
		{
			nextCheck = mono() + 1.0;
			if (!haveAudio || loop.stale())
			{
				haveAudio = loop.open(&err) && aac.open(loop.rate(), 2, 128, &err);
				if (haveAudio)
				{
					m_log(QStringLiteral("звук берётся с устройства «%1»").arg(loop.name()));
					produced = produced * loop.rate() / rate;
					rate = loop.rate();
					complained = false;
				}
				else
				{
					if (!complained)
						m_log("звук не транслируется: " + err);
					complained = true;
					loop.close();
				}
			}
		}
		// колонки ПК молчат, пока звук идёт на доску (файл keep_pc_sound отключает); запасной захват от этого оглох бы
		const bool mute = haveAudio && loop.appsOnly() && m_sound && !QFile::exists(m_dir + "/keep_pc_sound");
		if (mute != muting)
		{
			muting = mute;
			mute ? Audio::mutePc(muteFlag) : Audio::unmutePc(muteFlag);
			nextGain = 0;
		}
		if (haveAudio && mono() >= nextGain)
		{
			nextGain = mono() + 0.1;
			if (muting)
				Audio::keepPcMuted(muteFlag);
			gain = Audio::pcGain(muting); // ползунок громкости ПК управляет громкостью на доске
		}
		if (!haveAudio)
		{
			Sleep(200); // без звука видео всё равно идёт
			continue;
		}
		QByteArray pcm = m_sound ? loop.drain() : QByteArray();
		if (gain < 0.999f)
		{
			auto* v = reinterpret_cast<qint16*>(pcm.data());
			for (int i = 0; i < pcm.size() / 2; ++i)
				v[i] = qint16(v[i] * gain);
		}
		const qint64 elapsed = (qpcNow() - t0) * rate / qpcFreq(); // сколько отсчётов должно быть по часам
		if (elapsed - produced > rate)
			produced = elapsed - rate / 25; // долгий перерыв не досылаем тишиной: пачка забила бы очередь доски
		if (!pcm.isEmpty())
			produced += pcm.size() / 4;
		else if (elapsed - produced > rate / 25) // ничего не играет: 40 мс отставания закрываем тишиной
		{
			const qint64 gap = elapsed - produced;
			pcm = QByteArray(int(gap * 4), 0);
			produced += gap;
		}
		if (!pcm.isEmpty())
		{
			const qint64 pts100 = (produced - pcm.size() / 4) * 10'000'000 / rate;
			aac.encode(pcm, pts100, [this](const QByteArray& f, qint64 t) {
				if (!m_paused)
				{
					bool used[4], ts[4];
					usedLevels(used, ts);
					for (int level = 0; level < 4; ++level)
						if (ts[level])
							feed(level, m_mux[level].audio(f, t * 9 / 1000));
					feedRaw(-1, 2, false, t, f, Audience::Boards);
				}
			});
			// ученическим ПК - без сжатия, 24 кГц стерео (~0,8 Мбит/с на ПК): декодер AAC Windows в одном процессе с
			// декодером H.264 останавливал картинку. Кадр 3: частота u32, каналы u8, 0, затем PCM s16le
			if (!m_paused)
			{
				const int half = rate >= 32000 ? 2 : 1;
				const int frames = int(pcm.size() / 4) / half;
				QByteArray out(6 + frames * 4, '\0');
				const quint32 outRate = quint32(rate / half);
				for (int i = 0; i < 4; ++i)
					out[i] = char((outRate >> (8 * i)) & 0xFF);
				out[4] = 2;
				const auto* in = reinterpret_cast<const qint16*>(pcm.constData());
				auto* dst = reinterpret_cast<qint16*>(out.data() + 6);
				for (int i = 0; i < frames; ++i)
				{
					int l = 0, r = 0;
					for (int k = 0; k < half; ++k)
					{
						l += in[(i * half + k) * 2];
						r += in[(i * half + k) * 2 + 1];
					}
					dst[i * 2] = qint16(l / half);
					dst[i * 2 + 1] = qint16(r / half);
				}
				feedRaw(-1, 3, false, (produced - pcm.size() / 4) * 10'000'000 / rate, out, Audience::Pcs);
			}
		}
		Sleep(10);
	}
	if (muting)
		Audio::unmutePc(muteFlag);
}

// ---- подстройка качества: у каждого устройства своя (правила как adapt() в pc/server.py) ----

int Stream::level() const
{
	QMutexLocker l(&m_lock);
	if (m_fixed >= 0)
		return std::clamp(m_fixed.load(), 0, 3);
	int best = -1;
	for (const auto& v : m_viewers)
		if (best < 0 || v->level < best)
			best = v->level;
	return std::max(best, 0);
}

int Stream::levelOf(const QString& dev) const
{
	QMutexLocker l(&m_lock);
	if (m_fixed >= 0)
		return std::clamp(m_fixed.load(), 0, 3);
	const auto it = m_devs.find(dev);
	return it == m_devs.end() ? 0 : it->second.level;
}

void Stream::setFixedLevel(int level)
{
	if (m_fixed.exchange(level) == level)
		return;
	closeLevelChanged();
}

// зрители переподключатся и получат поток своей новой ступени; остальные не замечают ничего
void Stream::closeLevelChanged()
{
	std::vector<std::shared_ptr<Viewer>> hit;
	{
		QMutexLocker l(&m_lock);
		for (auto& v : m_viewers)
		{
			const int want = m_fixed >= 0 ? std::clamp(m_fixed.load(), 0, 3) : m_devs[v->dev].level;
			if (v->level != want)
				hit.push_back(v);
		}
	}
	for (auto& v : hit)
		push(*v, nullptr);
}

void Stream::tick()
{
	const double now = mono();
	bool changed = false;
	{
		QMutexLocker l(&m_lock);
		// сбросы очередей зрителей - в историю их устройства
		for (auto& v : m_viewers)
		{
			QMutexLocker vl(&v->m);
			auto& d = m_devs[v->dev].drops;
			d.insert(d.end(), v->drops.begin(), v->drops.end());
			v->drops.clear();
		}
		if (!m_running || m_viewers.empty() || m_fixed >= 0)
		{
			for (auto& [dev, st] : m_devs)
				st.drops.clear();
			return;
		}
		for (auto& [dev, st] : m_devs)
		{
			bool watching = false;
			for (const auto& v : m_viewers)
				if (v->dev == dev)
					watching = true;
			std::vector<double> recent;
			for (double t : st.drops)
				if (now - t < 20)
					recent.push_back(t);
			st.drops = recent;
			if (!watching)
				continue;
			if (st.changed == 0)
				st.changed = now;
			int next = -1;
			if (recent.size() >= 3 && st.level < 3)
			{
				next = st.level + 1;
				if (now - st.lastUp < 60)
					st.upAfter = std::min(st.upAfter * 2, 600.0);
			}
			else if (st.level > 0 && now - std::max(st.changed, recent.empty() ? 0.0 : recent.back()) > st.upAfter)
			{
				next = st.level - 1;
				st.lastUp = now;
				if (next == 0)
					st.upAfter = 60;
			}
			if (next >= 0)
			{
				m_log(QStringLiteral("качество для %1: %2 -> %3").arg(dev, LevelNames[st.level], LevelNames[next]));
				st.level = next;
				st.changed = now;
				st.drops.clear();
				changed = true;
			}
		}
	}
	if (changed)
		closeLevelChanged();
}
