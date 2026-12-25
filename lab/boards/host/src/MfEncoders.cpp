#include <initguid.h>

#include "MfEncoders.h"

#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <codecapi.h>
#include <wmcodecdsp.h>
#include <strmif.h>

#include <QString>

#include <vector>

namespace Mf
{

template <class T> struct Com
{
	T* p = nullptr;
	Com() = default;
	Com(const Com&) = delete;
	~Com() { reset(); }
	void reset()
	{
		if (p)
			p->Release();
		p = nullptr;
	}
	T** put()
	{
		reset();
		return &p;
	}
	T* operator->() const { return p; }
	explicit operator bool() const { return p != nullptr; }
};

bool startup()
{
	static const bool ok = [] {
		const HRESULT c = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		(void)c; // уже инициализировано другим режимом — не страшно
		return SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
	}();
	return ok;
}

static const GUID kLowLatency = {STATIC_CODECAPI_AVLowLatencyMode};
static const GUID kRateMode = {STATIC_CODECAPI_AVEncCommonRateControlMode};
static const GUID kMeanBitRate = {STATIC_CODECAPI_AVEncCommonMeanBitRate};
static const GUID kGop = {STATIC_CODECAPI_AVEncMPVGOPSize};
static const GUID kForceKey = {STATIC_CODECAPI_AVEncVideoForceKeyFrame};
static const GUID kBFrames = {STATIC_CODECAPI_AVEncMPVDefaultBPictureCount};
static const GUID kSpeed = {STATIC_CODECAPI_AVEncCommonQualityVsSpeed};

static HRESULT setBool(ICodecAPI* api, const GUID& key, bool v)
{
	VARIANT var;
	VariantInit(&var);
	var.vt = VT_BOOL;
	var.boolVal = v ? VARIANT_TRUE : VARIANT_FALSE;
	return api->SetValue(&key, &var);
}

static HRESULT setU32(ICodecAPI* api, const GUID& key, ULONG v)
{
	VARIANT var;
	VariantInit(&var);
	var.vt = VT_UI4;
	var.ulVal = v;
	return api->SetValue(&key, &var);
}

static QString hr(const char* what, HRESULT r) { return QStringLiteral("%1: 0x%2").arg(QString::fromLatin1(what)).arg(quint32(r), 8, 16, QLatin1Char('0')); }

// ---------------- H.264 ----------------

struct H264Encoder::Impl
{
	Com<IMFTransform> mft;
	Com<IMFMediaEventGenerator> events; // у аппаратных кодеров (асинхронных)
	int needInput = 0;
	Com<ICodecAPI> api;
	QByteArray header; // SPS/PPS из типа выхода
	DWORD outSize = 0;
	bool provides = false;
};

H264Encoder::H264Encoder() = default;
H264Encoder::~H264Encoder() { close(); }

void H264Encoder::close() { d.reset(); }

bool H264Encoder::open(int w, int h, int fps, int kbps, int gop, QString* error, bool hardware)
{
	if (hardware && openImpl(true, w, h, fps, kbps, gop, error))
		return true;
	return openImpl(false, w, h, fps, kbps, gop, error);
}

bool H264Encoder::openImpl(bool hw, int w, int h, int fps, int kbps, int gop, QString* error)
{
	close();
	m_hw = false;
	m_fps = fps;
	if (!startup())
	{
		if (error)
			*error = "MFStartup не удался";
		return false;
	}
	d = std::make_unique<Impl>();
	m_w = w;
	m_h = h;
	HRESULT r = E_FAIL;
	if (hw)
	{
		MFT_REGISTER_TYPE_INFO outType{MFMediaType_Video, MFVideoFormat_H264};
		IMFActivate** act = nullptr;
		UINT32 n = 0;
		if (SUCCEEDED(MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER, nullptr, &outType, &act, &n)))
		{
			for (UINT32 i = 0; i < n; ++i)
			{
				if (!d->mft && SUCCEEDED(act[i]->ActivateObject(IID_PPV_ARGS(d->mft.put()))))
					r = S_OK;
				act[i]->Release();
			}
			CoTaskMemFree(act);
		}
		if (!d->mft)
		{
			d.reset();
			return false;
		}
		Com<IMFAttributes> attrs;
		if (SUCCEEDED(d->mft->GetAttributes(attrs.put())))
		{
			attrs->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE);
			attrs->SetUINT32(MF_LOW_LATENCY, TRUE);
		}
		d->mft->QueryInterface(IID_PPV_ARGS(d->events.put()));
		if (!d->events)
		{
			d.reset();
			return false;
		}
	}
	else
		r = CoCreateInstance(CLSID_CMSH264EncoderMFT, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(d->mft.put()));
	if (FAILED(r))
	{
		if (error)
			*error = hr("кодер H.264 не найден", r);
		d.reset();
		return false;
	}
	static const GUID iidCodecApi = {0x901db4c7, 0x31ce, 0x41a2, {0x85, 0xdc, 0x8f, 0xa0, 0xbf, 0x41, 0xb8, 0xda}};
	d->mft->QueryInterface(iidCodecApi, reinterpret_cast<void**>(d->api.put()));
	if (d->api)
	{
		const HRESULT rl = setBool(d->api.p, kLowLatency, true);
		if (error)
			*error = hr("low latency", rl);
		setU32(d->api.p, kRateMode, eAVEncCommonRateControlMode_CBR);
		setU32(d->api.p, kMeanBitRate, ULONG(kbps) * 1000);
		setU32(d->api.p, kGop, ULONG(gop));
		setU32(d->api.p, kBFrames, 0);
		setU32(d->api.p, kSpeed, 20); // скорость важнее качества: кодек работает в реальном времени
	}
	Com<IMFMediaType> out;
	MFCreateMediaType(out.put());
	out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
	out->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
	out->SetUINT32(MF_MT_AVG_BITRATE, UINT32(kbps) * 1000);
	MFSetAttributeSize(out.p, MF_MT_FRAME_SIZE, UINT32(w), UINT32(h));
	MFSetAttributeRatio(out.p, MF_MT_FRAME_RATE, UINT32(fps), 1);
	MFSetAttributeRatio(out.p, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
	out->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
	out->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_Main);
	r = d->mft->SetOutputType(0, out.p, 0);
	if (FAILED(r))
	{
		if (error)
			*error = hr("тип выхода H.264", r);
		d.reset();
		return false;
	}
	Com<IMFMediaType> in;
	MFCreateMediaType(in.put());
	in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
	in->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
	MFSetAttributeSize(in.p, MF_MT_FRAME_SIZE, UINT32(w), UINT32(h));
	MFSetAttributeRatio(in.p, MF_MT_FRAME_RATE, UINT32(fps), 1);
	MFSetAttributeRatio(in.p, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
	in->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
	r = d->mft->SetInputType(0, in.p, 0);
	if (FAILED(r))
	{
		if (error)
			*error = hr("тип входа NV12", r);
		d.reset();
		return false;
	}
	// SPS/PPS: если кодер не повторяет их в потоке, берём из типа выхода и кладём перед каждым ключевым кадром
	Com<IMFMediaType> cur;
	if (SUCCEEDED(d->mft->GetOutputCurrentType(0, cur.put())))
	{
		UINT32 n = 0;
		if (SUCCEEDED(cur->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &n)) && n > 0)
		{
			d->header.resize(int(n));
			cur->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, reinterpret_cast<UINT8*>(d->header.data()), n, nullptr);
		}
	}
	MFT_OUTPUT_STREAM_INFO info{};
	d->mft->GetOutputStreamInfo(0, &info);
	d->outSize = info.cbSize ? info.cbSize : DWORD(w * h);
	d->provides = (info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;
	d->mft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
	d->mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
	if (hw)
	{
		// аппаратный кодер должен сам попросить кадр; не попросил за секунду — он не подходит, берём программный
		const DWORD end = GetTickCount() + 1000;
		bool asked = false;
		while (!asked && GetTickCount() < end)
		{
			Com<IMFMediaEvent> ev;
			const HRESULT er = d->events->GetEvent(MF_EVENT_FLAG_NO_WAIT, ev.put());
			if (SUCCEEDED(er))
			{
				MediaEventType type = 0;
				ev->GetType(&type);
				if (type == METransformNeedInput)
				{
					++d->needInput;
					asked = true;
				}
			}
			else
				Sleep(5);
		}
		if (!asked)
		{
			if (error)
				*error = "аппаратный кодер не запросил кадр";
			d.reset();
			return false;
		}
		m_hw = true;
	}
	return true;
}

