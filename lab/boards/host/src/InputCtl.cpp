#include "InputCtl.h"

#include <QHash>

#include <algorithm>
#include <cmath>

namespace Input
{

namespace
{
INPUT mouse(DWORD flags, LONG x = 0, LONG y = 0, LONG data = 0)
{
	INPUT r{};
	r.type = INPUT_MOUSE;
	r.mi.dx = x;
	r.mi.dy = y;
	r.mi.mouseData = DWORD(data);
	r.mi.dwFlags = flags;
	return r;
}

INPUT key(WORD vk, DWORD flags, WORD scan = 0)
{
	INPUT r{};
	r.type = INPUT_KEYBOARD;
	r.ki.wVk = vk;
	r.ki.wScan = scan;
	r.ki.dwFlags = flags;
	return r;
}

const QHash<QString, WORD>& vkTable()
{
	static const QHash<QString, WORD> t = [] {
		QHash<QString, WORD> h{{"ENTER", 0x0D}, {"ESC", 0x1B}, {"TAB", 0x09}, {"BACK", 0x08}, {"DELETE", 0x2E}, {"SPACE", 0x20},
							   {"LEFT", 0x25}, {"UP", 0x26}, {"RIGHT", 0x27}, {"DOWN", 0x28}, {"HOME", 0x24}, {"END", 0x23},
							   {"PGUP", 0x21}, {"PGDN", 0x22}, {"CTRL", 0x11}, {"ALT", 0x12}, {"SHIFT", 0x10}, {"WIN", 0x5B}};
		for (char c = 'A'; c <= 'Z'; ++c)
			h.insert(QString(QLatin1Char(c)), WORD(c));
		for (char c = '0'; c <= '9'; ++c)
			h.insert(QString(QLatin1Char(c)), WORD(c));
		for (int i = 1; i <= 12; ++i)
			h.insert(QStringLiteral("F%1").arg(i), WORD(0x6F + i));
		return h;
	}();
	return t;
}

bool extended(const QString& n)
{
	static const QStringList e{"LEFT", "UP", "RIGHT", "DOWN", "HOME", "END", "PGUP", "PGDN", "DELETE", "WIN"};
	return e.contains(n);
}

INPUT keyRec(const QString& name, bool down)
{
	return key(vkTable().value(name), (down ? 0 : KEYEVENTF_KEYUP) | (extended(name) ? KEYEVENTF_EXTENDEDKEY : 0));
}

QString vkName(const QJsonValue& v)
{
	if (!v.isString())
		return {};
	const QString n = v.toString().toUpper();
	return vkTable().contains(n) ? n : QString();
}

bool number(const QJsonValue& v) { return v.isDouble() && std::isfinite(v.toDouble()); }

struct Button { DWORD down, up; };
bool buttonOf(const QString& b, Button& out)
{
	if (b == "l")
		out = {MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP};
	else if (b == "r")
		out = {MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_RIGHTUP};
	else if (b == "m")
		out = {MOUSEEVENTF_MIDDLEDOWN, MOUSEEVENTF_MIDDLEUP};
	else
		return false;
	return true;
}

const DWORD MoveAbs = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
}

Controller::Controller(Sender send, Screen screen) : m_send(std::move(send)), m_screen(std::move(screen))
{
	if (!m_send)
		m_send = [](const std::vector<INPUT>& r) {
			return r.empty() ? 0 : int(SendInput(UINT(r.size()), const_cast<INPUT*>(r.data()), sizeof(INPUT)));
		};
	if (!m_screen)
		m_screen = [] {
			return Rect{double(GetSystemMetrics(SM_XVIRTUALSCREEN)), double(GetSystemMetrics(SM_YVIRTUALSCREEN)),
						double(GetSystemMetrics(SM_CXVIRTUALSCREEN)), double(GetSystemMetrics(SM_CYVIRTUALSCREEN))};
		};
}

bool Controller::forbidden(const QStringList& keys)
{
	const auto has = [&](const char* k) { return keys.contains(QLatin1String(k)); };
	return (has("CTRL") && has("ALT") && has("DELETE")) || (has("WIN") && has("L"));
}

bool Controller::open(const Rect& area)
{
	QMutexLocker l(&m_m);
	releaseAll();
	if (!(area.w > 0 && area.h > 0))
	{
		m_open = false;
		return false;
	}
	m_rect = area;
	m_open = true;
	m_dropped = 0;
	m_applied = 0;
	return true;
}

void Controller::releaseAll()
{
	std::vector<INPUT> recs;
	for (int i = int(m_btns.size()) - 1; i >= 0; --i)
	{
		Button b;
		if (buttonOf(m_btns[i], b))
			recs.push_back(mouse(b.up));
	}
	for (int i = int(m_keys.size()) - 1; i >= 0; --i)
		recs.push_back(keyRec(m_keys[i], false));
	m_btns.clear();
	m_keys.clear();
	if (!recs.empty())
		m_send(recs); // при отказе ничего больше не сделать
}

void Controller::close()
{
	QMutexLocker l(&m_m);
	releaseAll();
	m_open = false;
}

bool Controller::position(const QJsonObject& ev, LONG& ax, LONG& ay) const
{
	const QJsonValue x = ev.value("x"), y = ev.value("y");
	if (!number(x) || !number(y) || !m_open)
		return false;
	const double fx = x.toDouble(), fy = y.toDouble();
	if (fx < 0 || fx > 1 || fy < 0 || fy > 1)
		return false;
	const Rect v = m_screen();
	if (v.w < 1 || v.h < 1)
		return false;
	const auto norm = [](double p, double o, double s) { return LONG(std::clamp(std::llround((p - o) * 65535.0 / std::max(s - 1, 1.0)), 0LL, 65535LL)); };
	ax = norm(m_rect.x + fx * m_rect.w, v.x, v.w);
	ay = norm(m_rect.y + fy * m_rect.h, v.y, v.h);
	return true;
}

bool Controller::build(const QJsonObject& ev, Built& out)
{
	const QString t = ev.value("t").toString();
	LONG ax = 0, ay = 0;
	if (t == "hb")
		return true;
	if (t == "move")
	{
		if (!position(ev, ax, ay))
			return false;
		out.recs = {mouse(MoveAbs, ax, ay)};
		return true;
	}
	if (t == "down" || t == "up" || t == "click")
	{
		const QString b = ev.value("b").toString();
		Button btn;
		if (!buttonOf(b, btn) || (t == "click" && b == "m"))
			return false;
		const bool have = position(ev, ax, ay);
		if (t == "down")
		{
			if (!have || m_btns.contains(b))
				return false;
			out.recs = {mouse(MoveAbs, ax, ay), mouse(btn.down)};
			out.action = 'D';
			out.what = b;
			return true;
		}
		if (t == "up")
		{
			if (!m_btns.contains(b))
				return false; // отпускать нечего
			// up вне области всё равно отпускает кнопку (иначе залипнет), только без перемещения
			if (have)
				out.recs.push_back(mouse(MoveAbs, ax, ay));
			out.recs.push_back(mouse(btn.up));
			out.action = 'U';
			out.what = b;
			return true;
		}
		const QJsonValue nv = ev.value("n");
		const double n = nv.isUndefined() ? 1 : nv.toDouble(-1);
		if (!have || !(nv.isUndefined() || nv.isDouble()) || (n != 1 && n != 2))
			return false;
		out.recs.push_back(mouse(MoveAbs, ax, ay));
		for (int i = 0; i < int(n); ++i)
		{
			out.recs.push_back(mouse(btn.down));
			out.recs.push_back(mouse(btn.up));
		}
		return true;
	}
	if (t == "scroll")
	{
		const QJsonValue dyv = ev.contains("dy") ? ev.value("dy") : QJsonValue(0), dxv = ev.contains("dx") ? ev.value("dx") : QJsonValue(0);
		if (!number(dyv) || !number(dxv))
			return false;
		const auto cl = [](double v) { return LONG(std::clamp(int(v), -MaxScroll, MaxScroll)); };
		const LONG dy = cl(dyv.toDouble()), dx = cl(dxv.toDouble());
		if (dy)
			out.recs.push_back(mouse(MOUSEEVENTF_WHEEL, 0, 0, dy));
		if (dx)
			out.recs.push_back(mouse(MOUSEEVENTF_HWHEEL, 0, 0, dx));
		return !out.recs.empty();
	}
	if (t == "key")
	{
		const QString k = vkName(ev.value("vk"));
		const QJsonValue down = ev.value("down");
		if (k.isEmpty() || k == "WIN" || !down.isBool())
			return false;
		if (down.toBool())
		{
			if (forbidden(m_keys + QStringList{k}))
				return false;
			out.recs = {keyRec(k, true)};
			out.action = 'd';
			out.what = k;
			return true;
		}
		if (!m_keys.contains(k))
			return false;
		out.recs = {keyRec(k, false)};
		out.action = 'u';
		out.what = k;
		return true;
	}
	if (t == "combo")
	{
		const QJsonArray keys = ev.value("keys").toArray();
		if (!ev.value("keys").isArray() || keys.isEmpty() || keys.size() > 4)
			return false;
		QStringList ks;
		for (const auto& v : keys)
		{
			const QString k = vkName(v);
			if (k.isEmpty())
				return false;
			ks << k;
		}
		QStringList uniq = ks;
		uniq.removeDuplicates();
		if (uniq.size() != ks.size() || forbidden(ks + m_keys))
			return false;
		for (const auto& k : ks)
			out.recs.push_back(keyRec(k, true));
		for (int i = int(ks.size()) - 1; i >= 0; --i)
			out.recs.push_back(keyRec(ks[i], false));
		return true;
	}
	if (t == "text")
	{
		if (!ev.value("s").isString())
			return false;
		const QString s = ev.value("s").toString();
		if (s.size() > MaxText)
			return false;
		for (const QChar ch : s)
		{
			const ushort u = ch.unicode();
			if (u == '\n' || u == '\t')
			{
				const QString n = u == '\n' ? "ENTER" : "TAB";
				out.recs.push_back(keyRec(n, true));
				out.recs.push_back(keyRec(n, false));
			}
			else if (u >= 0x20 && u != 0x7F) // суррогатные половины уходят по отдельности
			{
				out.recs.push_back(key(0, KEYEVENTF_UNICODE, u));
				out.recs.push_back(key(0, KEYEVENTF_UNICODE | KEYEVENTF_KEYUP, u));
			}
		}
		return !out.recs.empty();
	}
	return false;
}

int Controller::apply(const QJsonArray& events)
{
	QMutexLocker l(&m_m);
	if (!m_open)
		return 0;
	int n = 0, seen = 0;
	for (const auto& v : events)
	{
		if (seen++ >= MaxEvents)
			break;
		if (!v.isObject())
		{
			++m_dropped;
			continue;
		}
		Built b;
		if (!build(v.toObject(), b))
		{
			++m_dropped;
			continue;
		}
		if (!b.recs.empty() && m_send(b.recs) < int(b.recs.size()))
		{
			++m_dropped; // SendInput отказал (UAC и т.п.) — не применено
			continue;
		}
		switch (b.action)
		{
		case 'D': m_btns << b.what; break;
		case 'U': m_btns.removeOne(b.what); break;
		case 'd': m_keys << b.what; break;
		case 'u': m_keys.removeOne(b.what); break;
		default: break;
		}
		++n;
	}
	m_applied += n;
	return n;
}

}
