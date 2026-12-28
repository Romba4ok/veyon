// SPDX-License-Identifier: GPL-2.0-or-later

#include <QCloseEvent>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QPainter>
#include <QScreen>
#include <QTcpSocket>
#include <QThread>

#include <windows.h>
#include <codecapi.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <wmcodecdsp.h>

#include <functional>

#include "CastAudio.h"
#include "ScreenCastView.h"


namespace
{

template<class T>
void release(T*& p)
{
	if (p)
	{
		p->Release();
		p = nullptr;
	}
}

}


// Декодер H.264 Windows (CLSID_CMSH264DecoderMFT): Annex B на входе, NV12 на выходе
class ScreenCastDecoder
{
public:
	// кадр NV12: плоскость Y (pitch на строку, rows строк с выравниванием), за ней UV; показывать width x height
	using Out = std::function<void(const uchar* nv12, int pitch, int rows, int width, int height)>;

	~ScreenCastDecoder()
	{
		if (m_t)
		{
			m_t->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
		}
		release(m_t);
	}

	bool open(QString* error)
	{
		HRESULT hr = CoCreateInstance(CLSID_CMSH264DecoderMFT, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_t));
		if (FAILED(hr))
		{
			*error = QStringLiteral("нет декодера H.264 Windows (0x%1)").arg(quint32(hr), 8, 16, QLatin1Char('0'));
			return false;
		}
		IMFAttributes* attributes = nullptr;
		if (SUCCEEDED(m_t->GetAttributes(&attributes)))
		{
			attributes->SetUINT32(CODECAPI_AVLowLatencyMode, TRUE); // кадр сразу, без очереди на переупорядочивание
			release(attributes);
		}
		IMFMediaType* input = nullptr;
		MFCreateMediaType(&input);
		input->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
		input->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
		hr = m_t->SetInputType(0, input, 0);
		release(input);
		if (FAILED(hr) || setOutput() == false)
		{
			*error = QStringLiteral("декодер H.264 не принял формат (0x%1)").arg(quint32(hr), 8, 16, QLatin1Char('0'));
			return false;
		}
		m_t->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
		m_t->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
		return true;
	}

	bool decode(const QByteArray& annexB, qint64 microseconds, const Out& out)
	{
		IMFSample* sample = nullptr;
		IMFMediaBuffer* buffer = nullptr;
		if (FAILED(MFCreateSample(&sample)) || FAILED(MFCreateMemoryBuffer(DWORD(annexB.size()), &buffer)))
		{
			release(sample);
			return false;
		}
		BYTE* data = nullptr;
		buffer->Lock(&data, nullptr, nullptr);
		memcpy(data, annexB.constData(), size_t(annexB.size()));
		buffer->Unlock();
		buffer->SetCurrentLength(DWORD(annexB.size()));
		sample->AddBuffer(buffer);
		sample->SetSampleTime(microseconds * 10);
		release(buffer);
		HRESULT hr = m_t->ProcessInput(0, sample, 0);
		if (hr == MF_E_NOTACCEPTING)
		{
			pull(out);
			hr = m_t->ProcessInput(0, sample, 0);
		}
		release(sample);
		return SUCCEEDED(hr) && pull(out);
	}

