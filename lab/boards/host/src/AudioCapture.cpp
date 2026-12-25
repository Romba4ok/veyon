#include <initguid.h>

#include "AudioCapture.h"

#include <windows.h>
#include <audioclient.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <ks.h>
#include <ksmedia.h>

#include <QFile>
#include <QMutex>
#include <QString>
#include <QStringList>

#include <cmath>
#include <vector>

namespace Audio
{

struct Loopback::Impl
{
	IMMDeviceEnumerator* en = nullptr;
	IMMDevice* dev = nullptr;
	IAudioClient* client = nullptr;
	IAudioCaptureClient* cap = nullptr;
	WAVEFORMATEX* fmt = nullptr;
	bool isFloat = false;
	bool lost = false; // захват перестал работать (устройство выдернули, поменяли формат)
	bool apps = false; // process loopback, а не устройство
	HANDLE event = nullptr;
	QString id; // какое устройство открыто
	int channels = 2, bits = 16;
	int srcRate = 48000;
	double pos = 0; // положение при пересчёте частоты (линейная интерполяция)
	std::vector<float> carry; // хвост прошлого пакета для интерполяции: пара L, R
};

static const GUID kClsidEnumerator = {0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
static const GUID kIidEnumerator = {0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}};
static const GUID kIidClient = {0x1CB9AD4C, 0xDBFA, 0x4C32, {0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2}};
static const GUID kIidCapture = {0xC8ADBD64, 0xE71E, 0x48A0, {0xA4, 0xDE, 0x18, 0x5C, 0x39, 0x5C, 0xD3, 0x17}};
static const GUID kIidVolume = {0x5CDF2C82, 0x841E, 0x4546, {0x97, 0x22, 0x0C, 0xF7, 0x40, 0x78, 0x22, 0x9A}};
static const GUID kIidHandler = {0x41D949AB, 0x9862, 0x444A, {0x80, 0xF6, 0xC2, 0x61, 0x33, 0x4D, 0xA5, 0xEB}};
static const GUID kIidAgile = {0x94EA2B94, 0xE9CC, 0x49E0, {0xC0, 0xFF, 0xEE, 0x64, 0xCA, 0x8F, 0x5B, 0x90}};

// Ответ на ActivateAudioInterfaceAsync; объявлено здесь, потому что в заголовках MinGW этих типов может не быть.
// Не в безымянном пространстве имён: там GCC считает, что реализаций нет, и при оптимизации вызов уходит в мусор.
namespace AudioCom
{
struct Operation : IUnknown
{
	virtual HRESULT STDMETHODCALLTYPE GetActivateResult(HRESULT* result, IUnknown** iface) = 0;
};

struct Handler : IUnknown
{
	LONG refs = 1;
	HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	~Handler() { CloseHandle(done); }
	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override
	{
		if (iid != IID_IUnknown && iid != kIidHandler && iid != kIidAgile)
		{
			*out = nullptr;
			return E_NOINTERFACE;
		}
		*out = this;
		AddRef();
		return S_OK;
	}
	ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs); }
	ULONG STDMETHODCALLTYPE Release() override
	{
		const LONG n = InterlockedDecrement(&refs);
		if (!n)
			delete this;
		return n;
	}
	virtual HRESULT STDMETHODCALLTYPE ActivateCompleted(Operation*)
	{
		SetEvent(done);
		return S_OK;
	}
};

struct ActivationParams { DWORD type, pid, mode; }; // AUDIOCLIENT_ACTIVATION_PARAMS
}

using AudioCom::ActivationParams;
using AudioCom::Handler;
using AudioCom::Operation;

Loopback::Loopback() = default;
Loopback::~Loopback() { close(); }

void Loopback::close()
{
	if (!d)
		return;
	if (d->client)
		d->client->Stop();
	if (d->cap)
		d->cap->Release();
	if (d->client)
		d->client->Release();
	if (d->fmt)
		CoTaskMemFree(d->fmt);
	if (d->event)
		CloseHandle(d->event);
	if (d->dev)
		d->dev->Release();
	if (d->en)
		d->en->Release();
	d.reset();
}

