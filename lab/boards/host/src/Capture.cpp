#include "Capture.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <thread>
#include <chrono>
#include <d3d11.h>
#include <dwmapi.h>
#include <shobjidl.h>
#include <dxgi1_2.h>

#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002 // окна с DirectComposition (браузеры, Office) - иначе чёрный кадр
#endif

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
	s.hwnd = quintptr(o.value("hwnd").toString().toULongLong());
	s.cursor = o.value("cursor").toBool(true);
	return s;
}

bool saveSource(const QString& file, const Source& s)
{
	QJsonObject o{{"mode", s.mode == Source::AreaMode ? "area" : s.mode == Source::WindowMode ? "window" : "monitor"},
				  {"monitor", s.monitor}, {"x", s.x}, {"y", s.y}, {"w", s.w}, {"h", s.h}, {"window", s.window},
				  {"hwnd", QString::number(qulonglong(s.hwnd))}, {"cursor", s.cursor}};
	QFile f(file + ".tmp");
	if (!f.open(QIODevice::WriteOnly) || f.write(QJsonDocument(o).toJson()) < 0)
		return false;
	f.close();
	// подмена одним шагом: поток видео читает файл на каждом кадре и не должен застать его наполовину записанным
	return MoveFileExW(reinterpret_cast<LPCWSTR>((file + ".tmp").utf16()), reinterpret_cast<LPCWSTR>(file.utf16()), MOVEFILE_REPLACE_EXISTING) != 0;
}

Rect windowRect(HWND h)
{
	RECT r{};
	// DWMWA_EXTENDED_FRAME_BOUNDS: без невидимых полей для растягивания (иначе по краям картинки - полосы рабочего стола)
	if (FAILED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof r)) || r.right <= r.left)
		GetWindowRect(h, &r);
	return {int(r.left), int(r.top), int(r.right - r.left), int(r.bottom - r.top)};
}

HWND sourceWindow(const Source& s)
{
	if (s.mode != Source::WindowMode)
		return nullptr;
	HWND h = reinterpret_cast<HWND>(s.hwnd);
	if (!h || !IsWindow(h))
		h = s.window.isEmpty() ? nullptr : FindWindowW(nullptr, reinterpret_cast<LPCWSTR>(s.window.utf16()));
	return h && IsWindow(h) ? h : nullptr;
}

Rect sourceRect(const Source& s)
{
	const auto ms = monitors();
	const Monitor m = ms[std::clamp(s.monitor, 0, int(ms.size()) - 1)];
	if (s.mode == Source::AreaMode)
		return {m.x + s.x, m.y + s.y, s.w & ~1, s.h & ~1};
	if (s.mode == Source::WindowMode)
	{
		if (HWND h = sourceWindow(s); h && !IsIconic(h))
		{
			const Rect r = windowRect(h);
			if (r.w > 1 && r.h > 1)
				return {r.x, r.y, r.w & ~1, r.h & ~1};
		}
		return {ms[0].x, ms[0].y, ms[0].w & ~1, ms[0].h & ~1};
	}
	return {m.x, m.y, m.w & ~1, m.h & ~1};
}

Rect sourceInputRect(const Source& s)
{
	HWND h = sourceWindow(s);
	if (!h || IsIconic(h))
		return sourceRect(s);
	// та же раскладка, что в Grabber::grabWindow
	MONITORINFO mi{sizeof mi};
	if (!GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTOPRIMARY), &mi))
		return sourceRect(s);
	const int canvasW = int(mi.rcMonitor.right - mi.rcMonitor.left) & ~1, canvasH = int(mi.rcMonitor.bottom - mi.rcMonitor.top) & ~1;
	const Rect f = windowRect(h);
	if (f.w < 2 || f.h < 2)
		return sourceRect(s);
	const double scale = std::min({double(canvasW) / f.w, double(canvasH) / f.h, 2.0});
	const double dx = (canvasW - int(f.w * scale)) / 2, dy = (canvasH - int(f.h * scale)) / 2;
	return {int(f.x - dx / scale), int(f.y - dy / scale), int(canvasW / scale), int(canvasH / scale)};
}

// ---- список окон и миниатюры ----