private:
	bool setOutput()
	{
		for (DWORD index = 0; ; ++index)
		{
			IMFMediaType* type = nullptr;
			if (FAILED(m_t->GetOutputAvailableType(0, index, &type)))
			{
				return false;
			}
			GUID subtype{};
			type->GetGUID(MF_MT_SUBTYPE, &subtype);
			if (subtype != MFVideoFormat_NV12)
			{
				release(type);
				continue;
			}
			const auto hr = m_t->SetOutputType(0, type, 0);
			MFGetAttributeSize(type, MF_MT_FRAME_SIZE, &m_width, &m_height);
			m_showWidth = m_width;
			m_showHeight = m_height;
			// 1080 строк кодируются как 1088: показываем только видимую часть
			MFVideoArea area{};
			if (SUCCEEDED(type->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<UINT8*>(&area), sizeof(area), nullptr)) &&
				area.Area.cx > 0 && area.Area.cy > 0)
			{
				m_showWidth = UINT32(area.Area.cx);
				m_showHeight = UINT32(area.Area.cy);
			}
			release(type);
			MFT_OUTPUT_STREAM_INFO info{};
			m_t->GetOutputStreamInfo(0, &info);
			m_provides = (info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;
			m_outputSize = info.cbSize;
			return SUCCEEDED(hr);
		}
	}

	bool pull(const Out& out)
	{
		for (;;)
		{
			MFT_OUTPUT_DATA_BUFFER output{};
			IMFSample* own = nullptr;
			if (m_provides == false)
			{
				IMFMediaBuffer* buffer = nullptr;
				if (FAILED(MFCreateSample(&own)) || FAILED(MFCreateMemoryBuffer(std::max<DWORD>(m_outputSize, m_width * m_height * 3 / 2), &buffer)))
				{
					release(own);
					return false;
				}
				own->AddBuffer(buffer);
				release(buffer);
				output.pSample = own;
			}
			DWORD status = 0;
			const auto hr = m_t->ProcessOutput(0, 1, &output, &status);
			release(output.pEvents);
			if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT)
			{
				release(own);
				return true;
			}
			if (hr == MF_E_TRANSFORM_STREAM_CHANGE)
			{
				release(own);
				if (setOutput() == false)
				{
					return false;
				}
				continue;
			}
			if (FAILED(hr) || output.pSample == nullptr)
			{
				release(own);
				return false;
			}
			IMFMediaBuffer* buffer = nullptr;
			if (SUCCEEDED(output.pSample->GetBufferByIndex(0, &buffer)))
			{
				IMF2DBuffer* plane = nullptr;
				BYTE* scan = nullptr;
				LONG pitch = 0;
				if (SUCCEEDED(buffer->QueryInterface(IID_PPV_ARGS(&plane))) && SUCCEEDED(plane->Lock2D(&scan, &pitch)))
				{
					out(scan, int(pitch), int(m_height), int(m_showWidth), int(m_showHeight));
					plane->Unlock2D();
				}
				else
				{
					BYTE* data = nullptr;
					DWORD length = 0;
					if (SUCCEEDED(buffer->Lock(&data, nullptr, &length)))
					{
						if (length >= m_width * m_height * 3 / 2)
						{
							out(data, int(m_width), int(m_height), int(m_showWidth), int(m_showHeight));
						}
						buffer->Unlock();
					}
				}
				release(plane);
				release(buffer);
			}
			if (output.pSample != own)
			{
				output.pSample->Release();
			}
			release(own);
		}
	}

	IMFTransform* m_t = nullptr;
	UINT32 m_width = 0, m_height = 0, m_showWidth = 0, m_showHeight = 0;
	DWORD m_outputSize = 0;
	bool m_provides = false;
};


namespace
{


// NV12 (BT.601, узкий диапазон - так его делает caspian-host) в RGB32
QImage toImage(const uchar* nv12, int pitch, int rows, int width, int height)
{
	QImage image(width, height, QImage::Format_RGB32);
	const uchar* uvPlane = nv12 + size_t(pitch) * size_t(rows);
	const auto clamp = [](int v) { return uchar(v < 0 ? 0 : v > 255 ? 255 : v); };
	for (int y = 0; y < height; ++y)
	{
		const uchar* yRow = nv12 + size_t(pitch) * size_t(y);
		const uchar* uvRow = uvPlane + size_t(pitch) * size_t(y / 2);
		auto line = reinterpret_cast<QRgb*>(image.scanLine(y));
		for (int x = 0; x < width; ++x)
		{
			const int c = 298 * (int(yRow[x]) - 16);
			const int d = int(uvRow[x & ~1]) - 128;
			const int e = int(uvRow[(x & ~1) + 1]) - 128;
			line[x] = qRgb(clamp((c + 409 * e + 128) >> 8), clamp((c - 100 * d - 208 * e + 128) >> 8), clamp((c + 516 * d + 128) >> 8));
		}
	}
	return image;
}

}


