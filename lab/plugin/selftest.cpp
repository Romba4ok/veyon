// Проверка без Veyon:
//   selftest <ffmpeg.exe> <пустая папка>   — клавиши экзамена и запись видео
//   selftest --exam <https://адрес>        — режим экзамена на этом ПК на 20 секунд
#include <QFileInfo>
#include <QGuiApplication>

#include <cstdio>

#include <windows.h>

#include <QProcess>
#include <QSettings>

#include "ExamGuard.h"
#include "LessonBlock.h"
#include "Recorder.h"

// политика Edge: всё закрыто, открыт только узел экзамена (с «www.» и без)
static bool policyOk()
{
	const auto contains = [](const ExamGuard::PolicyValues& values, const QString& key, const QVariant& value) {
		return values.contains(qMakePair(key, value));
	};
	const auto plain = ExamGuard::policyValues({QUrl(QStringLiteral("https://exam.example.com/test?id=1"))});
	const auto www = ExamGuard::policyValues({QUrl(QStringLiteral("https://www.example.com"))});
	// несколько сайтов: разрешён каждый, повторы не занимают строки списка
	const auto two = ExamGuard::policyValues({QUrl(QStringLiteral("https://a.example.com/x")),
											  QUrl(QStringLiteral("https://www.b.example.org")),
											  QUrl(QStringLiteral("https://a.example.com/y"))});
	return contains(two, QStringLiteral("URLAllowlist/1"), QStringLiteral("a.example.com")) &&
		   contains(two, QStringLiteral("URLAllowlist/2"), QStringLiteral("www.b.example.org")) &&
		   contains(two, QStringLiteral("URLAllowlist/3"), QStringLiteral("b.example.org")) &&
		   contains(plain, QStringLiteral("URLBlocklist/1"), QStringLiteral("*")) &&
		   contains(plain, QStringLiteral("URLAllowlist/1"), QStringLiteral("exam.example.com")) &&
		   contains(www, QStringLiteral("URLAllowlist/1"), QStringLiteral("www.example.com")) &&
		   contains(www, QStringLiteral("URLAllowlist/2"), QStringLiteral("example.com")) &&
		   contains(plain, QStringLiteral("DeveloperToolsAvailability"), 2);
}

static bool keysOk()
{
	const auto blocked = [](unsigned int vk, bool ctrl, bool alt, bool programs = false, bool inBrowser = false) {
		return ExamGuard::isBlockedKey(vk, ctrl, alt, programs, inBrowser);
	};
	return blocked(VK_LWIN, false, false) &&
		   blocked(VK_TAB, false, true) &&		// Alt+Tab
		   blocked(VK_F4, false, true) &&		// Alt+F4
		   blocked(VK_ESCAPE, true, false) &&	// Ctrl+Esc, Ctrl+Shift+Esc
		   blocked(VK_TAB, true, true) &&		// Ctrl+Alt+Tab
		   blocked('W', true, false) &&
		   blocked('N', true, false) &&
		   blocked(VK_F11, false, false) &&
		   blocked('C', true, false) == false &&
		   blocked('V', true, false) == false &&
		   blocked(VK_LEFT, false, true) == false &&		// Alt+← — назад по сайту
		   blocked(VK_TAB, false, false) == false &&
		   blocked(VK_LSHIFT, false, true) == false &&	// смена раскладки
		   blocked('E', true, true) == false &&			// AltGr
		   ExamGuard::isAllowedUrl(QUrl(QStringLiteral("https://example.com/test"))) &&
		   ExamGuard::isAllowedUrl(QUrl(QStringLiteral("file:///C:/Windows"))) == false &&
		   ExamGuard::isAllowedUrl(QUrl(QStringLiteral("--no-sandbox"))) == false &&
		   // без разделителей политика уходит мимо браузера, и сайты не ограничены
		   ExamGuard::policyKeys().value(0).split(QLatin1Char('\\')) == QStringList{QStringLiteral("HKEY_LOCAL_MACHINE"),
			   QStringLiteral("SOFTWARE"), QStringLiteral("Policies"), QStringLiteral("Google"), QStringLiteral("Chrome")} &&
		   ExamGuard::policyKeys().value(1).endsWith(QStringLiteral("\\Policies\\Microsoft\\Edge")) &&
		   // в режиме с программами их сочетания и Alt+Tab работают, выход в Windows — нет
		   blocked(VK_TAB, false, true, true) == false &&
		   blocked('S', true, false, true) == false &&
		   blocked(VK_LWIN, false, false, true) &&
		   blocked(VK_ESCAPE, true, false, true) &&
		   blocked(VK_F1, false, false, true) &&			// справка открывает браузер
		   blocked(VK_SNAPSHOT, false, false, true) &&	// «Ножницы»
		   // в браузере при экзамене с программами — правила сайта, Alt+Tab к программам остаётся
		   blocked('T', true, false, true, true) &&
		   blocked('N', true, false, true, true) &&
		   blocked('O', true, false, true, true) &&
		   blocked('O', true, false, true) == false &&
		   blocked(VK_F4, false, true, true, true) &&
		   blocked(VK_TAB, false, true, true, true) == false &&
		   blocked(VK_TAB, true, false) == false &&		// вкладки с сайтами
		   policyOk();
}