namespace
{
// DIB-картинка BGRA сверху вниз со своим DC
struct Dib
{
	HDC dc = nullptr;
	HBITMAP bmp = nullptr, old = nullptr;
	uchar* bits = nullptr;
	int w = 0, h = 0;
	Dib(int width, int height)
	{
		HDC screen = GetDC(nullptr);
		dc = CreateCompatibleDC(screen);
		BITMAPINFO bi{};
		bi.bmiHeader.biSize = sizeof bi.bmiHeader;
		bi.bmiHeader.biWidth = width;
		bi.bmiHeader.biHeight = -height;
		bi.bmiHeader.biPlanes = 1;
		bi.bmiHeader.biBitCount = 32;
		bi.bmiHeader.biCompression = BI_RGB;
		void* p = nullptr;
		bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &p, nullptr, 0);
		ReleaseDC(nullptr, screen);
		if (bmp)
		{
			old = static_cast<HBITMAP>(SelectObject(dc, bmp));
			bits = static_cast<uchar*>(p);
			w = width;
			h = height;
		}
	}
	~Dib()
	{
		if (old)
			SelectObject(dc, old);
		if (bmp)
			DeleteObject(bmp);
		if (dc)
			DeleteDC(dc);
	}
	Dib(const Dib&) = delete;
	Dib& operator=(const Dib&) = delete;
};

// BGRA (часть sx,sy,sw,sh картинки шириной stride точек) -> BMP 24 бита, не шире maxW
QByteArray toBmp(const uchar* bgra, int stride, int sx, int sy, int sw, int sh, int maxW)
{
	if (sw < 2 || sh < 2)
		return {};
	const int tw = std::min(maxW, sw), th = std::max(1, int(qint64(sh) * tw / sw));
	const int row = (tw * 3 + 3) & ~3;
	QByteArray out(54 + row * th, '\0');
	auto put32 = [&](int at, quint32 v) { memcpy(out.data() + at, &v, 4); };
	auto put16 = [&](int at, quint16 v) { memcpy(out.data() + at, &v, 2); };
	out[0] = 'B';
	out[1] = 'M';
	put32(2, quint32(out.size()));
	put32(10, 54);
	put32(14, 40);
	put32(18, quint32(tw));
	put32(22, quint32(th)); // снизу вверх
	put16(26, 1);
	put16(28, 24);
	put32(34, quint32(row * th));
	for (int y = 0; y < th; ++y)
	{
		const uchar* src = bgra + (size_t(sy + qint64(y) * sh / th) * stride + sx) * 4;
		uchar* dst = reinterpret_cast<uchar*>(out.data()) + 54 + size_t(th - 1 - y) * row;
		for (int x = 0; x < tw; ++x)
		{
			const uchar* p = src + size_t(qint64(x) * sw / tw) * 4;
			dst[x * 3] = p[0];
			dst[x * 3 + 1] = p[1];
			dst[x * 3 + 2] = p[2];
		}
	}
	return out;
}

QString exeName(HWND h)
{
	DWORD pid = 0;
	GetWindowThreadProcessId(h, &pid);
	QString name;
	if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid))
	{
		wchar_t path[MAX_PATH];
		DWORD n = MAX_PATH;
		if (QueryFullProcessImageNameW(p, 0, path, &n))
			name = QString::fromWCharArray(path, int(n)).section('\\', -1);
		CloseHandle(p);
	}
	return name;
}
}

QVector<WindowInfo> shareableWindows()
{
	struct Ctx
	{
		QVector<WindowInfo> out;
		IVirtualDesktopManager* desktops = nullptr;
	} ctx;
	// окно, скрытое оболочкой (DWM_CLOAKED_SHELL), - на другом виртуальном рабочем столе или спящее приложение UWP;
	// у спящего рабочего стола нет
	const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	CoCreateInstance(CLSID_VirtualDesktopManager, nullptr, CLSCTX_ALL, IID_IVirtualDesktopManager, reinterpret_cast<void**>(&ctx.desktops));
	EnumWindows(
		[](HWND h, LPARAM lp) -> BOOL {
			auto& ctx = *reinterpret_cast<Ctx*>(lp);
			if (!IsWindowVisible(h) || GetWindow(h, GW_OWNER))
				return TRUE;
			if (GetWindowLongW(h, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)
				return TRUE;
			// скрытые DWM: окна других виртуальных рабочих столов (DWM_CLOAKED_SHELL) показываем,
			// приостановленные и служебные окна приложений UWP (DWM_CLOAKED_APP, унаследованное) - нет
			DWORD cloaked = 0;
			if (FAILED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof cloaked)))
				cloaked = 0;
			if (cloaked != 0 && cloaked != 2 /* DWM_CLOAKED_SHELL */)
				return TRUE;
			if (cloaked == 2)
			{
				GUID desk{};
				if (!ctx.desktops || FAILED(ctx.desktops->GetWindowDesktopId(h, &desk)) || desk == GUID{})
					return TRUE;
			}
			DWORD pid = 0;
			GetWindowThreadProcessId(h, &pid);
			if (pid == GetCurrentProcessId())
				return TRUE;
			wchar_t cls[64];
			GetClassNameW(h, cls, 64);
			const QString c = QString::fromWCharArray(cls);
			// внутреннее окно приложения UWP (показывается его рамка ApplicationFrameWindow) и панель ввода Windows
			if (c == "Progman" || c == "WorkerW" || c == "Shell_TrayWnd" || c == "Shell_SecondaryTrayWnd" || c == "Windows.UI.Core.CoreWindow")
				return TRUE;
			if (exeName(h).compare("TextInputHost.exe", Qt::CaseInsensitive) == 0)
				return TRUE;
			wchar_t title[256];
			const int n = GetWindowTextW(h, title, 256);
			if (n <= 0)
				return TRUE;
			const bool minimized = IsIconic(h);
			Rect r = windowRect(h);
			if (minimized)
			{
				// у свёрнутого окна рамка - заглушка у края экрана; размер - каким окно развернётся
				WINDOWPLACEMENT wp{sizeof wp};
				if (GetWindowPlacement(h, &wp))
					r = {int(wp.rcNormalPosition.left), int(wp.rcNormalPosition.top), int(wp.rcNormalPosition.right - wp.rcNormalPosition.left),
						 int(wp.rcNormalPosition.bottom - wp.rcNormalPosition.top)};
			}
			if (r.w < 120 || r.h < 80)
				return TRUE;
			ctx.out.append({h, QString::fromWCharArray(title, n), exeName(h), r, minimized, cloaked == 2});
			return TRUE;
		},
		reinterpret_cast<LPARAM>(&ctx));
	if (ctx.desktops)
		ctx.desktops->Release();
	if (SUCCEEDED(com))
		CoUninitialize();
	return ctx.out;
}

