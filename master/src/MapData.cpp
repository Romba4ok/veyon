// SPDX-License-Identifier: GPL-2.0-or-later

#include <QAbstractItemModel>

#include "BoardRegistry.h"
#include "ComputerControlListModel.h"
#include "ComputerManager.h"
#include "FeatureManager.h"
#include "AndroidDevices.h"
#include "MapData.h"
#include "NetworkObjectModel.h"
#include "NetworkObject.h"
#include "PlatformCoreFunctions.h"
#include "PlatformPluginInterface.h"
#include "PlatformUserFunctions.h"
#include "UserRole.h"
#include "VeyonMaster.h"


MapData::MapData(VeyonMaster& master, QObject* parent) :
	QObject(parent),
	m_master(master),
	m_isAdministrator(UserRole::hasAdministratorRights()),
	m_isWindowsAdministrator(UserRole::isWindowsAdministrator())
{
}



MapData::~MapData() = default;



QList<MapLocation> MapData::locations() const
{
	QList<MapLocation> locations;
	collect({}, locations);
	return locations;
}



MapLocation MapData::location(QUuid uid) const
{
	const auto all = locations();
	for (const auto& location : all)
	{
		if (location.uid == uid)
		{
			return location;
		}
	}
	return {};
}



void MapData::collect(const QModelIndex& parent, QList<MapLocation>& locations) const
{
	auto model = m_master.computerManager().computerTreeModel();
	if (model->canFetchMore(parent))
	{
		model->fetchMore(parent);
	}

	for (int row = 0; row < model->rowCount(parent); ++row)
	{
		const auto index = model->index(row, 0, parent);
		const auto type = NetworkObject::Type(model->data(index, NetworkObjectModel::TypeRole).toInt());
		if (NetworkObject::isContainer(type) == false)
		{
			continue;
		}

		if (model->canFetchMore(index))
		{
			model->fetchMore(index);
		}

		MapLocation location{model->data(index, NetworkObjectModel::UidRole).toUuid(),
							 model->data(index, NetworkObjectModel::NameRole).toString(), {}};

		for (int child = 0; child < model->rowCount(index); ++child)
		{
			const auto computer = model->index(child, 0, index);
			if (NetworkObject::Type(model->data(computer, NetworkObjectModel::TypeRole).toInt()) == NetworkObject::Type::Host)
			{
				const Computer entry(model->data(computer, NetworkObjectModel::UidRole).toUuid(),
									 model->data(computer, NetworkObjectModel::NameRole).toString(),
									 model->data(computer, NetworkObjectModel::HostAddressRole).toString(),
									 model->data(computer, NetworkObjectModel::MacAddressRole).toString(), location.name);
				// доска, заведённая в Configurator как ПК: не компьютер с Veyon
				(BoardRegistry::instance().isBoard(entry) ? location.boards : location.computers).append(entry);
			}
		}
		// доски с вкладки Configurator «Android-устройства» (отдельно от ПК)
		for (const auto& device : AndroidDevices::load())
		{
			if (device.location == location.uid)
			{
				location.boards.append(Computer(device.uid, device.name, device.ip, device.mac, location.name));
			}
		}

		locations.append(location);
		collect(index, locations);
	}
}



static QModelIndex findIndex(QAbstractItemModel* model, QUuid uid, const QModelIndex& parent = {})
{
	for (int row = 0; row < model->rowCount(parent); ++row)
	{
		const auto index = model->index(row, 0, parent);
		if (model->data(index, NetworkObjectModel::UidRole).toUuid() == uid)
		{
			return index;
		}
		const auto found = findIndex(model, uid, index);
		if (found.isValid())
		{
			return found;
		}
	}
	return {};
}



void MapData::selectLocation(QUuid location)
{
	// locations() подгружает всё дерево, иначе отметка не дойдёт до компьютеров
	locations();

	auto model = m_master.computerManager().computerTreeModel();
	for (int row = 0; row < model->rowCount(); ++row)
	{
		model->setData(model->index(row, 0), Qt::Unchecked, Qt::CheckStateRole);
	}

	const auto index = findIndex(model, location);
	if (index.isValid())
	{
		model->setData(index, Qt::Checked, Qt::CheckStateRole);
	}
}



