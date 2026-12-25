#include "Stream.h"

#include "AudioCapture.h"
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

QString Stream::sourceText() const
{
	const auto s = Capture::loadSource(m_dir + "/source.json");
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
		data = m_psi + data.mid(i);
		v.skip = false;
	}
	const qint64 limit = qint64(Levels[m_level].kbps) * 1000 / 8 * 3 / 2; // около полутора секунд потока
	if (v.size + data.size() > limit)
	{
		v.q.clear();
		v.size = 0;
		v.skip = true;
		m_drops.push_back(mono());
		logDrop();
		return;
	}
	v.size += data.size();
	v.q.push_back(std::move(data));
	v.cv.wakeOne();
}

void Stream::feed(const QByteArray& ts)
{
	for (int i = 0; i + Ts::Packet <= ts.size(); i += Ts::Packet)
	{
		const int pid = Ts::pidOf(ts.constData() + i);
		if (pid == 0 || pid == Ts::PidPmt)
		{
			// последние PAT и PMT: без них декодер не поймёт поток, начатый с середины
			QMutexLocker l(&m_lock);
			if (pid == 0)
				m_psi = QByteArray(ts.constData() + i, Ts::Packet) + (m_psi.size() > Ts::Packet ? m_psi.mid(Ts::Packet) : QByteArray());
			else
				m_psi = m_psi.left(Ts::Packet) + QByteArray(ts.constData() + i, Ts::Packet);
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
		if (!v->raw)
			push(*v, &ts);
}

// Кадр /stream2: 14 байт заголовка (type u8, flags u8 [бит 0 - ключевой], длина u32, время мкс u64, всё little-endian) и данные.
void Stream::feedRaw(int type, bool key, qint64 pts100, const QByteArray& payload)
{
	if (m_paused)
		return;
	std::vector<std::shared_ptr<Viewer>> list;
	{
		QMutexLocker l(&m_lock);
		for (auto& v : m_viewers)
			if (v->raw)
				list.push_back(v);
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
		m_needKey = true; // следующий ключевой кадр сразу, не через секунду
		m_drops.push_back(mono());
		logDrop();
		return;
	}
	v.size += frame.size();
	v.q.push_back(frame);
	v.qt.push_back(t);
	v.cv.wakeOne();
}

// одинаковые строки о сбросе - не чаще раза в 5 с, со счётом пропущенных
void Stream::logDrop()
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
	m_log(QStringLiteral("зритель не успевает принимать (сеть/Wi-Fi), сброс до ключевого кадра") + (n ? QStringLiteral(" (ещё %1 раз за 5 с)").arg(n) : QString()));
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
	m_viewers.push_back(v);
	m_needKey = true; // новому зрителю не ждать до секунды: кодер выдаст ключевой кадр сразу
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
	m_log(QStringLiteral("трансляция началась, качество %1").arg(LevelNames[m_level]));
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

void Stream::videoLoop(int gen)
{
	Capture::Grabber grab;
	Mf::H264Encoder enc;
	const Level lv = Levels[m_level];
	std::vector<uchar> nv12;
	int encW = 0, encH = 0, fails = 0;
	const double period = 1.0 / lv.fps;
	double next = mono();
	qint64 frameNo = 0, grabFails = 0, encFails = 0;
	int sinceKey = 0; // кадров подано кодеру после последнего ключевого на выходе
	double lastEncode = 0, lastKey = 0;
	bool reopenQuiet = false; // кодер открывается заново ради ключевого кадра: в журнал не писать
	double keyAsked = 0, reopenAt = 0; // когда попросили ключевой кадр (0 - он уже пришёл) и когда последний раз открывали кодер ради него
	int skipped = 0;
	static const bool wantHardware = qEnvironmentVariableIsSet("CASPIAN_HARDWARE_H264");
	static const bool profile = qEnvironmentVariableIsSet("CASPIAN_PROFILE"); // в журнал раз в 4 с: сколько мс на кадр тратит захват, пересчёт цвета и кодер
	double tGrab = 0, tConv = 0, tEnc = 0, tLog = mono();
	int nFrames = 0;
	const auto ms = [] { return double(qpcNow()) * 1000.0 / double(qpcFreq()); };
	if (wantHardware && !m_hardwareFailed)
		m_software = false;
	while (m_running && m_generation == gen)
	{
		const auto src = Capture::loadSource(m_dir + "/source.json");
		const auto rect = Capture::sourceRect(src);
		const double a0 = ms();
		const bool grabbed = grab.grab(rect, src.cursor);
		tGrab += ms() - a0;
		if (!grabbed && grabFails++ % 50 == 0)
			m_log(QStringLiteral("захват экрана не удался (%1×%2 в %3,%4), ошибка Windows %5").arg(rect.w).arg(rect.h).arg(rect.x).arg(rect.y).arg(GetLastError()));
		if (grabbed)
		{
			int dw = std::min(lv.width, rect.w) & ~1;
			int dh = int(qint64(rect.h) * dw / std::max(rect.w, 1)) & ~1;
			dw = std::max(dw, 64);
			dh = std::max(dh, 64);
			if (dw != encW || dh != encH)
			{
				QString err;
				const double o0 = ms();
				if (!enc.open(dw, dh, lv.fps, lv.kbps, lv.fps, &err, !m_software))
				{
					m_log("кодер H.264 не запустился: " + err);
					if (++fails > 3)
						break;
					Sleep(500);
					continue;
				}
				if (reopenQuiet && ms() - o0 > 150)
					m_log(QStringLiteral("кодер открывался ради ключевого кадра %1 мс").arg(ms() - o0, 0, 'f', 0));
				if (!reopenQuiet)
					m_log(QStringLiteral("кодер H.264: %1, %2×%3").arg(enc.hardware() ? QStringLiteral("видеокарты") : QStringLiteral("программный")).arg(dw).arg(dh));
				reopenQuiet = false;
				sinceKey = 0;
				encW = dw;
				encH = dh;
				nv12.assign(size_t(dw) * dh * 3 / 2, 0);
				m_needKey = true;
			}
			const double c0 = ms();
			// картинка и курсор не менялись (слайд, текст): пересчёт цвета и кодер не нужны. Раз в 0,4 с кадр всё же уходит (жизнь потока),
			// ключевой - не реже раза в 1,2 с (новому зрителю и после сброса очереди)
			const double tNow = mono();
			if (!grab.changed() && encW == dw && encH == dh && !m_needKey && tNow - lastEncode < 0.4 && tNow - lastKey < 1.2)
				++skipped;
			else
			{
				lastEncode = tNow;
				Capture::toNv12(grab.bgra(), grab.width(), grab.height(), encW, encH, nv12.data());
				tConv += ms() - c0;
				const qint64 pts100 = (qpcNow() - m_t0) * 10'000'000 / qpcFreq();
				const bool key = m_needKey.exchange(false) || tNow - lastKey >= 1.2;
				if (key && keyAsked == 0)
					keyAsked = tNow;
				const auto ready = [this, &sinceKey, &lastKey, &keyAsked](const QByteArray& f, bool k, qint64 t) {
					if (k)
					{
						keyAsked = 0;
						sinceKey = 0;
						lastKey = mono();
					}
					feed(m_mux.video(f, t * 9 / 1000, k));
				feedRaw(1, k, t, f);
				};
				const double e0 = ms();
				if (!enc.encode(nv12.data(), pts100, key, ready) && encFails++ % 50 == 0)
					m_log("кодер H.264 отказал на кадре");
				tEnc += ms() - e0;
				++nFrames;
				// программный кодер Windows просьбу о ключевом кадре не слушает, а период ключевых считает в кадрах:
				// на неподвижном экране (кадр раз в 0,4 с) ключевой выходил раз в ~10 с, и доска после потери кадра
				// столько ждала картинку. Тогда кодер открывается заново: первый кадр нового - ключевой (выходит не сразу,
				// поэтому не чаще раза в 1,5 с)
				if (keyAsked > 0 && !enc.hardware() && tNow - keyAsked > 0.5 && tNow - reopenAt > 1.5)
				{
					encW = 0;
					reopenQuiet = true;
					reopenAt = tNow;
				}
				// кодер видеокарты бывает открывается и молчит; без ключевых кадров доска не получает вообще ничего
				if (++sinceKey == lv.fps * 2) // два периода ключевых кадров
				{
					if (enc.hardware())
					{
						m_log("кодер видеокарты не отдаёт кадры, перехожу на программный");
						m_software = true;
						m_hardwareFailed = true;
						encW = 0; // открыть заново
					}
					else
						m_log("кодер H.264 не отдаёт кадры");
				}
			}
			++frameNo;
		}
		if (profile && mono() - tLog >= 4 && nFrames + skipped > 0)
		{
			m_log(QStringLiteral("[профиль] захват %6; кодировано кадров %1 (пропущено без изменений %7) за %2 с; на кадр, мс: захват %3, цвет %4, кодер %5").arg(nFrames).arg(mono() - tLog, 0, 'f', 1).arg(tGrab / (nFrames + skipped), 0, 'f', 1).arg(tConv / std::max(nFrames, 1), 0, 'f', 1).arg(tEnc / std::max(nFrames, 1), 0, 'f', 1).arg(grab.usesDxgi() ? QStringLiteral("DXGI") : QStringLiteral("GDI")).arg(skipped));
			tGrab = tConv = tEnc = 0;
			nFrames = skipped = 0;
			tLog = mono();
		}
		next += period;
		const double wait = next - mono();
		if (wait > 0)
			Sleep(DWORD(wait * 1000));
		else if (wait < -0.5)
			next = mono(); // отстали больше чем на полсекунды: не догонять пачкой кадров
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
					feed(m_mux.audio(f, t * 9 / 1000));
					feedRaw(2, false, t, f);
				}
			});
		}
		Sleep(10);
	}
	if (muting)
		Audio::unmutePc(muteFlag);
}

