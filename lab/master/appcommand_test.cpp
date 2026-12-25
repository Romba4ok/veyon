// Проверка AppCommand::normalize: g++ ... appcommand_test.cpp -I../../plugins/desktopservices (нужен только QtCore, заголовок — plugins/desktopservices/AppCommand.h)
#include "AppCommand.h"
#include <QCoreApplication>
#include <QTextStream>

static int failures = 0;
static void check(const char* name, const QString& input, const QString& expected)
{
	const auto got = AppCommand::normalize(input);
	QTextStream out(stdout);
	out.setEncoding(QStringConverter::Utf8);
	const bool ok = got == expected;
	failures += ok ? 0 : 1;
	out << (ok ? "ok   " : "FAIL ") << name << (ok ? "" : "\n     вход:     " + input + "\n     получили: " + got + "\n     ждали:    " + expected) << "\n";
}

int main()
{
	const QString cmd = QStringLiteral("\"cmd.exe\" /c start \"\" ");
	check("имя без пути", "notepad", "notepad");
	check("имя с аргументом", "notepad C:\\a.txt", "notepad C:\\a.txt");
	check("полный путь без пробелов", "C:\\Windows\\notepad.exe", "\"C:\\Windows\\notepad.exe\"");
	check("уже в кавычках", "\"C:\\Program Files\\A\\a.exe\"", "\"C:\\Program Files\\A\\a.exe\"");
	check("в кавычках с аргументами", "\"C:\\Program Files\\A\\a.exe\" -x \"y z\"", "\"C:\\Program Files\\A\\a.exe\" -x \"y z\"");
	check("пробел в пути без кавычек", "C:\\Users\\Иван Петров\\Documents\\a.exe", "\"C:\\Users\\Иван Петров\\Documents\\a.exe\"");
	check("пробел в пути + аргумент", "C:\\Program Files\\A\\a.exe -x", "\"C:\\Program Files\\A\\a.exe\" -x");
	check("регистр расширения", "C:\\Program Files\\A\\A.EXE /s", "\"C:\\Program Files\\A\\A.EXE\" /s");
	check("пробелы по краям", "   C:\\a b\\x.exe   ", "\"C:\\a b\\x.exe\"");
	check("кавычка не закрыта", "\"C:\\a b\\x.exe", "\"C:\\a b\\x.exe\"");
	check("%USERPROFILE%", "%USERPROFILE%\\Documents\\a.exe", cmd + "\"%USERPROFILE%\\Documents\\a.exe\"");
	check("%TEMP% в кавычках + арг", "\"%TEMP%\\a b\\p.exe\" -x \"y z\"", cmd + "\"%TEMP%\\a b\\p.exe\" -x \"y z\"");
	check("относительный", "Documents\\setup.exe", cmd + "\"Documents\\setup.exe\"");
	check(".bat", "C:\\tools\\run.bat", cmd + "\"C:\\tools\\run.bat\"");
	check(".msi", "C:\\a b\\x.msi /qn", cmd + "\"C:\\a b\\x.msi\" /qn");
	check(".lnk", "D:\\Ярлыки\\Программа.lnk", cmd + "\"D:\\Ярлыки\\Программа.lnk\"");
	check("UNC", "\\\\server\\share\\a b\\x.exe /s", "\"\\\\server\\share\\a b\\x.exe\" /s");
	check("& в аргументах через cmd", "C:\\a\\x.bat a&b", cmd + "\"C:\\a\\x.bat\" a^&b");
	check("& в кавычках не трогаем", "C:\\a\\x.bat \"a&b\"", cmd + "\"C:\\a\\x.bat\" \"a&b\"");
	check("повторная нормализация (идемпотентность)", AppCommand::normalize("%TEMP%\\a b\\p.exe -x"), AppCommand::normalize(AppCommand::normalize("%TEMP%\\a b\\p.exe -x")));
	check("пусто", "   ", "");
	check("только кавычки", "\"\"", "\"\"");
	check("кириллица, расширение не exe", "C:\\Мои документы\\отчёт", "\"C:\\Мои\" документы\\отчёт");
	check("точка в папке", "C:\\Program Files\\v1.2 beta\\a.exe", "\"C:\\Program Files\\v1.2 beta\\a.exe\"");
	check("exe в имени папки", "C:\\x.exe tools\\a.exe", "\"C:\\x.exe\" tools\\a.exe");
	QTextStream(stdout) << "ошибок: " << failures << "\n";
	return failures;
}
