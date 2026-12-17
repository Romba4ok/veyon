// SPDX-License-Identifier: GPL-2.0-or-later

#include <QCoreApplication>
#include <QFileInfo>
#include <QHostAddress>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

#include "BoardAdb.h"


namespace
{

QString g_program;

QString noAdb()
{
	return QStringLiteral("Не найден adb.exe. Скачайте Android platform-tools и положите adb.exe, AdbWinApi.dll и "
						  "AdbWinUsbApi.dll рядом с veyon-master.exe.");
}

// вывод adb или причина отказа
struct Result { bool ok; QString text; };

Result adb(const QStringList& arguments, int timeoutMs = 20000)
{
	const auto exe = BoardAdb::program();
	if (exe.isEmpty())
	{
		return {false, noAdb()};
	}

	QProcess process;
#ifdef Q_OS_WIN
	// без мигающей консоли
	process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* arguments) {
		arguments->flags |= CREATE_NO_WINDOW;
	});
#endif
	process.start(exe, arguments);
	if (process.waitForFinished(timeoutMs) == false)
	{
		process.kill();
		process.waitForFinished(2000);
		return {false, QStringLiteral("adb %1: нет ответа").arg(arguments.value(0))};
	}

	const auto text = (QString::fromUtf8(process.readAllStandardOutput()) + QString::fromUtf8(process.readAllStandardError())).trimmed();
	if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
	{
		return {false, text.isEmpty() ? QStringLiteral("adb %1: код %2").arg(arguments.value(0)).arg(process.exitCode()) : text};
	}
	return {true, text};
}

}


QString BoardAdb::program()
{
	if (g_program.isEmpty() == false)
	{
		return g_program;
	}
	const QFileInfo beside(QCoreApplication::applicationDirPath() + QStringLiteral("/adb.exe"));
	if (beside.exists())
	{
		return beside.absoluteFilePath();
	}
	return QStandardPaths::findExecutable(QStringLiteral("adb"));
}


void BoardAdb::setProgram(const QString& path)
{
	g_program = path;
}


bool BoardAdb::isAddress(const QString& text)
{
	static const QRegularExpression shape(QStringLiteral(R"(^\d{1,3}(\.\d{1,3}){3}$)"));
	QHostAddress address;
	return shape.match(text).hasMatch() && address.setAddress(text) && address.protocol() == QAbstractSocket::IPv4Protocol;
}


namespace
{

// «-s ip:5555» для доски по сети; без адреса — единственное устройство по USB. Пустая строка — всё хорошо
QString connectTo(const QString& address, QStringList& target)
{
	target.clear();
	if (address.isEmpty())
	{
		return {};
	}
	if (BoardAdb::isAddress(address) == false)
	{
		return QStringLiteral("Введите IP-адрес в виде 192.168.1.50.");
	}

	const auto name = QStringLiteral("%1:5555").arg(address);
	const auto connected = adb({QStringLiteral("connect"), name});
	// adb connect возвращает 0 и при отказе, поэтому смотрим на текст
	if (connected.ok == false || connected.text.contains(QLatin1String("connected")) == false)
	{
		return QStringLiteral("Не удалось подключиться к %1. Проверьте, что на устройстве включена отладка по сети.\n%2")
			   .arg(name, connected.text);
	}
	target = {QStringLiteral("-s"), name};
	return {};
}

}


QString BoardAdb::powerOff(const QString& address)
{
	if (program().isEmpty())
	{
		return noAdb();
	}
	QStringList target;
	if (const auto error = connectTo(address, target); error.isEmpty() == false)
	{
		return error;
	}
	const auto result = adb(target + QStringList{QStringLiteral("shell"), QStringLiteral("reboot"), QStringLiteral("-p")});
	return result.ok ? QString() : result.text;
}


QString BoardAdb::setup(const QString& address, const QString& key)
{
	if (program().isEmpty())
	{
		return noAdb();
	}
	QStringList target;
	if (const auto error = connectTo(address, target); error.isEmpty() == false)
	{
		return error;
	}

	const auto shell = [&target](const QStringList& command) {
		return adb(target + QStringList{QStringLiteral("shell")} + command);
	};
	const QString package = QLatin1String(Package);

	for (const auto& op : {QStringLiteral("PROJECT_MEDIA"), QStringLiteral("SYSTEM_ALERT_WINDOW")})
	{
		if (const auto result = shell({QStringLiteral("appops"), QStringLiteral("set"), package, op, QStringLiteral("allow")}); result.ok == false)
		{
			return result.text;
		}
	}
	// необязательные: на этой версии Android или прошивке операции может не быть — тогда пропускаем
	for (const auto& op : {QStringLiteral("TURN_SCREEN_ON"), QStringLiteral("10021"), QStringLiteral("10020"),
						   QStringLiteral("WRITE_SETTINGS"), QStringLiteral("REQUEST_INSTALL_PACKAGES")})
	{
		shell({QStringLiteral("appops"), QStringLiteral("set"), package, op, QStringLiteral("allow")});
	}

	const auto service = package + QStringLiteral("/") + package + QStringLiteral(".ControlService");
	const auto current = shell({QStringLiteral("settings"), QStringLiteral("get"), QStringLiteral("secure"),
								QStringLiteral("enabled_accessibility_services")});
	if (current.ok == false)
	{
		return current.text;
	}
	if (current.text.contains(service) == false)
	{
		const auto value = (current.text.isEmpty() || current.text == QLatin1String("null")) ? service : current.text + QLatin1Char(':') + service;
		if (const auto result = shell({QStringLiteral("settings"), QStringLiteral("put"), QStringLiteral("secure"),
									   QStringLiteral("enabled_accessibility_services"), value}); result.ok == false)
		{
			return result.text;
		}
	}
	if (const auto result = shell({QStringLiteral("settings"), QStringLiteral("put"), QStringLiteral("secure"),
								   QStringLiteral("accessibility_enabled"), QStringLiteral("1")}); result.ok == false)
	{
		return result.text;
	}

	// ключ — широковещательной командой в приёмник, закрытый разрешением DUMP: его может прислать только ADB и система,
	// а не другое приложение на доске; -f 32 доставляет, даже если приложение ещё ни разу не запускали
	if (const auto result = shell({QStringLiteral("am"), QStringLiteral("broadcast"), QStringLiteral("-f"), QStringLiteral("32"),
								   QStringLiteral("-n"), package + QStringLiteral("/.SetupReceiver"), QStringLiteral("-a"),
								   package + QStringLiteral(".SET_KEY"), QStringLiteral("--es"), QStringLiteral("key"), key}); result.ok == false)
	{
		return result.text;
	}
	if (const auto result = shell({QStringLiteral("am"), QStringLiteral("start"), QStringLiteral("-n"),
								   package + QStringLiteral("/.MainActivity")}); result.ok == false)
	{
		return result.text;
	}
	return {};
}
