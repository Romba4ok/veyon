// Кодер H.264 + AAC + сборка TS: пишет 3 секунды тестового потока в файл; ffmpeg проверяет, что он декодируется.
#include "MfEncoders.h"
#include "TsMux.h"

#include <QCoreApplication>
#include <QFile>
#include <QTextStream>
#include <cmath>

int main(int argc, char** argv)
{
	QCoreApplication app(argc, argv);
	QTextStream out(stdout);
	const QString path = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QStringLiteral("mux_test.ts");
	const int w = 640, h = 360, fps = 25;
	Mf::H264Encoder v;
	QString err;
	if (!v.open(w, h, fps, 1500, fps, &err))
	{
		out << "FAIL video open: " << err << "\n";
		return 1;
	}
	out << "кодер: " << (v.hardware() ? "аппаратный" : "программный") << " " << err << "\n";
	Mf::AacEncoder a;
	if (!a.open(48000, 2, 128, &err))
	{
		out << "FAIL audio open: " << err << "\n";
		return 1;
	}
	Ts::Mux mux;
	QByteArray ts;
	int frames = 0, keys = 0, aframes = 0;
	QByteArray nv12(w * h * 3 / 2, 0);
	for (int i = 0; i < 75; ++i)
	{
		for (int y = 0; y < h; ++y)
			for (int x = 0; x < w; ++x)
				nv12[y * w + x] = char((x + i * 4) & 0xFF ^ (y / 8 * 5));
		memset(nv12.data() + w * h, 128, w * h / 2);
		const qint64 pts = qint64(i) * 10'000'000 / fps;
		v.encode(reinterpret_cast<const uchar*>(nv12.constData()), pts, i == 0, [&](const QByteArray& f, bool key, qint64 t) {
			ts += mux.video(f, t * 9 / 1000, key);
			if (frames == 0)
				out << "первый кадр вышел после подачи кадра №" << i << "\n";
			++frames;
			keys += key;
		});
		// звук: синус 440 Гц, по 1920 отсчётов на кадр (48000/25)
		QByteArray pcm(1920 * 4, 0);
		for (int s = 0; s < 1920; ++s)
		{
			const qint16 v16 = qint16(8000 * std::sin(2 * M_PI * 440 * (i * 1920 + s) / 48000.0));
			reinterpret_cast<qint16*>(pcm.data())[s * 2] = v16;
			reinterpret_cast<qint16*>(pcm.data())[s * 2 + 1] = v16;
		}
		a.encode(pcm, qint64(i) * 10'000'000 / fps, [&](const QByteArray& f, qint64 t) {
			ts += mux.audio(f, t * 9 / 1000);
			++aframes;
		});
	}
	QFile f(path);
	f.open(QIODevice::WriteOnly);
	f.write(ts);
	f.close();
	out << "видео кадров " << frames << ", ключевых " << keys << ", звуковых кадров " << aframes << ", байт " << ts.size()
		<< ", пакетов кратно 188: " << (ts.size() % 188 == 0) << ", ключ найден на " << Ts::keyAt(ts) << "\n";
	return frames > 0 && aframes > 0 ? 0 : 1;
}
