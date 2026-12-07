// SPDX-License-Identifier: GPL-2.0-or-later
// Пишет экраны в mp4: по одному процессу ffmpeg на компьютер, кадр каждые 2 секунды.
#pragma once

#include <QBuffer>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QImage>
#include <QPainter>
#include <QProcess>
#include <QRegularExpression>
#include <QTimer>

#include <functional>
#include <memory>
#include <vector>

class Recorder : public QObject
{
public:
	using Source = std::function<QImage()>;

	static constexpr int FrameIntervalMs = 2000;

	Recorder(const QString& ffmpeg, const QString& folder, QObject* parent = nullptr) :
		QObject(parent),
		m_ffmpeg(ffmpeg),
		m_folder(folder)
	{
		connect(&m_timer, &QTimer::timeout, this, [this]() { writeNextFrame(); });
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
			QStringLiteral("-framerate"), QStringLiteral("1000/%1").arg(FrameIntervalMs), QStringLiteral("-i"), QStringLiteral("-"),
			QStringLiteral("-c:v"), QStringLiteral("libx264"), QStringLiteral("-preset"), QStringLiteral("veryfast"),
			QStringLiteral("-crf"), QStringLiteral("30"), QStringLiteral("-pix_fmt"), QStringLiteral("yuv420p"),
			QStringLiteral("-g"), QStringLiteral("10"), QStringLiteral("-bf"), QStringLiteral("0"),QStringLiteral("-movflags"), QStringLiteral("+frag_keyframe+empty_moov"),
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
			// компьютеры обрабатываются по очереди, чтобы интерфейс Master не подвисал
			m_timer.start(FrameIntervalMs / count());
		}
	}

	void stop()
	{
		m_timer.stop();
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
	};

	static QByteArray renderFrame(const QString& name, const QImage& screen)
	{
		QImage canvas(1280, 720, QImage::Format_RGB32);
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

		const auto label = name + QStringLiteral("  ") + QDateTime::currentDateTime().toString(QStringLiteral("dd.MM.yyyy HH:mm:ss"));
		const auto box = painter.fontMetrics().boundingRect(label).adjusted(-6, -3, 6, 3);
		const QRect target(4, 4, box.width(), box.height());
		painter.fillRect(target, QColor(0, 0, 0, 180));
		painter.setPen(Qt::yellow);
		painter.drawText(target, Qt::AlignCenter, label);
		painter.end();

		QByteArray data;
		QBuffer buffer(&data);
		buffer.open(QIODevice::WriteOnly);
		canvas.save(&buffer, "JPG", 80);
		return data;
	}

	void writeNextFrame()
	{
		auto& channel = *m_channels[m_next++ % m_channels.size()];
		// не копить память, если ffmpeg или диск не успевают
		if (channel.process.state() != QProcess::Running || channel.process.bytesToWrite() > 8 * 1024 * 1024)
		{
			return;
		}

		// если таймер отставал, кадр повторяется, чтобы длина видео совпадала с реальным временем
		const auto due = m_elapsed.elapsed() / FrameIntervalMs + 1;
		const auto frame = renderFrame(channel.name, channel.source());
		do
		{
			channel.process.write(frame);
		}
		while (++channel.frames < due && channel.process.bytesToWrite() <= 8 * 1024 * 1024);
	}

	const QString m_ffmpeg;
	const QString m_folder;
	std::vector<std::unique_ptr<Channel>> m_channels;
	QTimer m_timer;
	QElapsedTimer m_elapsed;
	size_t m_next = 0;
};
