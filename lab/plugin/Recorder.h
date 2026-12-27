// SPDX-License-Identifier: GPL-2.0-or-later
// Пишет экраны в mp4: по одному процессу ffmpeg на компьютер, настоящее видео (5-15 кадров в секунду по выбранному качеству).
// Кадр сжимается в JPEG в фоновых потоках и только когда картинка (или секунда в подписи) поменялась;
// в остальные моменты ffmpeg получает тот же кадр ещё раз, так длина видео совпадает с реальным временем.
#pragma once

#include <QBuffer>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QImage>
#include <QPainter>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QThread>
#include <QThreadPool>
#include <QTimer>

#include <functional>
#include <memory>
#include <vector>

class Recorder : public QObject
{
public:
	using Source = std::function<QImage()>;

	// качество записи; mbPerHour - примерный объём часа видео одного ПК (экран урока: текст, окна, иногда видео)
	struct Quality
	{
		const char* key;
		const char* title;
		int fps, width, height, crf, mbPerHour;
	};
	static constexpr Quality Qualities[3] = {
		{"economy", "Экономно: 5 кадров/с, 960×540", 5, 960, 540, 30, 60},
		{"normal", "Обычно: 10 кадров/с, 1280×720", 10, 1280, 720, 28, 150},
		{"sharp", "Чётко: 15 кадров/с, 1920×1080", 15, 1920, 1080, 26, 400},
	};
	static const Quality& quality(const QString& key)
	{
		for (const auto& q : Qualities)
		{
			if (key == QLatin1String(q.key))
			{
				return q;
			}
		}
		return Qualities[1];
	}

	Recorder(const QString& ffmpeg, const QString& folder, QObject* parent = nullptr, const Quality& quality = Qualities[1]) :
		QObject(parent),
		m_ffmpeg(ffmpeg),
		m_folder(folder),
		m_quality(quality),
		m_interval(1000 / quality.fps)
	{
		m_pool.setMaxThreadCount(std::max(1, QThread::idealThreadCount() - 1)); // одно ядро остаётся окну Master
		connect(&m_timer, &QTimer::timeout, this, [this]() { tick(); });
	}

	~Recorder() override
	{
		stop();
	}

	const QString& folder() const
	{
		return m_folder;
	}

	int count() const
	{
		return int(m_channels.size());
	}

	bool add(const QString& name, const Source& source)
	{
		auto fileName = name;
		fileName.replace(QRegularExpression(QStringLiteral("[<>:\"/\\\\|?*\\x00-\\x1f]")), QStringLiteral("_"));
		// номер не даёт двум компьютерам с одним именем писать в один файл
		const auto path = QDir(m_folder).filePath(QStringLiteral("%1_%2.mp4").arg(count() + 1, 2, 10, QLatin1Char('0')).arg(fileName));

		auto channel = std::make_unique<Channel>();
		channel->name = name;
		channel->source = source;
		channel->process.setStandardOutputFile(QProcess::nullDevice());
		channel->process.setStandardErrorFile(QDir(m_folder).filePath(QStringLiteral("ffmpeg.log")), QIODevice::Append);
		// фрагментированный mp4 остаётся читаемым, даже если Master или ПК выключится посреди записи
		channel->process.start(m_ffmpeg, {
			QStringLiteral("-hide_banner"), QStringLiteral("-loglevel"), QStringLiteral("error"),
			QStringLiteral("-f"), QStringLiteral("image2pipe"), QStringLiteral("-c:v"), QStringLiteral("mjpeg"),
			QStringLiteral("-framerate"), QString::number(m_quality.fps), QStringLiteral("-i"), QStringLiteral("-"),
			QStringLiteral("-c:v"), QStringLiteral("libx264"), QStringLiteral("-preset"), QStringLiteral("veryfast"),
			QStringLiteral("-tune"), QStringLiteral("stillimage"),
			QStringLiteral("-crf"), QString::number(m_quality.crf), QStringLiteral("-pix_fmt"), QStringLiteral("yuv420p"),
			QStringLiteral("-g"), QString::number(m_quality.fps * 5), QStringLiteral("-bf"), QStringLiteral("0"),
			QStringLiteral("-movflags"), QStringLiteral("+frag_keyframe+empty_moov"),
			path });
		if (channel->process.waitForStarted() == false)
		{
			return false;
		}

		m_channels.push_back(std::move(channel));
		return true;
	}

	void start()
	{
		if (m_channels.empty() == false)
		{
			m_elapsed.start();
			m_timer.start(m_interval);
		}
	}

