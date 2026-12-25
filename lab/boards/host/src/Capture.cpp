#include "Capture.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <thread>
#include <chrono>
#include <d3d11.h>
#include <dxgi1_2.h>

namespace Capture
{

void makeDpiAware()
{
	// реальные пиксели, а не масштабированные Windows: иначе размеры мониторов и областей не совпадут с источником
	using Fn = BOOL(WINAPI*)(HANDLE);
	if (auto f = reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext")))
		f(reinterpret_cast<HANDLE>(-4)); // PER_MONITOR_AWARE_V2
	else
		SetProcessDPIAware();
}

QVector<Monitor> monitors()
{
	QVector<Monitor> out;
	EnumDisplayMonitors(
		nullptr, nullptr,
		[](HMONITOR h, HDC, LPRECT, LPARAM lp) -> BOOL {
			MONITORINFO mi{sizeof mi};
			GetMonitorInfoW(h, &mi);
			auto* v = reinterpret_cast<QVector<Monitor>*>(lp);
			v->append({mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top,
					   (mi.dwFlags & MONITORINFOF_PRIMARY) != 0});
			return TRUE;
		},
		reinterpret_cast<LPARAM>(&out));
	std::stable_sort(out.begin(), out.end(), [](const Monitor& a, const Monitor& b) { return a.primary && !b.primary; });
	if (out.isEmpty())
		out.append({0, 0, 1920, 1080, true});
	return out;
}

Source loadSource(const QString& file)
{
	Source s;
	QFile f(file);
	if (!f.open(QIODevice::ReadOnly))
		return s;
	const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
	const QString mode = o.value("mode").toString("monitor");
	s.mode = mode == "area" ? Source::AreaMode : mode == "window" ? Source::WindowMode : Source::MonitorMode;
	s.monitor = o.value("monitor").toInt(0);
	s.x = o.value("x").toInt(0);
	s.y = o.value("y").toInt(0);
	s.w = o.value("w").toInt(1280);
	s.h = o.value("h").toInt(720);
	s.window = o.value("window").toString();
	s.cursor = o.value("cursor").toBool(true);
	return s;
}

Rect sourceRect(const Source& s)
{
	const auto ms = monitors();
	const Monitor m = ms[std::clamp(s.monitor, 0, int(ms.size()) - 1)];
	if (s.mode == Source::AreaMode)
		return {m.x + s.x, m.y + s.y, s.w & ~1, s.h & ~1};
	if (s.mode == Source::WindowMode)
	{
		if (HWND h = FindWindowW(nullptr, reinterpret_cast<LPCWSTR>(s.window.utf16())))
		{
			RECT r;
			if (GetWindowRect(h, &r) && r.right > r.left && r.bottom > r.top)
				return {r.left, r.top, (r.right - r.left) & ~1, (r.bottom - r.top) & ~1};
		}
		return {ms[0].x, ms[0].y, ms[0].w & ~1, ms[0].h & ~1};
	}
	return {m.x, m.y, m.w & ~1, m.h & ~1};
}


// ---- DXGI Desktop Duplication ----

template <class T> struct Com
{
	T* p = nullptr;
	Com() = default;
	Com(const Com&) = delete;
	Com& operator=(const Com&) = delete;
	~Com() { reset(); }
	void reset() { if (p) { p->Release(); p = nullptr; } }
	T** put() { reset(); return &p; }
	T* operator->() const { return p; }
	explicit operator bool() const { return p != nullptr; }
};

struct Grabber::Dx
{
	Com<ID3D11Device> dev;
	Com<ID3D11DeviceContext> ctx;
	Com<IDXGIOutputDuplication> dup;
	Com<ID3D11Texture2D> stage;
	Rect mon;                // монитор, который дублируется (пиксели виртуального экрана)
	std::vector<uchar> frame; // последний кадр монитора, BGRA, без курсора
	bool haveFrame = false;
};

static qint64 nowMs()
{
	using namespace std::chrono;
	return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

static bool contains(const Rect& outer, const Rect& in)
{
	return in.x >= outer.x && in.y >= outer.y && in.x + in.w <= outer.x + outer.w && in.y + in.h <= outer.y + outer.h;
}

// выход, целиком содержащий r; нужное устройство создаётся на его видеокарте
static bool openDx(Grabber::Dx& d, const Rect& r)
{
	Com<IDXGIFactory1> f;
	if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(f.put()))))
		return false;
	Com<IDXGIAdapter1> ad;
	for (UINT a = 0; f->EnumAdapters1(a, ad.put()) == S_OK; ++a)
	{
		Com<IDXGIOutput> out;
		for (UINT o = 0; ad->EnumOutputs(o, out.put()) == S_OK; ++o)
		{
			DXGI_OUTPUT_DESC od;
			if (FAILED(out->GetDesc(&od)))
				continue;
			const Rect mon{od.DesktopCoordinates.left, od.DesktopCoordinates.top, od.DesktopCoordinates.right - od.DesktopCoordinates.left,
						   od.DesktopCoordinates.bottom - od.DesktopCoordinates.top};
			if (!contains(mon, r) || (od.Rotation != DXGI_MODE_ROTATION_IDENTITY && od.Rotation != DXGI_MODE_ROTATION_UNSPECIFIED))
				continue;
			d.dup.reset();
			d.stage.reset();
			d.ctx.reset();
			d.dev.reset();
			if (FAILED(D3D11CreateDevice(ad.p, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, d.dev.put(), nullptr, d.ctx.put())))
				return false;
			Com<IDXGIOutput1> o1;
			if (FAILED(out->QueryInterface(__uuidof(IDXGIOutput1), reinterpret_cast<void**>(o1.put()))) || FAILED(o1->DuplicateOutput(d.dev.p, d.dup.put())))
				return false;
			d.mon = mon;
			d.frame.assign(size_t(mon.w) * mon.h * 4, 0);
			d.haveFrame = false;
			return true;
		}
	}
	return false;
}

