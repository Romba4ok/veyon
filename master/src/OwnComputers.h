// SPDX-License-Identifier: GPL-2.0-or-later
// Свой ПК преподавателя в списке компьютеров — без поиска имён в сети.

#pragma once

#include <QHostAddress>
#include <QHostInfo>
#include <QNetworkInterface>

#include "ComputerControlInterface.h"
#include "HostAddress.h"

// Штатный removeLocalHostInterfaces на главном потоке ищет в сети имя каждого ПК и каждый раз заново
// перечисляет сетевые адаптеры. На ПК преподавателя (VirtualBox, Packet Tracer — десятки адаптеров, медленный DNS)
// окно Master из-за этого висит по полминуты при «Экзамене» и «Заблокировать». Здесь имя сравнивается
// с именем этого ПК, а адреса берутся из системы один раз.
inline bool isOwnComputerName(const QString& hostName, const QString& localName, const QList<QHostAddress>& localAddresses)
{
	const auto host = HostAddress::parseHost(hostName);
	const QHostAddress address(host);
	if (address.isNull())
	{
		return host.compare(QStringLiteral("localhost"), Qt::CaseInsensitive) == 0 ||
			   host.section(QLatin1Char('.'), 0, 0).compare(localName, Qt::CaseInsensitive) == 0;
	}
	return address.isLoopback() || localAddresses.contains(address);
}

inline void removeOwnComputers(ComputerControlInterfaceList& computers)
{
	const auto name = QHostInfo::localHostName();
	const auto addresses = QNetworkInterface::allAddresses();
	for (auto it = computers.begin(); it != computers.end();)
	{
		it = isOwnComputerName((*it)->computer().hostName(), name, addresses) ? computers.erase(it) : it + 1;
	}
}
