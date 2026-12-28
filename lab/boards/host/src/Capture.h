// Захват экрана (монитор, область, окно), курсор и перевод BGRA -> NV12 с уменьшением.
// Захват: DXGI Desktop Duplication (кадр за 3-5 мс и знает, что картинка не менялась); если он недоступен (удалённый рабочий стол,
// экран блокировки, старый драйвер) - GDI (BitBlt с CAPTUREBLT, на слабых видеокартах до 30 мс на кадр).
#pragma once

#include <QByteArray>
#include <QString>
#include <QVector>
#include <memory>
#include <vector>

#include <windows.h>

namespace Capture
{

struct Monitor { int x, y, w, h; bool primary; };
QVector<Monitor> monitors(); // основной первым; реальные пиксели (процесс DPI-aware)
void makeDpiAware();

struct Source
{
	enum Mode { MonitorMode, AreaMode, WindowMode } mode = MonitorMode;
	int monitor = 0, x = 0, y = 0, w = 1280, h = 720;
	QString window;		// заголовок окна (запасной поиск, если окно пересоздано)
	quintptr hwnd = 0;	// выбранное окно
	bool cursor = true;
};
Source loadSource(const QString& file); // %APPDATA%\CaspianScreen\source.json (тот же формат, что у Python-версии)
bool saveSource(const QString& file, const Source& s);

struct Rect { int x = 0, y = 0, w = 0, h = 0; };
// прямоугольник источника в пикселях виртуального экрана; окно не нашлось — основной монитор
Rect sourceRect(const Source& s);
// окно источника (режим «окно»): по дескриптору, иначе по заголовку; nullptr — нет или свёрнуто
HWND sourceWindow(const Source& s);
// видимая рамка окна без невидимых полей Windows 10/11
Rect windowRect(HWND h);
// область экрана, которой соответствует весь кадр (для касаний с доски): в режиме окна - с учётом полей вокруг окна
// (может выходить за экран), иначе sourceRect
Rect sourceInputRect(const Source& s);

// окна, которые можно показать (как список «Окна» в Discord): видимые, с заголовком, не свёрнутые, не свои
struct WindowInfo { HWND hwnd; QString title, exe; Rect rect; bool minimized = false, otherDesktop = false; };
QVector<WindowInfo> shareableWindows();
// миниатюра шириной до maxW в формате BMP (24 бита); пусто — не получилось
QByteArray monitorThumb(const Monitor& m, int maxW);
QByteArray windowThumb(HWND h, int maxW);

class Grabber
{
public:
	Grabber();
	~Grabber();
	Grabber(const Grabber&) = delete;
	Grabber& operator=(const Grabber&) = delete;
	// снимает прямоугольник r; true — кадр лежит в bgra()
	bool grab(const Rect& r, bool cursor);
	// снимает одно окно, даже перекрытое другими (PrintWindow, PW_RENDERFULLCONTENT), вписанным в кадр размером
	// с его монитор (размер кадра не меняется); свёрнутое или закрытое - последний кадр
	bool grabWindow(HWND h, bool cursor);
	const uchar* bgra() const { return m_bits; }
	int width() const { return m_w; }
	int height() const { return m_h; }
	// картинка (и курсор) с прошлого grab не изменились: кодировать заново незачем
	bool changed() const { return m_changed; }
	bool usesDxgi() const;

	struct Dx; // DXGI-состояние, внутреннее

private:
	void ensure(int w, int h);
	bool grabDxgi(const Rect& r, bool& fresh);
	HDC m_screen = nullptr, m_mem = nullptr;
	HBITMAP m_bmp = nullptr, m_old = nullptr;
	uchar* m_bits = nullptr;
	int m_w = 0, m_h = 0;
	bool m_changed = true;
	std::unique_ptr<Dx> m_dx;
	qint64 m_dxRetryAt = 0;
	bool m_dxOff = false;
	qint64 m_lastCursor = -1;
	std::vector<uchar> m_prev; // прошлый кадр окна: PrintWindow не говорит, менялась ли картинка
	HDC m_winDc = nullptr;
	HBITMAP m_winBmp = nullptr, m_winOld = nullptr;
	uchar* m_winBits = nullptr;
	int m_winW = 0, m_winH = 0;
	HWND m_canvasFor = nullptr; // окно, для которого выбран размер кадра
	int m_canvasW = 0, m_canvasH = 0;
	int m_lastW = 0, m_lastH = 0, m_lastX = 0, m_lastY = 0;
};

// BGRA (srcW x srcH) -> NV12 (dstW x dstH, чётные); ближайшая точка при уменьшении
void toNv12(const uchar* bgra, int srcW, int srcH, int dstW, int dstH, uchar* nv12);

}
