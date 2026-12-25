// Управление ПК с доски (PROTOCOL §7): события с координатами 0..1 -> SendInput. Повторяет pc/inputctl.py.
// Отправка внедряется: в проверках вместо SendInput стоит счётчик, и настоящая мышь не двигается.
#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QMutex>

#include <functional>
#include <vector>

#include <windows.h>

namespace Input
{

constexpr int MaxText = 200, MaxScroll = 1200, MaxEvents = 500;

struct Rect { double x = 0, y = 0, w = 0, h = 0; };

class Controller
{
public:
	using Sender = std::function<int(const std::vector<INPUT>&)>; // сколько записей принято; 0 - отказ (UAC, защищённый стол)
	using Screen = std::function<Rect()>;                           // виртуальный экран Windows

	explicit Controller(Sender send = {}, Screen screen = {});
	bool open(const Rect& area);   // false - область негодная
	void close();                  // отпускает всё зажатое и закрывает сеанс
	int apply(const QJsonArray& events); // сколько событий применено; мусор отбрасывается
	int dropped() const { return m_dropped; }
	int applied() const { return m_applied; }
	static bool forbidden(const QStringList& keys); // Ctrl+Alt+Del, Win+L

private:
	struct Built
	{
		std::vector<INPUT> recs;
		char action = 0; // 'D' кнопку зажали, 'U' отпустили, 'd' клавишу зажали, 'u' отпустили
		QString what;
	};
	bool build(const QJsonObject& ev, Built& out);
	bool position(const QJsonObject& ev, LONG& ax, LONG& ay) const;
	void releaseAll();

	QMutex m_m;
	Sender m_send;
	Screen m_screen;
	bool m_open = false;
	Rect m_rect;
	QStringList m_btns, m_keys; // зажатые, в порядке нажатия
	int m_dropped = 0, m_applied = 0;
};

}
