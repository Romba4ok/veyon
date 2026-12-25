// Логика управления с доски без настоящего SendInput: что в какие записи превращается и что отбрасывается.
#include "InputCtl.h"

#include <QJsonDocument>
#include <cstdio>

static int bad = 0;
static void check(bool ok, const char* what)
{
	std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok)
		++bad;
}

static QJsonArray evs(const char* json) { return QJsonDocument::fromJson(json).array(); }

int main()
{
	std::vector<INPUT> sent;
	Input::Controller c([&](const std::vector<INPUT>& r) { sent.insert(sent.end(), r.begin(), r.end()); return int(r.size()); },
						[] { return Input::Rect{0, 0, 1920, 1080}; });
	check(c.apply(evs(R"([{"t":"move","x":.5,"y":.5}])")) == 0, "без сеанса события не применяются");
	check(!c.open({0, 0, 0, 0}), "пустая область отвергается");
	check(c.open({960, 0, 960, 1080}), "область принята"); // правая половина экрана
	sent.clear();
	check(c.apply(evs(R"([{"t":"move","x":0,"y":0}])")) == 1 && sent.size() == 1, "move принят");
	check(sent[0].mi.dx == LONG(std::llround(960.0 * 65535 / 1919)) && sent[0].mi.dy == 0, "координаты: 0 внутри области = середина экрана");
	sent.clear();
	check(c.apply(evs(R"([{"t":"move","x":1.5,"y":0},{"t":"move","x":"a","y":0},5,"x",{"t":"nope"},{"t":"move","x":null,"y":0}])")) == 0 && c.dropped() == 6, "мусор и выход за 0..1 отброшены");
	check(c.apply(evs(R"([{"t":"down","b":"l","x":.5,"y":.5},{"t":"down","b":"l","x":.5,"y":.5}])")) == 1, "повторное down той же кнопки отброшено");
	sent.clear();
	check(c.apply(evs(R"([{"t":"up","b":"l","x":2,"y":2}])")) == 1 && sent.size() == 1 && (sent[0].mi.dwFlags & MOUSEEVENTF_LEFTUP), "up вне области всё равно отпускает кнопку");
	check(c.apply(evs(R"([{"t":"up","b":"l","x":.5,"y":.5}])")) == 0, "отпускать больше нечего");
	sent.clear();
	check(c.apply(evs(R"([{"t":"click","b":"l","x":.1,"y":.1,"n":2}])")) == 1 && sent.size() == 5, "двойной щелчок: перемещение и 4 записи");
	check(c.apply(evs(R"([{"t":"click","b":"m","x":.1,"y":.1},{"t":"click","b":"l","x":.1,"y":.1,"n":3},{"t":"click","b":"l","x":.1,"y":.1,"n":true}])")) == 0, "средний щелчок, n=3 и n=true отброшены");
	sent.clear();
	check(c.apply(evs(R"([{"t":"scroll","dy":-120},{"t":"scroll","dy":99999,"dx":-5000},{"t":"scroll"},{"t":"scroll","dy":"x"}])")) == 2, "scroll: пустой и мусорный отброшены");
	check(sent.size() == 3 && LONG(sent[1].mi.mouseData) == Input::MaxScroll && LONG(sent[2].mi.mouseData) == -Input::MaxScroll, "прокрутка ограничена 1200");
	sent.clear();
	check(c.apply(evs(R"([{"t":"key","vk":"right","down":true},{"t":"key","vk":"RIGHT","down":false}])")) == 2 && sent.size() == 2, "клавиша вниз/вверх, регистр не важен");
	check((sent[0].ki.dwFlags & KEYEVENTF_EXTENDEDKEY) && sent[0].ki.wVk == 0x27 && (sent[1].ki.dwFlags & KEYEVENTF_KEYUP), "стрелка — расширенная клавиша");
	check(c.apply(evs(R"([{"t":"key","vk":"WIN","down":true},{"t":"key","vk":"F13","down":true},{"t":"key","vk":"A"},{"t":"key","vk":"B","down":false}])")) == 0, "WIN отдельно, F13, нет down, отпускание не зажатой — отброшены");
	check(c.apply(evs(R"([{"t":"key","vk":"CTRL","down":true},{"t":"key","vk":"ALT","down":true},{"t":"key","vk":"DELETE","down":true}])")) == 2, "Ctrl+Alt+Del не собирается по клавишам");
	sent.clear();
	c.close(); // CTRL и ALT были зажаты
	check(sent.size() == 2 && (sent[0].ki.dwFlags & KEYEVENTF_KEYUP) && sent[0].ki.wVk == 0x12, "закрытие сеанса отпускает зажатое в обратном порядке");
	c.open({0, 0, 1920, 1080});
	sent.clear();
	check(c.apply(evs(R"([{"t":"combo","keys":["CTRL","ALT","DELETE"]},{"t":"combo","keys":["WIN","L"]},{"t":"combo","keys":["CTRL","CTRL"]},{"t":"combo","keys":[]},{"t":"combo","keys":["A","B","C","D","E"]}])")) == 0, "опасные, повторные и неверные по длине комбинации отброшены");
	check(c.apply(evs(R"([{"t":"combo","keys":["CTRL","S"]}])")) == 1 && sent.size() == 4, "Ctrl+S: 2 вниз, 2 вверх");
	sent.clear();
	check(c.apply(evs(R"([{"t":"text","s":"Привет\n"}])")) == 1 && sent.size() == 6 * 2 + 2, "текст: 6 букв по 2 записи и Enter");
	check((sent[0].ki.dwFlags & KEYEVENTF_UNICODE) && sent[0].ki.wScan == 0x41F, "буква «П» уходит юникодом");
	check(c.apply(evs(R"([{"t":"text","s":5},{"t":"hb"}])")) == 1, "text не строкой отброшен, hb принят");
	check(c.apply(QJsonArray::fromStringList({})) == 0, "пустой список");
	Input::Controller refuse([](const std::vector<INPUT>&) { return 0; }, [] { return Input::Rect{0, 0, 1920, 1080}; });
	refuse.open({0, 0, 1920, 1080});
	check(refuse.apply(evs(R"([{"t":"move","x":.5,"y":.5}])")) == 0, "отказ SendInput (UAC) не считается применённым");
	std::printf(bad ? "\nне прошло: %d\n" : "\nвсё верно\n", bad);
	return bad ? 1 : 0;
}
