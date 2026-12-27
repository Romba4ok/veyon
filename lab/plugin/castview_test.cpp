// Проверка проигрывателя трансляции без Veyon: castview_test <адрес> <порт> <ключ> <снимок.png> [секунд]
// Подключается к caspian-host (/pcstream), ждёт кадры, сохраняет последний и печатает число кадров и задержку
// первого кадра. Выход 0 - кадры пришли; 1 - ни одного кадра (текст ошибки в выводе).
#include <QApplication>
#include <QElapsedTimer>
#include <QTimer>

#include <cstdio>

#include "ScreenCastView.h"

int main(int argc, char** argv)
{
	QApplication app(argc, argv);
	const auto args = app.arguments();
	if (args.size() < 5)
	{
		std::printf("castview_test <host> <port> <token> <shot.png> [seconds]\n");
		return 2;
	}
	const int seconds = args.size() > 5 ? args.at(5).toInt() : 20;
	ScreenCastView view({args.at(1)}, args.at(2).toInt(), args.at(3), false);
	view.resize(1280, 720);
	view.show();
	QElapsedTimer timer;
	timer.start();
	qint64 first = -1;
	QSize size;
	QObject::connect(&view, &ScreenCastView::frameShown, [&]() {
		if (first < 0)
		{
			first = timer.elapsed();
		}
		// смена размера кадра - смена качества (поток переподключился)
		const auto now = view.picture().size();
		if (now != size)
		{
			size = now;
			std::printf("size %dx%d at %lld ms\n", size.width(), size.height(), timer.elapsed());
			std::fflush(stdout);
		}
	});
	QObject::connect(&view, &ScreenCastView::finished, &app, &QApplication::quit);
	QTimer::singleShot(seconds * 1000, &app, &QApplication::quit);
	view.start();
	app.exec();
	const int frames = view.frames();
	const auto picture = view.picture();
	const auto error = view.error();
	view.stop();
	if (picture.isNull() == false)
	{
		picture.save(args.at(4));
	}
	std::printf("frames %d, first after %lld ms, picture %dx%d, %.1f fps, error: %s\n", frames, first, picture.width(), picture.height(),
				first >= 0 ? frames * 1000.0 / std::max<qint64>(1, timer.elapsed() - first) : 0.0, qPrintable(error));
	return frames > 0 ? 0 : 1;
}
