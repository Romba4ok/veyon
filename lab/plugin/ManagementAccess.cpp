// SPDX-License-Identifier: GPL-2.0-or-later
#include <QDateTime>
#include <QHostAddress>
#include <QNetworkInterface>
#include <QProcess>
#include <QSettings>

#include "ManagementAccess.h"

static constexpr qint64 LifetimeSeconds = 12 * 60 * 60;


// какие адреса открыты и когда о них просили; тот же ключ реестра пишет установщик (setup.ps1)
static QString storageKey()
{
	return QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE\\Veyon-lab\\Management");
}



// без пробелов: netsh разбирает командную строку сам и кавычки вокруг «name=…» понимает не всегда
static QString ruleName(const QString& address)
{
	return QStringLiteral("name=Veyon-lab-WinRM-") + address;
}



static int netsh(const QStringList& arguments)
{
	// полный путь: процесс работает с правами системы
	return QProcess::execute(qEnvironmentVariable("SystemRoot") + QStringLiteral("\\System32\\netsh.exe"),
							 QStringList{QStringLiteral("advfirewall"), QStringLiteral("firewall")} + arguments);
}



void ManagementAccess::allow(const QStringList& addresses)
{
	QSettings saved(storageKey(), QSettings::NativeFormat);
	for (const auto& text : addresses)
	{
		const QHostAddress address(text);
		if (address.protocol() != QAbstractSocket::IPv4Protocol || address.isLoopback())
		{
			continue;
		}
		const auto name = address.toString();
		// существующее правило не пересоздаётся: это оборвало бы уже открытый сеанс
		if (netsh({QStringLiteral("show"), QStringLiteral("rule"), ruleName(name)}) != 0 &&
			netsh({QStringLiteral("add"), QStringLiteral("rule"), ruleName(name), QStringLiteral("dir=in"),
				   QStringLiteral("action=allow"), QStringLiteral("protocol=TCP"), QStringLiteral("localport=5985"),
				   QStringLiteral("remoteip=") + name}) != 0)
		{
			continue;
		}
		saved.setValue(name, QString::number(QDateTime::currentSecsSinceEpoch()));
	}
}



QStringList ManagementAccess::sameNetwork(const QStringList& addresses)
{
	QStringList result;
	const auto own = QNetworkInterface::allInterfaces();
	for (const auto& text : addresses)
	{
		const QHostAddress address(text);
		for (const auto& networkInterface : own)
		{
			const auto entries = networkInterface.addressEntries();
			for (const auto& entry : entries)
			{
				if (entry.ip().protocol() == QAbstractSocket::IPv4Protocol && entry.prefixLength() > 0 &&
					address.isInSubnet(entry.ip(), entry.prefixLength()) && !result.contains(text))
				{
					result.append(text);
				}
			}
		}
	}
	return result;
}



void ManagementAccess::expire()
{
	QSettings saved(storageKey(), QSettings::NativeFormat);
	const auto now = QDateTime::currentSecsSinceEpoch();
	const auto names = saved.childKeys();
	for (const auto& name : names)
	{
		if (now - saved.value(name).toString().toLongLong() < LifetimeSeconds)
		{
			continue;
		}
		netsh({QStringLiteral("delete"), QStringLiteral("rule"), ruleName(name)});
		saved.remove(name);
	}
}