bool Grabber::usesDxgi() const { return m_dx && m_dx->dup; }

// true - в m_dx->frame есть актуальный кадр монитора; fresh - он новее прошлого вызова
bool Grabber::grabDxgi(const Rect& r, bool& fresh)
{
	fresh = false;
	if (m_dxOff)
		return false;
	if (!m_dx || !m_dx->dup || !contains(m_dx->mon, r))
	{
		if (nowMs() < m_dxRetryAt)
			return false;
		if (!m_dx)
			m_dx = std::make_unique<Dx>();
		if (!openDx(*m_dx, r))
		{
			m_dx->dup.reset();
			m_dxRetryAt = nowMs() + 3000; // удалённый стол, экран блокировки, нет драйвера: GDI, а DXGI пробуем снова позже
			return false;
		}
	}
	Dx& d = *m_dx;
	DXGI_OUTDUPL_FRAME_INFO fi{};
	Com<IDXGIResource> res;
	const HRESULT hr = d.dup->AcquireNextFrame(0, &fi, res.put());
	if (hr == DXGI_ERROR_WAIT_TIMEOUT)
		return d.haveFrame; // экран не менялся
	if (FAILED(hr))
	{
		d.dup.reset(); // доступ потерян (смена режима, UAC, блокировка): пересоздадим
		d.haveFrame = false;
		m_dxRetryAt = nowMs() + 500;
		return false;
	}
	bool ok = true;
	if (fi.LastPresentTime.QuadPart != 0 || fi.AccumulatedFrames > 0 || !d.haveFrame)
	{
		Com<ID3D11Texture2D> tex;
		if (FAILED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(tex.put()))))
			ok = false;
		else
		{
			D3D11_TEXTURE2D_DESC td;
			tex->GetDesc(&td);
			if (td.Format != DXGI_FORMAT_B8G8R8A8_UNORM || int(td.Width) != d.mon.w || int(td.Height) != d.mon.h)
			{
				m_dxOff = true; // HDR или нестандартный формат: этот ПК остаётся на GDI
				ok = false;
			}
			else
			{
				if (!d.stage)
				{
					td.Usage = D3D11_USAGE_STAGING;
					td.BindFlags = 0;
					td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
					td.MiscFlags = 0;
					if (FAILED(d.dev->CreateTexture2D(&td, nullptr, d.stage.put())))
						ok = false;
				}
				D3D11_MAPPED_SUBRESOURCE mp{};
				if (ok)
				{
					d.ctx->CopyResource(d.stage.p, tex.p);
					if (FAILED(d.ctx->Map(d.stage.p, 0, D3D11_MAP_READ, 0, &mp)))
						ok = false;
				}
				if (ok)
				{
					const size_t row = size_t(d.mon.w) * 4;
					for (int y = 0; y < d.mon.h; ++y)
						memcpy(d.frame.data() + size_t(y) * row, static_cast<const uchar*>(mp.pData) + size_t(y) * mp.RowPitch, row);
					d.ctx->Unmap(d.stage.p, 0);
					d.haveFrame = true;
					fresh = true;
				}
			}
		}
	}
	d.dup->ReleaseFrame();
	return ok && d.haveFrame;
}