void MapData::watch(const ComputerList& computers, bool thumbnails)
{
	const auto mode = thumbnails ? ComputerControlInterface::UpdateMode::Monitoring
								 : ComputerControlInterface::UpdateMode::FeatureControlOnly;

	// veyon-core выключает кадры в FeatureControlOnly и обратно не включает — нужно новое соединение
	if (thumbnails && m_thumbnails == false)
	{
		m_interfaces.clear();
	}
	m_thumbnails = thumbnails;

	QHash<QUuid, ComputerControlInterface::Pointer> interfaces;
	for (const auto& computer : computers)
	{
		const auto uid = computer.networkObjectUid();

		// компьютер, отмеченный на экране «Компьютеры», уже подключён — второе соединение не нужно
		bool monitored = false;
		const auto& existing = m_master.computerControlListModel().computerControlInterfaces();
		for (const auto& controlInterface : existing)
		{
			monitored = monitored || controlInterface->computer().networkObjectUid() == uid;
		}
		if (monitored || m_kept.contains(uid))
		{
			continue;
		}

		auto controlInterface = m_interfaces.value(uid);
		if (controlInterface.isNull())
		{
			controlInterface = ComputerControlInterface::Pointer::create(computer);
			controlInterface->start(QSize(320, 180), mode);
		}
		else
		{
			controlInterface->setUpdateMode(mode);
		}
		interfaces[uid] = controlInterface;
	}

	m_interfaces = interfaces;
}



ComputerControlInterface::Pointer MapData::controlInterface(QUuid computer) const
{
	const auto& monitored = m_master.computerControlListModel().computerControlInterfaces();
	for (const auto& controlInterface : monitored)
	{
		if (controlInterface->computer().networkObjectUid() == computer)
		{
			return controlInterface;
		}
	}

	const auto held = m_kept.value(computer);
	return held ? held : m_interfaces.value(computer);
}



ComputerControlInterfaceList MapData::interfaces(const ComputerList& computers) const
{
	ComputerControlInterfaceList result;
	for (const auto& computer : computers)
	{
		const auto connection = controlInterface(computer.networkObjectUid());
		if (connection)
		{
			result.append(connection);
		}
	}
	return result;
}



void MapData::keep(const ComputerControlInterfaceList& computers)
{
	for (const auto& computer : computers)
	{
		const auto uid = computer->computer().networkObjectUid();
		if (m_interfaces.value(uid) == computer)
		{
			m_kept[uid] = m_interfaces.take(uid);
		}
	}
}



ComputerControlInterface::State MapData::state(QUuid computer) const
{
	const auto connection = controlInterface(computer);
	return connection ? connection->state() : ComputerControlInterface::State::Disconnected;
}



QImage MapData::thumbnail(QUuid computer) const
{
	const auto connection = controlInterface(computer);
	if (connection.isNull() || connection->hasValidFramebuffer() == false)
	{
		return {};
	}

	const auto scaled = connection->scaledFramebuffer();
	return scaled.isNull() ? connection->framebuffer() : scaled;
}



QString MapData::stateText(ComputerControlInterface::State state)
{
	switch (state)
	{
	case ComputerControlInterface::State::Connected: return QStringLiteral("В сети");
	case ComputerControlInterface::State::Connecting: return QStringLiteral("Подключение…");
	case ComputerControlInterface::State::AccessControlFailed: return QStringLiteral("Доступ запрещён");
	case ComputerControlInterface::State::AuthenticationFailed: return QStringLiteral("Ошибка входа");
	case ComputerControlInterface::State::ServerNotRunning: return QStringLiteral("Veyon не запущен");
	case ComputerControlInterface::State::HostNameResolutionFailed: return QStringLiteral("Имя не найдено");
	case ComputerControlInterface::State::ConnectionFailed: return QStringLiteral("Ошибка подключения");
	default: return QStringLiteral("Не в сети");
	}
}



QString MapData::stateKind(ComputerControlInterface::State state)
{
	switch (state)
	{
	case ComputerControlInterface::State::Connected: return QStringLiteral("online");
	case ComputerControlInterface::State::Connecting: return QStringLiteral("waiting");
	case ComputerControlInterface::State::AccessControlFailed:
	case ComputerControlInterface::State::AuthenticationFailed:
	case ComputerControlInterface::State::ServerNotRunning:
	case ComputerControlInterface::State::HostNameResolutionFailed:
	case ComputerControlInterface::State::ConnectionFailed: return QStringLiteral("failed");
	default: return QStringLiteral("offline");
	}
}



Feature MapData::remoteFeature(bool control) const
{
	const auto uid = Feature::Uid(control ? QStringLiteral("ca00ad68-1709-4abe-85e2-48dff6ccf8a2")
										  : QStringLiteral("a18e545b-1321-4d4e-ac34-adc421c6e9c8"));
	// features() уже не содержит отключённых администратором функций
	for (const auto& feature : m_master.features())
	{
		if (feature.uid() == uid)
		{
			return feature;
		}
	}
	return Feature{};
}



bool MapData::startRemoteAccess(QUuid computer, bool control)
{
	const auto feature = remoteFeature(control);
	const auto connection = controlInterface(computer);
	if (feature.isValid() == false || connection.isNull())
	{
		return false;
	}

	// плагин RemoteAccess берёт компьютер из master.selectedComputerControlInterfaces()
	VeyonCore::featureManager().startFeature(m_master, feature, {connection});
	return true;
}