bool Loopback::appsOnly() const { return d && d->apps; }

// звук всех программ, кроме нашей, до устройства вывода
bool Loopback::openApps()
{
	using Activate = HRESULT(WINAPI*)(LPCWSTR, REFIID, PROPVARIANT*, IUnknown*, Operation**);
	const HMODULE lib = LoadLibraryW(L"mmdevapi.dll");
	const auto activate = lib ? reinterpret_cast<Activate>(reinterpret_cast<void*>(GetProcAddress(lib, "ActivateAudioInterfaceAsync"))) : nullptr;
	if (!activate)
		return false;
	d = std::make_unique<Impl>();
	d->apps = true;
	ActivationParams params{1, GetCurrentProcessId(), 1}; // process loopback, всё кроме дерева этого процесса
	PROPVARIANT pv{};
	pv.vt = VT_BLOB;
	pv.blob.cbSize = sizeof params;
	pv.blob.pBlobData = reinterpret_cast<BYTE*>(&params);
	auto* handler = new Handler;
	Operation* op = nullptr;
	HRESULT r = activate(L"VAD\\Process_Loopback", kIidClient, &pv, handler, &op);
	HRESULT result = E_FAIL;
	IUnknown* unknown = nullptr;
	if (SUCCEEDED(r) && WaitForSingleObject(handler->done, 5000) == WAIT_OBJECT_0)
		r = op->GetActivateResult(&result, &unknown);
	if (op)
		op->Release();
	handler->Release();
	if (FAILED(r) || FAILED(result) || !unknown)
		return false;
	r = unknown->QueryInterface(kIidClient, reinterpret_cast<void**>(&d->client));
	unknown->Release();
	if (FAILED(r))
		return false;
	d->fmt = static_cast<WAVEFORMATEX*>(CoTaskMemAlloc(sizeof(WAVEFORMATEX)));
	*d->fmt = {WAVE_FORMAT_PCM, 2, 48000, 48000 * 4, 4, 16, 0};
	d->channels = 2;
	d->bits = 16;
	d->srcRate = m_rate = 48000;
	// EVENTCALLBACK | AUTOCONVERTPCM | SRC_DEFAULT_QUALITY
	r = d->client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK | 0x00040000 | 0x80000000 | 0x08000000, 2'000'000, 0, d->fmt, nullptr);
	d->event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	return SUCCEEDED(r) && SUCCEEDED(d->client->SetEventHandle(d->event)) &&
		   SUCCEEDED(d->client->GetService(kIidCapture, reinterpret_cast<void**>(&d->cap))) && SUCCEEDED(d->client->Start());
}

bool Loopback::open(QString* error)
{
	close();
	CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	if (openApps())
	{
		m_name = QStringLiteral("звук программ");
		return true;
	}
	close();
	d = std::make_unique<Impl>();
	auto fail = [&](const char* what, HRESULT r) {
		if (error)
			*error = QStringLiteral("%1: 0x%2").arg(QString::fromLatin1(what)).arg(quint32(r), 8, 16, QLatin1Char('0'));
		close();
		return false;
	};
	HRESULT r = CoCreateInstance(kClsidEnumerator, nullptr, CLSCTX_ALL, kIidEnumerator, reinterpret_cast<void**>(&d->en));
	if (FAILED(r))
		return fail("нет перечисления устройств", r);
	r = d->en->GetDefaultAudioEndpoint(eRender, eConsole, &d->dev);
	if (FAILED(r))
		return fail("нет устройства воспроизведения", r);
	LPWSTR id = nullptr;
	if (SUCCEEDED(d->dev->GetId(&id)))
	{
		d->id = QString::fromWCharArray(id);
		CoTaskMemFree(id);
	}
	m_name.clear();
	IPropertyStore* props = nullptr;
	if (SUCCEEDED(d->dev->OpenPropertyStore(STGM_READ, &props)))
	{
		PROPVARIANT v;
		PropVariantInit(&v);
		if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR)
			m_name = QString::fromWCharArray(v.pwszVal);
		PropVariantClear(&v);
		props->Release();
	}
	r = d->dev->Activate(kIidClient, CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&d->client));
	if (FAILED(r))
		return fail("не открылось устройство", r);
	r = d->client->GetMixFormat(&d->fmt);
	if (FAILED(r))
		return fail("нет формата", r);
	d->channels = d->fmt->nChannels;
	d->bits = d->fmt->wBitsPerSample;
	d->srcRate = int(d->fmt->nSamplesPerSec);
	d->isFloat = d->fmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
	if (d->fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE)
	{
		const auto* ex = reinterpret_cast<WAVEFORMATEXTENSIBLE*>(d->fmt);
		d->isFloat = ex->SubFormat.Data1 == 3; // KSDATAFORMAT_SUBTYPE_IEEE_FLOAT
	}
	m_rate = d->srcRate == 44100 ? 44100 : 48000; // остальные частоты пересчитываются в 48000
	r = d->client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, 2'000'000, 0, d->fmt, nullptr); // буфер 200 мс
	if (FAILED(r))
		return fail("не запустился захват звука", r);
	r = d->client->GetService(kIidCapture, reinterpret_cast<void**>(&d->cap));
	if (FAILED(r))
		return fail("нет службы захвата", r);
	r = d->client->Start();
	if (FAILED(r))
		return fail("пуск", r);
	return true;
}