Grabber::Grabber()
{
	m_dxOff = qEnvironmentVariableIsSet("CASPIAN_NO_DXGI");
	m_screen = GetDC(nullptr);
	m_mem = CreateCompatibleDC(m_screen);
}

Grabber::~Grabber()
{
	m_dx.reset();
	if (m_old)
		SelectObject(m_mem, m_old);
	if (m_bmp)
		DeleteObject(m_bmp);
	DeleteDC(m_mem);
	ReleaseDC(nullptr, m_screen);
}

void Grabber::ensure(int w, int h)
{
	if (m_bmp && w == m_w && h == m_h)
		return;
	if (m_old)
		SelectObject(m_mem, m_old);
	if (m_bmp)
		DeleteObject(m_bmp);
	BITMAPINFO bi{};
	bi.bmiHeader.biSize = sizeof bi.bmiHeader;
	bi.bmiHeader.biWidth = w;
	bi.bmiHeader.biHeight = -h; // сверху вниз
	bi.bmiHeader.biPlanes = 1;
	bi.bmiHeader.biBitCount = 32;
	bi.bmiHeader.biCompression = BI_RGB;
	void* bits = nullptr;
	m_bmp = CreateDIBSection(m_screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
	m_bits = static_cast<uchar*>(bits);
	m_old = static_cast<HBITMAP>(SelectObject(m_mem, m_bmp));
	m_w = w;
	m_h = h;
}

bool Grabber::grab(const Rect& r, bool cursor)
{
	if (r.w < 2 || r.h < 2)
		return false;
	const bool sizeChanged = r.w != m_w || r.h != m_h || r.x != m_lastX || r.y != m_lastY;
	ensure(r.w, r.h);
	m_lastX = r.x;
	m_lastY = r.y;
	if (!m_bmp)
		return false;
	// курсор: положение и вид (дескриптор); не изменился и картинка тоже - кадр можно не обновлять
	CURSORINFO ci{sizeof ci};
	bool showCursor = false;
	qint64 cursorSig = 0;
	if (cursor && GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING))
	{
		showCursor = true;
		cursorSig = (qint64(ci.ptScreenPos.x) & 0xFFFF) | ((qint64(ci.ptScreenPos.y) & 0xFFFF) << 16) | ((qint64(quintptr(ci.hCursor)) & 0xFFFFFFFF) << 32);
	}
	bool fresh = true, dx = false;
	if (grabDxgi(r, fresh))
	{
		dx = true;
		if (!fresh && !sizeChanged && cursorSig == m_lastCursor)
		{
			m_changed = false;
			return true;
		}
		if (fresh || sizeChanged || cursorSig != m_lastCursor)
		{
			// кадр монитора (без курсора) -> вырезка r в буфер кадра
			const Dx& d = *m_dx;
			const size_t src = size_t(d.mon.w) * 4, dst = size_t(r.w) * 4;
			for (int y = 0; y < r.h; ++y)
				memcpy(m_bits + size_t(y) * dst, d.frame.data() + size_t(y + r.y - d.mon.y) * src + size_t(r.x - d.mon.x) * 4, dst);
		}
	}
	else
	{
		static const DWORD rop = qEnvironmentVariableIsSet("CASPIAN_NO_CAPTUREBLT") ? SRCCOPY : (SRCCOPY | CAPTUREBLT);
		if (!BitBlt(m_mem, 0, 0, r.w, r.h, m_screen, r.x, r.y, rop))
			return false;
	}
	(void)dx;
	m_changed = true;
	m_lastCursor = cursorSig;
	if (showCursor)
	{
		ICONINFO ii{};
		if (GetIconInfo(ci.hCursor, &ii))
		{
			DrawIconEx(m_mem, ci.ptScreenPos.x - r.x - int(ii.xHotspot), ci.ptScreenPos.y - r.y - int(ii.yHotspot), ci.hCursor, 0, 0, 0, nullptr, DI_NORMAL);
			if (ii.hbmMask)
				DeleteObject(ii.hbmMask);
			if (ii.hbmColor)
				DeleteObject(ii.hbmColor);
		}
	}
	return true;
}

