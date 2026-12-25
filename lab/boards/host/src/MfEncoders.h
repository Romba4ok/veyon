// Кодеры Media Foundation: H.264 (кадры NV12) и AAC (звук PCM16). Программные MFT Windows: есть на любом ПК,
// без ffmpeg. Все вызовы — из одного потока на объект.
#pragma once

#include <QByteArray>
#include <functional>
#include <memory>

namespace Mf
{

bool startup(); // CoInitializeEx + MFStartup, один раз на процесс

class H264Encoder
{
public:
	H264Encoder();
	~H264Encoder();
	// width/height чётные; kbps — целевой поток; gop — кадров между ключевыми
	// hardware: сначала кодер видеокарты (почти без нагрузки на процессор), не вышло — программный
	bool open(int width, int height, int fps, int kbps, int gop, QString* error = nullptr, bool hardware = true);
	bool hardware() const { return m_hw; }
	// NV12: width*height*3/2 байт. out вызывается на каждый готовый кадр (Annex B, с SPS/PPS на ключевых).
	using Out = std::function<void(const QByteArray& annexB, bool key, qint64 pts100ns)>;
	bool encode(const uchar* nv12, qint64 pts100ns, bool forceKey, const Out& out);
	void close();

private:
	struct Impl;
	bool openImpl(bool hw, int width, int height, int fps, int kbps, int gop, QString* error);
	bool encodeAsync(const uchar* nv12, qint64 pts100ns, bool forceKey, const Out& out);
	std::unique_ptr<Impl> d;
	int m_w = 0, m_h = 0, m_fps = 25;
	bool m_hw = false;
};

class AacEncoder
{
public:
	AacEncoder();
	~AacEncoder();
	// PCM 16 бит, rate 44100/48000, 2 канала
	bool open(int rate, int channels, int kbps, QString* error = nullptr);
	// pcm — произвольной длины; готовые ADTS-кадры отдаёт через out (время — по числу поданных отсчётов)
	using Out = std::function<void(const QByteArray& adts, qint64 pts100ns)>;
	bool encode(const QByteArray& pcm, qint64 pts100ns, const Out& out);
	void close();

private:
	struct Impl;
	std::unique_ptr<Impl> d;
};

}