static float sampleAt(const BYTE* p, int bytes, bool isFloat)
{
	if (isFloat && bytes == 4)
		return *reinterpret_cast<const float*>(p);
	if (bytes == 2)
		return *reinterpret_cast<const qint16*>(p) / 32768.0f;
	if (bytes == 3)
		return ((qint32(p[0]) << 8 | qint32(p[1]) << 16 | qint32(p[2]) << 24) >> 8) / 8388608.0f;
	if (bytes == 4)
		return *reinterpret_cast<const qint32*>(p) / 2147483648.0f;
	return 0.0f;
}

bool Loopback::stale()
{
	if (!d || d->lost)
		return true;
	if (d->apps)
		return false; // не привязан к устройству
	IMMDevice* now = nullptr;
	if (FAILED(d->en->GetDefaultAudioEndpoint(eRender, eConsole, &now)))
		return true;
	LPWSTR id = nullptr;
	const bool other = SUCCEEDED(now->GetId(&id)) && QString::fromWCharArray(id) != d->id;
	CoTaskMemFree(id);
	now->Release();
	return other;
}

QByteArray Loopback::drain()
{
	QByteArray out;
	if (!d || !d->cap)
		return out;
	const int bytes = d->bits / 8, frameBytes = d->fmt->nBlockAlign;
	std::vector<float> in; // пары L, R
	for (;;)
	{
		UINT32 n = 0;
		if (FAILED(d->cap->GetNextPacketSize(&n)))
			d->lost = true;
		if (d->lost || n == 0)
			break;
		BYTE* data = nullptr;
		DWORD flags = 0;
		if (FAILED(d->cap->GetBuffer(&data, &n, &flags, nullptr, nullptr)))
			break;
		for (UINT32 i = 0; i < n; ++i)
		{
			float l = 0, rr = 0;
			if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT))
			{
				const BYTE* f = data + size_t(i) * frameBytes;
				l = sampleAt(f, bytes, d->isFloat);
				rr = d->channels > 1 ? sampleAt(f + bytes, bytes, d->isFloat) : l;
			}
			in.push_back(l);
			in.push_back(rr);
		}
		d->cap->ReleaseBuffer(n);
	}
	if (in.empty())
		return out;
	auto put = [&](float l, float rr) {
		auto cv = [](float v) { return qint16(std::lround(std::fmax(-1.0f, std::fmin(1.0f, v)) * 32767.0f)); };
		const qint16 s[2] = {cv(l), cv(rr)};
		out.append(reinterpret_cast<const char*>(s), 4);
	};
	if (d->srcRate == m_rate)
	{
		for (size_t i = 0; i + 1 < in.size(); i += 2)
			put(in[i], in[i + 1]);
		return out;
	}
	// другая частота (96000, 32000…): линейная интерполяция в 48000
	const double step = double(d->srcRate) / m_rate;
	const size_t frames = in.size() / 2;
	while (d->pos + 1 < double(frames))
	{
		const size_t i = size_t(d->pos);
		const float t = float(d->pos - double(i));
		put(in[i * 2] * (1 - t) + in[(i + 1) * 2] * t, in[i * 2 + 1] * (1 - t) + in[(i + 1) * 2 + 1] * t);
		d->pos += step;
	}
	d->pos -= double(frames);
	if (d->pos < 0)
		d->pos = 0;
	return out;
}

