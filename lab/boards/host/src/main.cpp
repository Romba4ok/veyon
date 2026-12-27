// caspian-host: показ экрана на интерактивные доски. Параметры: --service (без окна; единственный режим сейчас),
// --hidden (то же), --port N (первый порт для досок, по умолчанию 8765), --udp N (порт поиска, по умолчанию 41234).
// На ПК может быть несколько учётных записей одновременно (быстрое переключение пользователей): в каждой работает своя копия,
// но порты и экран держит только та, чей сеанс сейчас на экране; остальные ждут и подхватывают показ, когда сеанс переключится.
#include "Capture.h"
#include "HostServer.h"
#include "HwProbe.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QTimer>

#include <windows.h>
#include <wtsapi32.h>

#include <string>

// Сеанс этой учётной записи сейчас на экране (не отключён переключением на другую запись). Не удалось узнать — считаем, что да.
static bool sessionActive(const QString& dir)
{
	if (QFile::exists(dir + "/inactive.test")) // для проверки без второй учётной записи
		return false;
	WTS_CONNECTSTATE_CLASS* state = nullptr;
	DWORD n = 0;
	if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, WTS_CURRENT_SESSION, WTSConnectState, reinterpret_cast<LPWSTR*>(&state), &n) || !state)
		return true;
	const bool active = *state == WTSActive;
	WTSFreeMemory(state);
	return active;
}

// Привязки досок общие для всех учётных записей ПК: %ProgramData%\CaspianScreen (папку и права создаёт установщик).
// Нет доступа на запись или CASPIAN_SHARED_DIR=- (проверки) — остаются в папке своей записи.
static QString sharedDir(const QString& own)
{
	QString dir = qEnvironmentVariable("CASPIAN_SHARED_DIR");
	if (dir == "-")
		return own;
	if (dir.isEmpty())
	{
		const QString pd = qEnvironmentVariable("ProgramData");
		if (pd.isEmpty())
			return own;
		dir = pd + "/CaspianScreen";
	}
	QDir().mkpath(dir);
	QFile probe(dir + "/.write-" + QString::number(GetCurrentProcessId()));
	if (!probe.open(QIODevice::WriteOnly))
		return own;
	probe.close();
	probe.remove();
	// первая запись, которой это нужно, приносит свои привязки; пара файлов копируется целиком
	if (!QFile::exists(dir + "/host.json") && QFile::exists(own + "/host.json"))
	{
		for (const char* name : {"devices.json", "host.json"}) // host.json последним: по нему видно, что копия закончена
		{
			const QString from = own + "/" + name, to = dir + "/" + name;
			const QString tmp = to + ".new" + QString::number(GetCurrentProcessId());
			if (QFile::exists(from) && QFile::copy(from, tmp) && !QFile::rename(tmp, to))
				QFile::remove(tmp);
		}
	}
	return dir;
}

int main(int argc, char** argv)
{
	Capture::makeDpiAware();
	QCoreApplication app(argc, argv);
	if (argc > 1 && QString(argv[1]) == "--probe-hw")
		return HwProbe::run();
	int first = 8765, udp = 41234;
	for (int i = 1; i + 1 < argc; ++i)
	{
		if (QString(argv[i]) == "--port")
			first = QString(argv[i + 1]).toInt();
		if (QString(argv[i]) == "--udp")
			udp = QString(argv[i + 1]).toInt();
	}
	const QString dir = qEnvironmentVariable("APPDATA") + "/CaspianScreen";
	QDir().mkpath(dir);
	// «Local» — свой у каждого сеанса Windows
	const std::wstring mutexName = L"Local\\CaspianScreenHost-" + std::to_wstring(qHash(dir)); // путь в имени: проверки запускают две копии в одном сеансе
	static const HANDLE single = CreateMutexW(nullptr, FALSE, mutexName.c_str());
	if (!single || GetLastError() == ERROR_ALREADY_EXISTS)
		return 0; // в этом сеансе копия уже работает: второй запуск молча выходит
	HostServer server(dir, sharedDir(dir));
	HwProbe::decide(dir, [&server](const QString& t) { server.note(t); }, [&server](bool on) { server.setHardware(on); });
	QTimer timer;
	const auto check = [&] {
		const bool active = sessionActive(dir);
		if (active && !server.listening())
			server.start(first, udp); // порты ещё держит другая запись — повторим через секунду
		else if (!active && server.listening())
		{
			server.stop();
			QFile log(dir + "/log.txt");
			if (log.open(QIODevice::Append))
				log.write(QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss").toUtf8() + " сеанс ушёл с экрана: показ передан другой учётной записи\n");
		}
		if (server.listening())
			server.tick();
	};
	QObject::connect(&timer, &QTimer::timeout, check);
	timer.start(1000);
	QTimer::singleShot(0, check);
	return app.exec();
}
