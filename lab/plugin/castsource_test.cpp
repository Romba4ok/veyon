// Проверка источника «Показать экран ученика» без Veyon: castsource_test <адрес> <порт> <ключ источника> [секунд]
// Шлёт экран этого ПК на POST /pcrelay caspian-host; печатает число отправленных кадров и состояние.
#include <QCoreApplication>
#include <QThread>

#include <cstdio>

#include "ScreenCastSource.h"

int main(int argc, char** argv)
{
	QCoreApplication app(argc, argv);
	const auto args = app.arguments();
	if (args.size() < 4)
	{
		std::printf("castsource_test <host> <port> <relay token> [seconds]\n");
		return 2;
	}
	const int seconds = args.size() > 4 ? args.at(4).toInt() : 20;
	ScreenCastSource source({args.at(1)}, args.at(2).toInt(), args.at(3));
	source.start();
	for (int i = 0; i < seconds * 10 && source.running(); ++i)
	{
		QThread::msleep(100);
	}
	const bool stoppedItself = source.running() == false;
	source.stop();
	std::printf("sent %d frames, status: %s%s\n", source.framesSent(), qPrintable(source.status()), stoppedItself ? " (stopped itself)" : "");
	std::fflush(stdout);
	return source.framesSent() > 0 ? 0 : 1;
}