QByteArray monitorThumb(const Monitor& m, int maxW)
{
	Dib d(m.w, m.h);
	if (!d.bits)
		return {};
	HDC screen = GetDC(nullptr);
	const bool ok = BitBlt(d.dc, 0, 0, m.w, m.h, screen, m.x, m.y, SRCCOPY | CAPTUREBLT);
	ReleaseDC(nullptr, screen);
	return ok ? toBmp(d.bits, d.w, 0, 0, d.w, d.h, maxW) : QByteArray();
}

QByteArray windowThumb(HWND h, int maxW)
{
	if (IsIconic(h))
		return {}; // свёрнутое окно не рисуется: в окне выбора - значок вместо картинки
	RECT wr{};
	if (!GetWindowRect(h, &wr) || wr.right - wr.left < 2 || wr.bottom - wr.top < 2)
		return {};
	Dib d(wr.right - wr.left, wr.bottom - wr.top);
	if (!d.bits || !PrintWindow(h, d.dc, PW_RENDERFULLCONTENT))
		return {};
	const Rect f = windowRect(h);
	const int sx = std::clamp(f.x - int(wr.left), 0, d.w - 1), sy = std::clamp(f.y - int(wr.top), 0, d.h - 1);
	return toBmp(d.bits, d.w, sx, sy, std::min(f.w, d.w - sx), std::min(f.h, d.h - sy), maxW);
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
	if (m_winOld)
		SelectObject(m_winDc, m_winOld);
	if (m_winBmp)
		DeleteObject(m_winBmp);
	if (m_winDc)
		DeleteDC(m_winDc);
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

bool Grabber::grabWindow(HWND h, bool cursor)
{
	// Кадр всегда одного размера - монитор, на котором окно выбрали; окно вписано в него с чёрными полями.
	// Иначе каждое изменение размера окна (развернуть, свернуть, анимация сворачивания) открывало бы новый кодер,
	// а у учеников растягивался бы на весь экран промежуточный кадр 146×64.
	if (h != m_canvasFor || m_canvasW == 0)
	{
		MONITORINFO mi{sizeof mi};
		const bool known = h && GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTOPRIMARY), &mi);
		m_canvasW = known ? int(mi.rcMonitor.right - mi.rcMonitor.left) & ~1 : 1920;
		m_canvasH = known ? int(mi.rcMonitor.bottom - mi.rcMonitor.top) & ~1 : 1080;
		m_canvasFor = h;
		m_prev.clear();
	}
	const auto keepLast = [this]() {
		// закрыто, свёрнуто или в промежуточном размере: остаётся последний кадр (весь экран не показываем)
		if (!m_bmp || m_w != m_canvasW || m_h != m_canvasH)
		{
			ensure(m_canvasW, m_canvasH);
			if (!m_bits)
				return false;
			memset(m_bits, 0, size_t(m_w) * m_h * 4);
			m_prev.clear();
			m_changed = true;
			return true;
		}
		m_changed = false;
		return true;
	};
	if (!h || !IsWindow(h) || IsIconic(h) || !IsWindowVisible(h))
		return keepLast();
	RECT wr{};
	if (!GetWindowRect(h, &wr) || wr.left <= -30000 || wr.top <= -30000)
		return keepLast();
	const int ww = wr.right - wr.left, wh = wr.bottom - wr.top;
	const Rect f = windowRect(h);
	if (ww < 2 || wh < 2 || f.w < 200 || f.h < 120)
		return keepLast(); // анимация сворачивания или окно-заглушка
	if (!m_winBmp || ww != m_winW || wh != m_winH)
	{
		if (!m_winDc)
			m_winDc = CreateCompatibleDC(m_screen);
		if (m_winOld)
			SelectObject(m_winDc, m_winOld);
		if (m_winBmp)
			DeleteObject(m_winBmp);
		BITMAPINFO bi{};
		bi.bmiHeader.biSize = sizeof bi.bmiHeader;
		bi.bmiHeader.biWidth = ww;
		bi.bmiHeader.biHeight = -wh;
		bi.bmiHeader.biPlanes = 1;
		bi.bmiHeader.biBitCount = 32;
		bi.bmiHeader.biCompression = BI_RGB;
		void* bits = nullptr;
		m_winBmp = CreateDIBSection(m_screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
		if (!m_winBmp)
		{
			m_winOld = nullptr;
			m_winW = m_winH = 0;
			return false;
		}
		m_winOld = static_cast<HBITMAP>(SelectObject(m_winDc, m_winBmp));
		m_winBits = static_cast<uchar*>(bits);
		m_winW = ww;
		m_winH = wh;
	}
	if (!PrintWindow(h, m_winDc, PW_RENDERFULLCONTENT))
		return keepLast();
	// видимая рамка внутри прямоугольника окна (без невидимых полей)
	const int sx = std::clamp(f.x - int(wr.left), 0, ww - 2), sy = std::clamp(f.y - int(wr.top), 0, wh - 2);
	const int cw = std::min(f.w, ww - sx), ch = std::min(f.h, wh - sy);
	if (cw < 2 || ch < 2)
		return keepLast();
	ensure(m_canvasW, m_canvasH);
	if (!m_bmp)
		return false;
	// вписать в кадр: уменьшить, если не помещается; маленькое окно не растягивать больше чем вдвое
	const double scale = std::min({double(m_canvasW) / cw, double(m_canvasH) / ch, 2.0});
	const int dw = std::max(2, int(cw * scale)), dh = std::max(2, int(ch * scale));
	const int dx = (m_canvasW - dw) / 2, dy = (m_canvasH - dh) / 2;
	PatBlt(m_mem, 0, 0, m_canvasW, m_canvasH, BLACKNESS);
	if (dw == cw && dh == ch)
		BitBlt(m_mem, dx, dy, cw, ch, m_winDc, sx, sy, SRCCOPY);
	else
	{
		SetStretchBltMode(m_mem, HALFTONE);
		SetBrushOrgEx(m_mem, 0, 0, nullptr);
		StretchBlt(m_mem, dx, dy, dw, dh, m_winDc, sx, sy, cw, ch, SRCCOPY);
	}
	CURSORINFO ci{sizeof ci};
	if (cursor && GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING) && ci.ptScreenPos.x >= f.x && ci.ptScreenPos.y >= f.y &&
		ci.ptScreenPos.x < f.x + cw && ci.ptScreenPos.y < f.y + ch && WindowFromPoint(ci.ptScreenPos) &&
		GetAncestor(WindowFromPoint(ci.ptScreenPos), GA_ROOT) == h)
	{
		ICONINFO ii{};
		if (GetIconInfo(ci.hCursor, &ii))
		{
			DrawIconEx(m_mem, dx + int((ci.ptScreenPos.x - f.x) * scale) - int(ii.xHotspot), dy + int((ci.ptScreenPos.y - f.y) * scale) - int(ii.yHotspot),
					   ci.hCursor, 0, 0, 0, nullptr, DI_NORMAL);
			if (ii.hbmMask)
				DeleteObject(ii.hbmMask);
			if (ii.hbmColor)
				DeleteObject(ii.hbmColor);
		}
	}
	GdiFlush();
	// PrintWindow не знает, менялось ли окно: сравниваем с прошлым кадром (1080p - около миллисекунды)
	const size_t n = size_t(m_canvasW) * m_canvasH * 4;
	m_changed = m_prev.size() != n || memcmp(m_prev.data(), m_bits, n) != 0;
	if (m_changed)
		m_prev.assign(m_bits, m_bits + n);
	m_lastX = f.x;
	m_lastY = f.y;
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
