// SPDX-License-Identifier: GPL-2.0-or-later

#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>

#include "AndroidDevices.h"
#include "BoardAdopt.h"
#include "BoardHost.h"
#include "BoardRegistry.h"
#include "Computer.h"


BoardRegistry& BoardRegistry::instance()
{
	static BoardRegistry* registry = new BoardRegistry; // живёт до выхода из Master
	return *registry;
}


BoardRegistry::BoardRegistry()
{
	if (BoardHost::castOnly() == false || qEnvironmentVariableIsSet("MAPCHECK_NO_BOARDS"))
	{
		return;
	}
	m_host = new BoardHost(this);
	m_timer.setInterval(5000);
	connect(&m_timer, &QTimer::timeout, this, &BoardRegistry::poll);
	connect(m_host, &BoardHost::changed, this, [this]() {
		if (m_host->state().ready && m_timer.isActive() == false)
		{
			m_timer.start();
			poll();
		}
	});
	m_host->begin(false);
}


void BoardRegistry::poll()
{
	m_host->call(QStringLiteral("/api/cast"), {}, [this](const QJsonObject& cast, const QString& error) {
		if (error.isEmpty() == false)
		{
			return;
		}
		QList<Board> boards;
		QString signature;
		for (const auto& value : cast.value(QStringLiteral("devices")).toArray())
		{
			const auto d = value.toObject();
			Board board{d.value(QStringLiteral("dev_id")).toString(), d.value(QStringLiteral("name")).toString(),
						d.value(QStringLiteral("room")).toString(), d.value(QStringLiteral("ip")).toString(),
						normalMac(d.value(QStringLiteral("mac")).toString()), d.value(QStringLiteral("online")).toBool(),
						d.value(QStringLiteral("viewing")).toBool()};
			signature += board.id + board.ip + board.mac + board.room + board.name + (board.online ? QStringLiteral("1") : QStringLiteral("0")) +
						 (board.live ? QStringLiteral("1") : QStringLiteral("0")) + QLatin1Char(';');
			boards.append(board);
		}
		m_boards = boards;
		// вкладка Configurator «Android-устройства»: настройки Veyon прочитаны при запуске Master
		for (const auto& device : AndroidDevices::load())
		{
			const auto mac = normalMac(device.mac);
			if (mac.isEmpty() == false || device.ip.isEmpty() == false)
			{
				m_configured.insert(mac.isEmpty() ? device.ip : mac, {device.ip, device.mac});
			}
		}
		for (auto it = m_configured.cbegin(); it != m_configured.cend(); ++it)
		{
			if (boardFor(it->first, it->second).isEmpty())
			{
				BoardAdopt::tryAdopt(*m_host, it->first, it->second, [this](bool ok) {
					if (ok)
					{
						poll();
					}
				});
			}
		}
		if (signature != m_signature)
		{
			m_signature = signature;
			Q_EMIT changed();
		}
	});
}


QString BoardRegistry::normalMac(const QString& mac)
{
	auto clean = mac.toUpper();
	clean.remove(QRegularExpression(QStringLiteral("[^0-9A-F]")));
	return clean.size() == 12 ? clean : QString();
}


QString BoardRegistry::boardFor(const QString& host, const QString& mac) const
{
	const auto m = normalMac(mac);
	const auto h = host.trimmed();
	for (const auto& board : m_boards)
	{
		if ((m.isEmpty() == false && board.mac == m) || (h.isEmpty() == false && board.ip == h))
		{
			return board.id;
		}
	}
	return {};
}


bool BoardRegistry::isBoard(const QString& name, const QString& host, const QString& mac) const
{
	static const QRegularExpression named(QStringLiteral("^\\s*(доска|board|интерактивн)"), QRegularExpression::CaseInsensitiveOption);
	return named.match(name).hasMatch() || boardFor(host, mac).isEmpty() == false;
}


bool BoardRegistry::isBoard(const Computer& computer) const
{
	const bool board = isBoard(computer.displayName(), computer.hostName(), computer.macAddress());
	if (board && m_host)
	{
		const auto mac = normalMac(computer.macAddress());
		m_configured.insert(mac.isEmpty() ? computer.hostName() : mac, {computer.hostName(), computer.macAddress()});
	}
	return board;
}