ScreenCastView::ScreenCastView(const QStringList& hosts, int port, const QString& token, bool fullscreen, QWidget* parent) :
	QWidget(parent),
	m_hosts(hosts),
	m_port(port),
	m_token(token),
	m_fullscreen(fullscreen)
{
	setWindowTitle(QStringLiteral("Экран преподавателя"));
	setAttribute(Qt::WA_OpaquePaintEvent);
	setMinimumSize(320, 200);
	if (fullscreen)
	{
		// внутри окна блокировки (LabPlugin) - обычный дочерний виджет на всю его площадь: флаг Qt::Window сделал бы
		// из него отдельное маленькое окно по центру, а блокировка закрыла бы экран пустой заливкой.
		// Без родителя - своё окно поверх всех, без рамки; закрыть его ученик не может - только конец показа
		if (parent == nullptr)
		{
			setWindowFlags(Qt::Window | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
		}
		setCursor(Qt::BlankCursor);
	}
	else
	{
		resize(1280, 760);
	}
}


ScreenCastView::~ScreenCastView()
{
	stop();
}


void ScreenCastView::start()
{
	if (m_thread.joinable())
	{
		return;
	}
	m_stop = false;
	m_thread = std::thread([this]() { run(); });
}


void ScreenCastView::stop()
{
	m_stop = true;
	if (m_thread.joinable())
	{
		m_thread.join();
	}
}


QString ScreenCastView::error() const
{
	QMutexLocker locker(&m_m);
	return m_error;
}


QImage ScreenCastView::picture() const
{
	QMutexLocker locker(&m_m);
	return m_image;
}


void ScreenCastView::run()
{
	const auto fail = [this](const QString& text) {
		QMutexLocker locker(&m_m);
		m_error = text;
	};
	const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
	MFStartup(MF_VERSION, MFSTARTUP_LITE);
	{
		ScreenCastDecoder decoder;
		CastAudio audio; // звук ПК преподавателя (есть только в показе его экрана, у экрана ученика звука нет)
		QString error;
		if (decoder.open(&error) == false)
		{
			fail(error);
		}
		else
		{
			// ПК преподавателя обрывает поток, когда меняет этому ученику качество (сеть не успевает или снова успевает):
			// тогда подключаемся заново, декодер тот же - он сам перестроится на новый размер кадра.
			// Конец показа - отказ 403 (ключ уже недействителен) или 10 с без связи
			QElapsedTimer lost;
			bool streamed = false;
			while (m_stop == false)
			{
				const auto result = session(decoder, audio, streamed);
				if (result == Finished || m_stop)
				{
					break;
				}
				if (streamed == false)
				{
					break; // первое подключение не удалось - текст ошибки уже записан
				}
				if (result == Again || lost.isValid() == false)
				{
					lost.start(); // поток шёл и оборвался: 10 с отсчитываются от этого обрыва
				}
				else if (lost.elapsed() > 10000)
				{
					fail(QStringLiteral("поток прервался"));
					break;
				}
				for (int i = 0; i < 5 && m_stop == false; ++i)
				{
					QThread::msleep(100);
				}
			}
		}
	}
	MFShutdown();
	if (com)
	{
		CoUninitialize();
	}
	if (m_stop == false)
	{
		QMetaObject::invokeMethod(this, [this]() {
			m_allowClose = true;
			Q_EMIT finished();
		}, Qt::QueuedConnection);
	}
}


ScreenCastView::Result ScreenCastView::session(ScreenCastDecoder& decoder, CastAudio& audio, bool& streamed)
{
	const auto fail = [this](const QString& text) {
		QMutexLocker locker(&m_m);
		m_error = text;
	};
	QTcpSocket socket;
	bool connected = false;
	for (const auto& host : m_hosts)
	{
		socket.connectToHost(host, quint16(m_port));
		if (socket.waitForConnected(3000))
		{
			connected = true;
			break;
		}
		socket.abort();
		if (m_stop)
		{
			return Finished;
		}
	}
	if (connected == false)
	{
		fail(QStringLiteral("нет связи с ПК преподавателя"));
		return Lost;
	}
	socket.setSocketOption(QAbstractSocket::LowDelayOption, 1);
	socket.setReadBufferSize(0);
	socket.write("GET /pcstream?t=" + m_token.toLatin1() + " HTTP/1.0\r\nHost: " + socket.peerName().toLatin1() + "\r\n\r\n");
	socket.flush();
	QByteArray buffer;
	bool header = true;
	int idle = 0;
	Result result = Lost;
	while (m_stop == false)
	{
		if (socket.bytesAvailable() == 0)
		{
			if (socket.state() != QAbstractSocket::ConnectedState && socket.bytesAvailable() == 0)
			{
				result = header ? Lost : Again;
				break;
			}
			if (socket.waitForReadyRead(500) == false)
			{
				// поток шлёт пустой кадр каждые 2 с: 15 с тишины - связи нет
				if ((idle += 500) >= 15000)
				{
					fail(QStringLiteral("поток прервался"));
					result = Finished;
					break;
				}
				if (socket.state() != QAbstractSocket::ConnectedState)
				{
					result = header ? Lost : Again;
					break;
				}
				continue;
			}
		}
		idle = 0;
		buffer += socket.readAll();
		if (header)
		{
			const auto end = buffer.indexOf("\r\n\r\n");
			if (end < 0)
			{
				if (buffer.size() > 8192)
				{
					result = Finished;
					break;
				}
				continue;
			}
			if (buffer.startsWith("HTTP/1.0 200") == false && buffer.startsWith("HTTP/1.1 200") == false)
			{
				fail(buffer.startsWith("HTTP/1.0 403") ? QStringLiteral("показ уже остановлен") : QStringLiteral("ПК преподавателя отказал"));
				result = Finished;
				break;
			}
			buffer.remove(0, end + 4);
			header = false;
			streamed = true;
		}
		// кадры: type u8, flags u8, длина u32, время мкс u64 (little-endian), данные
		qsizetype offset = 0;
		bool broken = false;
		while (buffer.size() - offset >= 14)
		{
			const auto head = reinterpret_cast<const uchar*>(buffer.constData() + offset);
			const quint32 length = quint32(head[2]) | quint32(head[3]) << 8 | quint32(head[4]) << 16 | quint32(head[5]) << 24;
			if (length > 32 * 1024 * 1024)
			{
				broken = true;
				break;
			}
			if (buffer.size() - offset < 14 + qsizetype(length))
			{
				break;
			}
			qint64 microseconds = 0;
			for (int i = 0; i < 8; ++i)
			{
				microseconds |= qint64(head[6 + i]) << (8 * i);
			}
			if (head[0] == 1 && length > 0)
			{
				decoder.decode(buffer.mid(offset + 14, length), microseconds,
							   [this](const uchar* nv12, int pitch, int rows, int width, int height) {
								   showFrame(toImage(nv12, pitch, rows, width, height));
							   });
			}
			else if (head[0] == 3 && length > 0)
			{
				// звук ПК преподавателя без сжатия (кадр 2 - AAC для досок - сюда не приходит)
				audio.feed(buffer.mid(offset + 14, length));
				m_audioBytes = audio.decoded();
				++m_audioFrames;
			}
			offset += 14 + qsizetype(length);
		}
		buffer.remove(0, offset);
		if (broken)
		{
			fail(QStringLiteral("повреждённый поток"));
			result = Again;
			break;
		}
	}
	socket.abort();
	return m_stop ? Finished : result;
}


void ScreenCastView::showFrame(const QImage& image)
{
	{
		QMutexLocker locker(&m_m);
		m_image = image;
	}
	++m_frames;
	QMetaObject::invokeMethod(this, [this]() {
		update();
		Q_EMIT frameShown();
	}, Qt::QueuedConnection);
}


void ScreenCastView::paintEvent(QPaintEvent*)
{
	QPainter painter(this);
	painter.fillRect(rect(), Qt::black);
	const auto image = picture();
	if (image.isNull())
	{
		painter.setPen(QColor(200, 200, 200));
		painter.drawText(rect(), Qt::AlignCenter, error().isEmpty() ? QStringLiteral("Подключение к экрану преподавателя…") : error());
		return;
	}
	painter.setRenderHint(QPainter::SmoothPixmapTransform);
	const auto size = image.size().scaled(this->size(), Qt::KeepAspectRatio);
	painter.drawImage(QRect(QPoint((width() - size.width()) / 2, (height() - size.height()) / 2), size), image);
}


void ScreenCastView::closeEvent(QCloseEvent* event)
{
	// на весь экран ученик закрыть не может (как «Демонстрация» Veyon); в окне - может
	if (m_fullscreen && m_allowClose == false)
	{
		event->ignore();
		return;
	}
	m_stop = true;
	event->accept();
}