// ---- колонки ПК ----

namespace
{
QMutex pcLock;
int pcUsers = 0;

// регулятор устройства: по id или по умолчанию (id пуст); found - какое открылось
IAudioEndpointVolume* volumeOf(const QString& id, QString* found = nullptr)
{
	CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	IMMDeviceEnumerator* en = nullptr;
	if (FAILED(CoCreateInstance(kClsidEnumerator, nullptr, CLSCTX_ALL, kIidEnumerator, reinterpret_cast<void**>(&en))))
		return nullptr;
	IMMDevice* dev = nullptr;
	const HRESULT r = id.isEmpty() ? en->GetDefaultAudioEndpoint(eRender, eConsole, &dev)
								   : en->GetDevice(reinterpret_cast<LPCWSTR>(id.utf16()), &dev);
	IAudioEndpointVolume* volume = nullptr;
	if (SUCCEEDED(r))
	{
		LPWSTR got = nullptr;
		if (found && SUCCEEDED(dev->GetId(&got)))
		{
			*found = QString::fromWCharArray(got);
			CoTaskMemFree(got);
		}
		dev->Activate(kIidVolume, CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&volume));
		dev->Release();
	}
	en->Release();
	return volume;
}

// flag: «было ли без звука» и id устройства
void restoreLocked(const QString& flag)
{
	QFile f(flag);
	if (!f.open(QIODevice::ReadOnly))
		return;
	const QStringList saved = QString::fromUtf8(f.readAll()).split('\n');
	f.close();
	if (auto* v = volumeOf(saved.value(1).trimmed()))
	{
		v->SetMute(saved.value(0).trimmed() == "1", nullptr);
		v->Release();
	}
	QFile::remove(flag);
}

void muteLocked(const QString& flag)
{
	QString id;
	IAudioEndpointVolume* v = volumeOf({}, &id);
	if (!v)
		return;
	QFile f(flag);
	if (f.open(QIODevice::ReadOnly))
	{
		const QString saved = QString::fromUtf8(f.readAll()).section('\n', 1).trimmed();
		f.close();
		if (!saved.isEmpty() && saved != id)
			restoreLocked(flag); // вывод переключили: прежнему устройству вернуть его состояние
	}
	BOOL muted = FALSE;
	v->GetMute(&muted);
	if (!f.exists() && f.open(QIODevice::WriteOnly))
	{
		f.write((QString::number(muted ? 1 : 0) + '\n' + id).toUtf8());
		f.close();
	}
	if (!muted)
		v->SetMute(TRUE, nullptr);
	v->Release();
}
}

void mutePc(const QString& flag)
{
	QMutexLocker l(&pcLock);
	++pcUsers;
	muteLocked(flag);
}

void keepPcMuted(const QString& flag)
{
	QMutexLocker l(&pcLock);
	muteLocked(flag);
}

void unmutePc(const QString& flag)
{
	QMutexLocker l(&pcLock);
	if (pcUsers > 0 && --pcUsers == 0)
		restoreLocked(flag);
}

void restorePc(const QString& flag)
{
	QMutexLocker l(&pcLock);
	restoreLocked(flag);
}

float pcGain(bool muting)
{
	IAudioEndpointVolume* v = volumeOf({});
	if (!v)
		return 1.0f;
	BOOL muted = FALSE;
	float db = 0;
	v->GetMute(&muted);
	v->GetMasterVolumeLevel(&db);
	v->Release();
	return muted && !muting ? 0.0f : std::pow(10.0f, db / 20.0f);
}

}
