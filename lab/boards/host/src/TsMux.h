// Сборка MPEG-TS из H.264 (Annex B) и AAC (ADTS) для /stream. Раскладка та же, что у ffmpeg в pc/server.py:
// PAT (pid 0), PMT (pid 0x1000), видео 0x100 (PCR там же), звук 0x101. Ключевой кадр начинается TS-пакетом
// с признаками random access + PCR: по ним зритель, пришедший с середины, находит точку входа.
#pragma once

#include <QByteArray>

namespace Ts
{

constexpr int PidPmt = 0x1000, PidVideo = 0x100, PidAudio = 0x101;
constexpr int Packet = 188;

class Mux
{
public:
	// pts90 — время в тиках 90 кГц от начала трансляции
	QByteArray video(const QByteArray& annexB, qint64 pts90, bool key);
	QByteArray audio(const QByteArray& adts, qint64 pts90);
	// таблицы PAT+PMT (2 пакета): кладутся перед ключевым кадром и новому зрителю
	QByteArray tables();

private:
	QByteArray pes(int pid, int streamId, const QByteArray& payload, qint64 pts90, bool key, bool withPcr, quint8& cc, qint64 pcr90);
	quint8 m_ccPat = 0, m_ccPmt = 0, m_ccV = 0, m_ccA = 0;
};

// pid TS-пакета
inline int pidOf(const char* p) { return ((quint8(p[1]) & 0x1F) << 8) | quint8(p[2]); }
// смещение первого пакета с ключевым кадром (random access + PCR в adaptation field), иначе -1
int keyAt(const QByteArray& data);
// пакеты звука убрать (у доски нет права audio)
QByteArray stripAudio(const QByteArray& data);

}