static bool hasNal(const QByteArray& b, int type)
{
	const uchar* p = reinterpret_cast<const uchar*>(b.constData());
	const int n = int(b.size());
	for (int i = 0; i + 4 < n; ++i)
		if (p[i] == 0 && p[i + 1] == 0 && (p[i + 2] == 1 || (p[i + 2] == 0 && p[i + 3] == 1)))
		{
			const int at = p[i + 2] == 1 ? i + 3 : i + 4;
			if (at < n && (p[at] & 0x1F) == type)
				return true;
		}
	return false;
}

bool H264Encoder::encode(const uchar* nv12, qint64 pts, bool forceKey, const Out& out)
{
	if (!d)
		return false;
	if (m_hw)
		return encodeAsync(nv12, pts, forceKey, out);
	if (forceKey && d->api)
		setU32(d->api.p, kForceKey, 1);
	const DWORD size = DWORD(m_w * m_h * 3 / 2);
	Com<IMFMediaBuffer> buf;
	if (FAILED(MFCreateMemoryBuffer(size, buf.put())))
		return false;
	BYTE* dst = nullptr;
	buf->Lock(&dst, nullptr, nullptr);
	memcpy(dst, nv12, size);
	buf->Unlock();
	buf->SetCurrentLength(size);
	Com<IMFSample> sample;
	MFCreateSample(sample.put());
	sample->AddBuffer(buf.p);
	sample->SetSampleTime(pts);
	sample->SetSampleDuration(10'000'000 / 25);
	HRESULT r = d->mft->ProcessInput(0, sample.p, 0);
	if (FAILED(r) && r != MF_E_NOTACCEPTING)
		return false;
	for (;;)
	{
		MFT_OUTPUT_DATA_BUFFER o{};
		Com<IMFSample> own;
		Com<IMFMediaBuffer> ob;
		if (!d->provides)
		{
			MFCreateSample(own.put());
			MFCreateMemoryBuffer(d->outSize, ob.put());
			own->AddBuffer(ob.p);
			o.pSample = own.p;
		}
		DWORD status = 0;
		r = d->mft->ProcessOutput(0, 1, &o, &status);
		if (r == MF_E_TRANSFORM_NEED_MORE_INPUT)
			break;
		if (r == MF_E_TRANSFORM_STREAM_CHANGE)
			continue;
		if (FAILED(r))
			return false;
		IMFSample* got = o.pSample;
		Com<IMFMediaBuffer> cb;
		got->ConvertToContiguousBuffer(cb.put());
		BYTE* src = nullptr;
		DWORD len = 0;
		cb->Lock(&src, nullptr, &len);
		QByteArray frame(reinterpret_cast<const char*>(src), int(len));
		cb->Unlock();
		LONGLONG t = pts;
		got->GetSampleTime(&t);
		if (d->provides && o.pSample)
			o.pSample->Release();
		if (o.pEvents)
			o.pEvents->Release();
		const bool key = hasNal(frame, 5);
		if (key && !hasNal(frame, 7) && !d->header.isEmpty())
			frame = d->header + frame;
		out(frame, key, t);
	}
	return true;
}