// блокировка урока в своей ветке HKCU: настоящие политики и браузеры этого ПК не трогаются
static bool blockOk()
{
	const auto root = QStringLiteral("HKEY_CURRENT_USER\\SOFTWARE\\VeyonLabTest");
	const auto chrome = root + QStringLiteral("\\Policies\\Google\\Chrome\\URLBlocklist");
	const auto firefox = root + QStringLiteral("\\Policies\\Mozilla\\Firefox\\WebsiteFilter\\Block");
	const auto value = [](const QString& key, const QString& name) {
		return QSettings(key, QSettings::NativeFormat).value(name).toString();
	};
	bool ok = LessonBlock::host(QStringLiteral("https://www.YouTube.com/watch?v=1")) == QStringLiteral("youtube.com") &&
			  LessonBlock::host(QStringLiteral("vk.com")) == QStringLiteral("vk.com") &&
			  LessonBlock::host(QStringLiteral("просто слова")).isEmpty() &&
			  LessonBlock::program(QStringLiteral("\"C:\\Games\\Steam.exe\"")) == QStringLiteral("steam.exe") &&
			  LessonBlock::program(QStringLiteral("notepad")) == QStringLiteral("notepad.exe") &&
			  LessonBlock::program(QStringLiteral("explorer.exe")).isEmpty() &&
			  LessonBlock::program(QStringLiteral("veyon-server.exe")).isEmpty();

	// чужая запись политики должна пережить и блокировку, и её снятие
	QSettings(chrome, QSettings::NativeFormat).setValue(QStringLiteral("1"), QStringLiteral("foreign.example"));
	LessonBlock lesson(root);
	QProcess victim;
	victim.start(qEnvironmentVariable("SystemRoot") + QStringLiteral("/System32/charmap.exe"), QStringList{});
	ok = victim.waitForStarted() && ok;
	lesson.apply({QStringLiteral("youtube.com")}, {QStringLiteral("charmap.exe")}, 90);
	ok = value(chrome, QStringLiteral("1001")) == QStringLiteral("youtube.com") &&
		 value(firefox, QStringLiteral("1001")) == QStringLiteral("*://*.youtube.com/*") && ok;
	const auto closed = victim.waitForFinished(5000);
	ok = closed && ok;
	victim.kill();
	lesson.clear();
	ok = value(chrome, QStringLiteral("1001")).isEmpty() && value(firefox, QStringLiteral("1001")).isEmpty() &&
		 value(chrome, QStringLiteral("1")) == QStringLiteral("foreign.example") && ok;
	QSettings(root, QSettings::NativeFormat).remove(QString());

	const auto programs = installedPrograms();
	std::printf("      программ в списке: %d, например %s\n", int(programs.size()),
				programs.mid(0, 8).join(QStringLiteral("; ")).replace(QLatin1Char('\t'), QLatin1Char('=')).toUtf8().constData());
	return ok && programs.size() > 2;
}


int main(int argc, char** argv)
{
	QGuiApplication app(argc, argv);
	const auto args = app.arguments();
	if (args.size() != 3)
	{
		return 2;
	}

	if (args[1] == QStringLiteral("--exam"))
	{
		ExamGuard guard;
		QList<QUrl> sites;
		const auto addresses = args[2].split(QLatin1Char(' '), Qt::SkipEmptyParts);
		for (const auto& address : addresses)
		{
			sites.append(QUrl(address));
		}
		const auto started = guard.start(sites);
		std::puts(started ? "exam mode for 20 seconds" : "FAIL: not started");
		if (started == false)
		{
			return 1;
		}
		QTimer::singleShot(20000, &app, &QCoreApplication::quit);
		return app.exec();
	}

	// не должно падать, открыт «Пуск» или нет (COM уже инициализирован приложением Qt)
	for (int i = 0; i < 20; ++i)
	{
		ExamGuard::isStartMenuOpen();
	}
	if (keysOk() == false)
	{
		std::puts("FAIL: exam keys");
		return 1;
	}
	if (blockOk() == false)
	{
		std::puts("FAIL: lesson block");
		return 1;
	}
	std::puts("ok: lesson block");

	Recorder recorder(args[1], args[2]);
	QImage screen(1920, 1080, QImage::Format_RGB32);
	screen.fill(Qt::darkGreen);

	const auto ok = recorder.add(QStringLiteral("ПК-1"), [&]() { return screen; }) &&
					recorder.add(QStringLiteral("a/b:c"), []() { return QImage{}; });
	if (ok == false)
	{
		std::puts("FAIL: ffmpeg did not start");
		return 1;
	}
	recorder.start();

	QTimer::singleShot(9000, &app, [&]() {
		const auto failed = recorder.failed();
		recorder.stop();
		const auto files = QDir(args[2]).entryInfoList({QStringLiteral("*.mp4")});
		bool good = failed.isEmpty() && files.size() == 2;
		for (const auto& file : files)
		{
			good = good && file.size() > 1000;
		}
		std::puts(good ? "OK" : "FAIL");
		app.exit(good ? 0 : 1);
	});

	return app.exec();
}
