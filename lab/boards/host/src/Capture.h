// Захват экрана (монитор, область, окно), курсор и перевод BGRA -> NV12 с уменьшением.
// Захват: DXGI Desktop Duplication (кадр за 3-5 мс и знает, что картинка не менялась); если он недоступен (удалённый рабочий стол,
// экран блокировки, старый драйвер) - GDI (BitBlt с CAPTUREBLT, на слабых видеокартах до 30 мс на кадр).
#pragma once

#include <QByteArray>
#include <QString>
#include <QVector>
#include <memory>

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
	QString window;
	bool cursor = true;
};
Source loadSource(const QString& file); // %APPDATA%\CaspianScreen\source.json (тот же формат, что у Python-версии)

struct Rect { int x = 0, y = 0, w = 0, h = 0; };
// прямоугольник источника в пикселях виртуального экрана; окно не нашлось — основной монитор
Rect sourceRect(const Source& s);

class Grabber
{
public:
	Grabber();
	~Grabber();
	Grabber(const Grabber&) = delete;
	Grabber& operator=(const Grabber&) = delete;
	// снимает прямоугольник r; true — кадр лежит в bgra()
	bool grab(const Rect& r, bool cursor);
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
	int m_lastW = 0, m_lastH = 0, m_lastX = 0, m_lastY = 0;
};

// BGRA (srcW x srcH) -> NV12 (dstW x dstH, чётные); ближайшая точка при уменьшении
void toNv12(const uchar* bgra, int srcW, int srcH, int dstW, int dstH, uchar* nv12);

}