bool H264Encoder::encodeAsync(const uchar* nv12, qint64 pts, bool forceKey, const Out& out)
{
	if (forceKey && d->api)
		setU32(d->api.p, kForceKey, 1);
	// выход готового кадра: вызывается, когда кодер сообщил METransformHaveOutput
	auto takeOutput = [&]() {
		MFT_OUTPUT_DATA_BUFFER o{};
		Com<IMFSample> own;
		Com<IMFMediaBuffer> ob;
		if (!d->provides)
		{
			MFCreateSample(own.put());
			MFCreateMemoryBuffer(d->outSize, ob.put());
			own->AddBuffer(ob.p);
			o.pSample = own.p;
		}
		DWORD status = 0;
		const HRESULT r = d->mft->ProcessOutput(0, 1, &o, &status);
		if (FAILED(r))
			return r == MF_E_TRANSFORM_STREAM_CHANGE;
		IMFSample* got = o.pSample;
		Com<IMFMediaBuffer> cb;
		got->ConvertToContiguousBuffer(cb.put());
		BYTE* src = nullptr;
		DWORD len = 0;
		cb->Lock(&src, nullptr, &len);
		QByteArray frame(reinterpret_cast<const char*>(src), int(len));
		cb->Unlock();
		LONGLONG t = pts;
		got->GetSampleTime(&t);
		if (d->provides && o.pSample)
			o.pSample->Release();
		if (o.pEvents)
			o.pEvents->Release();
		const bool key = hasNal(frame, 5);
		if (key && !hasNal(frame, 7) && !d->header.isEmpty())
			frame = d->header + frame;
		out(frame, key, t);
		return true;
	};
	// собрать накопившиеся события (ждать не нужно)
	auto pump = [&](DWORD waitMs) {
		const DWORD end = GetTickCount() + waitMs;
		for (;;)
		{
			Com<IMFMediaEvent> ev;
			const HRESULT er = d->events->GetEvent(MF_EVENT_FLAG_NO_WAIT, ev.put());
			if (FAILED(er))
			{
				if (GetTickCount() >= end)
					return;
				Sleep(1);
				continue;
			}
			MediaEventType type = 0;
			ev->GetType(&type);
			if (type == METransformNeedInput)
				++d->needInput;
			else if (type == METransformHaveOutput)
				takeOutput();
		}
	};
	// кодер должен попросить кадр; не попросил за 100 мс — кадр пропускаем
	for (int i = 0; i < 100 && d->needInput == 0; ++i)
		pump(1);
	if (d->needInput == 0)
		return true;
	const DWORD size = DWORD(m_w * m_h * 3 / 2);
	Com<IMFMediaBuffer> buf;
	if (FAILED(MFCreateMemoryBuffer(size, buf.put())))
		return false;
	BYTE* dst = nullptr;
	buf->Lock(&dst, nullptr, nullptr);
	memcpy(dst, nv12, size);
	buf->Unlock();
	buf->SetCurrentLength(size);
	Com<IMFSample> sample;
	MFCreateSample(sample.put());
	sample->AddBuffer(buf.p);
	sample->SetSampleTime(pts);
	sample->SetSampleDuration(10'000'000 / m_fps);
	if (FAILED(d->mft->ProcessInput(0, sample.p, 0)))
		return false;
	--d->needInput;
	pump(15); // выход обычно готов в пределах пары миллисекунд
	return true;
}