	void stop()
	{
		m_timer.stop();
		++m_generation; // готовые кадры, которые ещё в очереди, больше не нужны
		m_pool.waitForDone();
		for (auto& channel : m_channels)
		{
			channel->process.closeWriteChannel();
		}
		for (auto& channel : m_channels)
		{
			if (channel->process.state() != QProcess::NotRunning && channel->process.waitForFinished(10000) == false)
			{
				channel->process.kill();
				channel->process.waitForFinished(1000);
			}
		}
		m_channels.clear();
	}

	// компьютеры, у которых ffmpeg завершился раньше времени
	QStringList failed() const
	{
		QStringList names;
		for (const auto& channel : m_channels)
		{
			if (channel->process.state() == QProcess::NotRunning)
			{
				names.append(channel->name);
			}
		}
		return names;
	}

private:
	struct Channel
	{
		QString name;
		Source source;
		QProcess process;
		qint64 frames = 0;
		QByteArray jpeg;       // последний готовый кадр
		qint64 imageKey = -1;  // какая картинка в нём (QImage::cacheKey)
		qint64 second = -1;    // какая секунда в подписи
		bool busy = false;     // кадр сжимается в фоне
	};

	static QByteArray renderFrame(const QString& name, const QImage& screen, const QDateTime& time, QSize size)
	{
		QImage canvas(size, QImage::Format_RGB32);
		canvas.fill(Qt::black);

		QPainter painter(&canvas);
		if (screen.isNull())
		{
			painter.setPen(Qt::white);
			painter.drawText(canvas.rect(), Qt::AlignCenter, QStringLiteral("нет связи"));
		}
		else
		{
			const auto scaled = screen.scaled(canvas.size(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
			painter.drawImage((canvas.width() - scaled.width()) / 2, (canvas.height() - scaled.height()) / 2, scaled);
		}

		auto font = painter.font();
		font.setPixelSize(std::max(12, size.height() / 48));
		painter.setFont(font);
		const auto label = name + QStringLiteral("  ") + time.toString(QStringLiteral("dd.MM.yyyy HH:mm:ss"));
		const auto box = painter.fontMetrics().boundingRect(label).adjusted(-6, -3, 6, 3);
		const QRect target(4, 4, box.width(), box.height());
		painter.fillRect(target, QColor(0, 0, 0, 180));
		painter.setPen(Qt::yellow);
		painter.drawText(target, Qt::AlignCenter, label);
		painter.end();

		QByteArray data;
		QBuffer buffer(&data);
		buffer.open(QIODevice::WriteOnly);
		canvas.save(&buffer, "JPG", 85);
		return data;
	}

	void tick()
	{
		const auto now = QDateTime::currentDateTime();
		const auto second = now.toSecsSinceEpoch();
		// сколько кадров должно быть в каждом видео к этому моменту
		const auto due = m_elapsed.elapsed() / m_interval + 1;
		const QSize size(m_quality.width, m_quality.height);
		for (auto& owned : m_channels)
		{
			auto& channel = *owned;
			if (channel.process.state() != QProcess::Running)
			{
				continue;
			}
			const auto image = channel.source();
			if (channel.busy == false && (image.cacheKey() != channel.imageKey || second != channel.second || channel.jpeg.isEmpty()))
			{
				channel.busy = true;
				channel.imageKey = image.cacheKey();
				channel.second = second;
				const auto generation = m_generation;
				auto* target = &channel;
				QPointer<Recorder> self(this);
				m_pool.start([self, target, generation, name = channel.name, image, now, size]() {
					auto jpeg = renderFrame(name, image, now, size);
					if (self)
					{
						QMetaObject::invokeMethod(self, [self, target, generation, jpeg]() {
							if (self && self->m_generation == generation)
							{
								target->jpeg = jpeg;
								target->busy = false;
							}
						}, Qt::QueuedConnection);
					}
				});
			}
			// не копить память, если ffmpeg или диск не успевают
			while (channel.jpeg.isEmpty() == false && channel.frames < due && channel.process.bytesToWrite() <= 16 * 1024 * 1024)
			{
				channel.process.write(channel.jpeg);
				++channel.frames;
			}
		}
	}

	const QString m_ffmpeg;
	const QString m_folder;
	const Quality m_quality;
	const int m_interval;
	std::vector<std::unique_ptr<Channel>> m_channels;
	QTimer m_timer;
	QElapsedTimer m_elapsed;
	QThreadPool m_pool;
	int m_generation = 0;
};