static void convertRows(const uchar* bgra, int srcW, int srcH, int dstW, int dstH, uchar* nv12, int y0, int y1)
{
	uchar* yPlane = nv12;
	uchar* uv = nv12 + size_t(dstW) * dstH;
	const bool same = srcW == dstW && srcH == dstH;
	for (int y = y0; y < y1; y += 2)
	{
		const int sy0 = same ? y : int(qint64(y) * srcH / dstH);
		const int sy1 = same ? y + 1 : int(qint64(y + 1) * srcH / dstH);
		const uchar* row0 = bgra + size_t(sy0) * srcW * 4;
		const uchar* row1 = bgra + size_t(sy1) * srcW * 4;
		uchar* y0p = yPlane + size_t(y) * dstW;
		uchar* y1p = yPlane + size_t(y + 1) * dstW;
		uchar* uvp = uv + size_t(y / 2) * dstW;
		for (int x = 0; x < dstW; x += 2)
		{
			const int sx0 = same ? x : int(qint64(x) * srcW / dstW);
			const int sx1 = same ? x + 1 : int(qint64(x + 1) * srcW / dstW);
			const uchar* p00 = row0 + sx0 * 4;
			const uchar* p01 = row0 + sx1 * 4;
			const uchar* p10 = row1 + sx0 * 4;
			const uchar* p11 = row1 + sx1 * 4;
			auto Y = [](const uchar* p) { return uchar(((66 * p[2] + 129 * p[1] + 25 * p[0] + 128) >> 8) + 16); };
			y0p[x] = Y(p00);
			y0p[x + 1] = Y(p01);
			y1p[x] = Y(p10);
			y1p[x + 1] = Y(p11);
			const int b = (p00[0] + p01[0] + p10[0] + p11[0]) >> 2;
			const int g = (p00[1] + p01[1] + p10[1] + p11[1]) >> 2;
			const int rr = (p00[2] + p01[2] + p10[2] + p11[2]) >> 2;
			uvp[x] = uchar(((-38 * rr - 74 * g + 112 * b + 128) >> 8) + 128);
			uvp[x + 1] = uchar(((112 * rr - 94 * g - 18 * b + 128) >> 8) + 128);
		}
	}
}

void toNv12(const uchar* bgra, int srcW, int srcH, int dstW, int dstH, uchar* nv12)
{
	// кадр делится по горизонтальным полосам между потоками: 1080p одним потоком — несколько мс лишних
	const int n = std::clamp(int(std::thread::hardware_concurrency()) / 2, 1, 4);
	if (n == 1 || dstH < 240)
	{
		convertRows(bgra, srcW, srcH, dstW, dstH, nv12, 0, dstH);
		return;
	}
	std::vector<std::thread> pool;
	int prev = 0;
	for (int i = 0; i < n; ++i)
	{
		int next = i == n - 1 ? dstH : (dstH * (i + 1) / n) & ~1;
		pool.emplace_back([=] { convertRows(bgra, srcW, srcH, dstW, dstH, nv12, prev, next); });
		prev = next;
	}
	for (auto& t : pool)
		t.join();
}

}