// ---------------- AAC ----------------

struct AacEncoder::Impl
{
	Com<IMFTransform> mft;
	DWORD outSize = 0;
	int rate = 48000, channels = 2;
	qint64 fed = 0; // отсчётов (на канал) подано
	QByteArray pending;
};

AacEncoder::AacEncoder() = default;
AacEncoder::~AacEncoder() { close(); }

void AacEncoder::close() { d.reset(); }

bool AacEncoder::open(int rate, int channels, int kbps, QString* error)
{
	close();
	if (!startup())
		return false;
	d = std::make_unique<Impl>();
	d->rate = rate;
	d->channels = channels;
	HRESULT r = CoCreateInstance(CLSID_AACMFTEncoder, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(d->mft.put()));
	if (FAILED(r))
	{
		if (error)
			*error = hr("кодер AAC не найден", r);
		d.reset();
		return false;
	}
	Com<IMFMediaType> out;
	MFCreateMediaType(out.put());
	out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
	out->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
	out->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
	out->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, UINT32(rate));
	out->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, UINT32(channels));
	out->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, UINT32(kbps * 1000 / 8));
	out->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 1); // ADTS
	out->SetUINT32(MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION, 0x29);
	r = d->mft->SetOutputType(0, out.p, 0);
	if (FAILED(r))
	{
		if (error)
			*error = hr("тип выхода AAC", r);
		d.reset();
		return false;
	}
	Com<IMFMediaType> in;
	MFCreateMediaType(in.put());
	in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
	in->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
	in->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
	in->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, UINT32(rate));
	in->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, UINT32(channels));
	in->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, UINT32(channels * 2));
	in->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, UINT32(rate * channels * 2));
	r = d->mft->SetInputType(0, in.p, 0);
	if (FAILED(r))
	{
		if (error)
			*error = hr("тип входа PCM", r);
		d.reset();
		return false;
	}
	MFT_OUTPUT_STREAM_INFO info{};
	d->mft->GetOutputStreamInfo(0, &info);
	d->outSize = info.cbSize ? info.cbSize : 8192;
	d->mft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
	d->mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
	return true;
}

