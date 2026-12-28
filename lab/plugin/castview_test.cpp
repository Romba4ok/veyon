// Проверка проигрывателя трансляции без Veyon: castview_test <адрес> <порт> <ключ> <снимок.png> [секунд]
// Подключается к caspian-host (/pcstream), ждёт кадры, сохраняет последний и печатает число кадров и задержку
// первого кадра. Выход 0 - кадры пришли; 1 - ни одного кадра (текст ошибки в выводе).
#include <QApplication>
#include <QElapsedTimer>
#include <QTimer>
#include <QVBoxLayout>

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
	// embed: как «на весь экран» у ученика - вид внутри окна блокировки (родитель с раскладкой), должен занять его целиком
	const bool embed = args.size() > 6 && args.at(6) == QStringLiteral("embed");
	QWidget holder;
	ScreenCastView* viewPtr = nullptr;
	if (embed)
	{
		auto layout = new QVBoxLayout(&holder);
		layout->setContentsMargins(0, 0, 0, 0);
		viewPtr = new ScreenCastView({args.at(1)}, args.at(2).toInt(), args.at(3), true, &holder);
		layout->addWidget(viewPtr);
		holder.resize(1280, 720);
		holder.show();
	}
	else
	{
		viewPtr = new ScreenCastView({args.at(1)}, args.at(2).toInt(), args.at(3), false);
		viewPtr->resize(1280, 720);
		viewPtr->show();
	}
	ScreenCastView& view = *viewPtr;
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
	if (embed)
	{
		std::printf("embedded: %s, view %dx%d in %dx%d\n", view.isWindow() ? "SEPARATE WINDOW" : "inside", view.width(), view.height(),
					holder.width(), holder.height());
		holder.grab().save(args.at(4) + QStringLiteral(".holder.png"));
	}
	view.stop();
	if (picture.isNull() == false)
	{
		picture.save(args.at(4));
	}
	std::printf("audio frames %d, %lld bytes PCM\n", view.audioFrames(), view.audioBytes());
	std::printf("frames %d, first after %lld ms, picture %dx%d, %.1f fps, error: %s\n", frames, first, picture.width(), picture.height(),
				first >= 0 ? frames * 1000.0 / std::max<qint64>(1, timer.elapsed() - first) : 0.0, qPrintable(error));
	return frames > 0 ? 0 : 1;
}