// ---- подстройка качества (как adapt() в pc/server.py) ----

void Stream::restartLevel(int level)
{
	std::thread vt, at;
	{
		QMutexLocker l(&m_lock);
		m_log(QStringLiteral("качество: %1 -> %2").arg(LevelNames[m_level.load()], LevelNames[level]));
		m_level = level;
		m_changed = mono();
		m_drops.clear();
		stop();
		vt = std::move(m_video);
		at = std::move(m_audio);
		for (auto& v : m_viewers)
			push(*v, nullptr); // зрители переподключатся и получат поток с новыми настройками
	}
	if (vt.joinable())
		vt.join();
	if (at.joinable())
		at.join();
}

void Stream::tick()
{
	const double now = mono();
	int next = -1;
	{
		QMutexLocker l(&m_lock);
		if (!m_running || m_viewers.empty() || m_fixed >= 0)
		{
			m_drops.clear();
			return;
		}
		std::vector<double> recent;
		for (double t : m_drops)
			if (now - t < 20)
				recent.push_back(t);
		m_drops = recent;
		const int level = m_level;
		if (m_changed == 0)
			m_changed = now;
		if (recent.size() >= 3 && level < 3)
		{
			next = level + 1;
			if (now - m_lastUp < 60)
				m_upAfter = std::min(m_upAfter * 2, 600.0);
		}
		else if (level > 0 && now - std::max(m_changed, recent.empty() ? 0.0 : recent.back()) > m_upAfter)
		{
			next = level - 1;
			m_lastUp = now;
			if (next == 0)
				m_upAfter = 60;
		}
	}
	if (next >= 0)
		restartLevel(next);
}