bool AacEncoder::encode(const QByteArray& pcm, qint64 pts, const Out& out)
{
	if (!d || pcm.isEmpty())
		return d != nullptr;
	Com<IMFMediaBuffer> buf;
	if (FAILED(MFCreateMemoryBuffer(DWORD(pcm.size()), buf.put())))
		return false;
	BYTE* dst = nullptr;
	buf->Lock(&dst, nullptr, nullptr);
	memcpy(dst, pcm.constData(), size_t(pcm.size()));
	buf->Unlock();
	buf->SetCurrentLength(DWORD(pcm.size()));
	Com<IMFSample> sample;
	MFCreateSample(sample.put());
	sample->AddBuffer(buf.p);
	sample->SetSampleTime(pts);
	const qint64 frames = pcm.size() / (d->channels * 2);
	sample->SetSampleDuration(frames * 10'000'000 / d->rate);
	HRESULT r = d->mft->ProcessInput(0, sample.p, 0);
	if (FAILED(r) && r != MF_E_NOTACCEPTING)
		return false;
	for (;;)
	{
		MFT_OUTPUT_DATA_BUFFER o{};
		Com<IMFSample> own;
		Com<IMFMediaBuffer> ob;
		MFCreateSample(own.put());
		MFCreateMemoryBuffer(d->outSize, ob.put());
		own->AddBuffer(ob.p);
		o.pSample = own.p;
		DWORD status = 0;
		r = d->mft->ProcessOutput(0, 1, &o, &status);
		if (r == MF_E_TRANSFORM_NEED_MORE_INPUT)
			break;
		if (FAILED(r))
			return false;
		Com<IMFMediaBuffer> cb;
		own->ConvertToContiguousBuffer(cb.put());
		BYTE* src = nullptr;
		DWORD len = 0;
		cb->Lock(&src, nullptr, &len);
		const QByteArray frame(reinterpret_cast<const char*>(src), int(len));
		cb->Unlock();
		LONGLONG t = pts;
		own->GetSampleTime(&t);
		if (o.pEvents)
			o.pEvents->Release();
		out(frame, t);
	}
	return true;
}

}
