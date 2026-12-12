// Проверка без Veyon:
//   selftest <ffmpeg.exe> <пустая папка>   — клавиши экзамена и запись видео
//   selftest --exam <https://адрес>        — режим экзамена на этом ПК на 20 секунд
#include <QFileInfo>
#include <QGuiApplication>

#include <cstdio>

#include <windows.h>

#include "ExamGuard.h"
#include "Recorder.h"

// политика Edge: всё закрыто, открыт только узел экзамена (с «www.» и без)
static bool policyOk()
{
	const auto contains = [](const ExamGuard::PolicyValues& values, const QString& key, const QVariant& value) {
		return values.contains(qMakePair(key, value));
	};
	const auto plain = ExamGuard::policyValues(QUrl(QStringLiteral("https://exam.example.com/test?id=1")));
	const auto www = ExamGuard::policyValues(QUrl(QStringLiteral("https://www.example.com")));
	return contains(plain, QStringLiteral("URLBlocklist/1"), QStringLiteral("*")) &&
		   contains(plain, QStringLiteral("URLAllowlist/1"), QStringLiteral("exam.example.com")) &&
		   contains(www, QStringLiteral("URLAllowlist/1"), QStringLiteral("www.example.com")) &&
		   contains(www, QStringLiteral("URLAllowlist/2"), QStringLiteral("example.com")) &&
		   contains(plain, QStringLiteral("DeveloperToolsAvailability"), 2);
}

static bool keysOk()
{
	const auto blocked = ExamGuard::isBlockedKey;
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
		   policyOk();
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
		const auto started = guard.start(QUrl(args[2]));
		std::puts(started ? "exam mode for 20 seconds" : "FAIL: not started");
		if (started == false)
		{
			return 1;
		}
		QTimer::singleShot(20000, &app, &QCoreApplication::quit);
		return app.exec();
	}

	if (keysOk() == false)
	{
		std::puts("FAIL: exam keys");
		return 1;
	}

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
