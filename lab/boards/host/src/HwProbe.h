// Кодер H.264 видеокарты: включается сам, если отдельный процесс проверки (caspian-host --probe-hw) успел
// закодировать 3 с видео 1080p. Зависший драйвер (на ПК 604 кодер видеокарты молчал минуту и дольше) убивается
// вместе с процессом проверки и трансляцию не трогает. Итог хранится в hw.json и проверяется заново,
// когда сменился caspian-host.exe или прошло 30 дней; кодер, отказавший во время трансляции, отключается
// до следующей смены программы. CASPIAN_SOFTWARE_H264 - всегда программный, CASPIAN_HARDWARE_H264 - всегда видеокарта.
#pragma once

#include "MfEncoders.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTimer>

#include <cstdio>
#include <functional>
#include <vector>

#include <windows.h>
#include <mfapi.h>

namespace HwProbe
{

// режим --probe-hw: 0 - кодер видеокарты работает, 1 - отказал, 2 - кодера видеокарты нет
inline int run()
{
	CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	MFStartup(MF_VERSION, MFSTARTUP_LITE);
	const int w = 1920, h = 1080, fps = 25;
	Mf::H264Encoder enc;
	QString err;
	if (!enc.open(w, h, fps, 6000, fps, &err, true) || !enc.hardware())
	{
		std::printf("no hardware encoder: %s\n", qPrintable(err));
		return 2;
	}
	std::vector<uchar> nv12(size_t(w) * h * 3 / 2, 128);
	int out = 0, keys = 0;
	QElapsedTimer t;
	t.start();
	for (int i = 0; i < fps * 3; ++i)
	{
		// меняющаяся картинка: полоса едет по экрану
		for (int y = 0; y < h; ++y)
			std::fill_n(nv12.data() + size_t(y) * w, w, uchar(((y + i * 8) / 64) % 2 ? 200 : 40));
		enc.encode(nv12.data(), qint64(i) * 10'000'000 / fps, i == 0, [&](const QByteArray&, bool key, qint64) {
			++out;
			if (key)
				++keys;
		});
		Sleep(1000 / fps / 2);
	}
	std::printf("hardware encoder: %d frames out (%d key) in %lld ms\n", out, keys, t.elapsed());
	return out >= fps * 2 && keys > 0 && t.elapsed() < 8000 ? 0 : 1;
}

inline QString exeStamp()
{
	const QFileInfo exe(QCoreApplication::applicationFilePath());
	return QString::number(exe.size()) + "-" + QString::number(exe.lastModified().toSecsSinceEpoch());
}

// решение на этом ПК: allowed - пускать кодер видеокарты; done(allowed) вызывается в потоке Qt (сразу, если итог уже известен)
inline void decide(const QString& dir, const std::function<void(const QString&)>& log, const std::function<void(bool)>& done)
{
	if (qEnvironmentVariableIsSet("CASPIAN_SOFTWARE_H264"))
		return done(false);
	if (qEnvironmentVariableIsSet("CASPIAN_HARDWARE_H264"))
		return done(true);
	const QString path = dir + "/hw.json";
	QFile f(path);
	if (f.open(QIODevice::ReadOnly))
	{
		const auto o = QJsonDocument::fromJson(f.readAll()).object();
		const bool fresh = o.value("exe").toString() == exeStamp() && QDateTime::currentSecsSinceEpoch() - o.value("time").toInteger() < 30 * 86400;
		if (fresh)
			return done(o.value("ok").toBool());
	}
	auto* p = new QProcess;
	p->setProgram(QCoreApplication::applicationFilePath());
	p->setArguments({"--probe-hw"});
	p->setProcessChannelMode(QProcess::MergedChannels);
	auto finish = [p, path, log, done](bool ok, const QString& why) {
		QFile out(path);
		if (out.open(QIODevice::WriteOnly | QIODevice::Truncate))
			out.write(QJsonDocument(QJsonObject{{"ok", ok}, {"exe", exeStamp()}, {"time", QDateTime::currentSecsSinceEpoch()}, {"why", why}}).toJson());
		log(ok ? QStringLiteral("кодер видеокарты проверен и включён: ") + why : QStringLiteral("кодер видеокарты не используется: ") + why);
		p->deleteLater();
		done(ok);
	};
	auto* timer = new QTimer(p);
	timer->setSingleShot(true);
	QObject::connect(timer, &QTimer::timeout, p, [p, finish] {
		QObject::disconnect(p, nullptr, nullptr, nullptr);
		p->kill();
		finish(false, QStringLiteral("проверка зависла (драйвер видеокарты не отвечает 20 с)"));
	});
	QObject::connect(p, &QProcess::finished, p, [p, finish, timer](int code, QProcess::ExitStatus st) {
		timer->stop();
		const QString text = QString::fromLocal8Bit(p->readAll()).trimmed();
		finish(st == QProcess::NormalExit && code == 0, text.isEmpty() ? QStringLiteral("код %1").arg(code) : text);
	});
	QObject::connect(p, &QProcess::errorOccurred, p, [p, finish, timer](QProcess::ProcessError e) {
		if (e != QProcess::FailedToStart)
			return;
		timer->stop();
		finish(false, QStringLiteral("проверка не запустилась"));
	});
	timer->start(20000);
	p->start();
}

// кодер видеокарты отказал во время трансляции: больше не пробовать до смены программы
inline void markFailed(const QString& dir, const QString& why)
{
	QFile out(dir + "/hw.json");
	if (out.open(QIODevice::WriteOnly | QIODevice::Truncate))
		out.write(QJsonDocument(QJsonObject{{"ok", false}, {"exe", exeStamp()}, {"time", QDateTime::currentSecsSinceEpoch()}, {"why", why}}).toJson());
}

}
