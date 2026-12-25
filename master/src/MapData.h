// SPDX-License-Identifier: GPL-2.0-or-later
// Данные Veyon для карты: кабинеты из каталога, статусы и миниатюры компьютеров.

#pragma once

#include <QImage>
#include <QObject>

#include "ComputerControlInterface.h"
#include "Feature.h"

class VeyonMaster;

struct MapLocation
{
	QUuid uid;
	QString name;
	ComputerList computers;	// ПК с Veyon (без досок)
	ComputerList boards;	// интерактивные доски, заведённые в этом кабинете в Configurator (BoardRegistry)
};

class MapData : public QObject
{
	Q_OBJECT
public:
	explicit MapData(VeyonMaster& master, QObject* parent = nullptr);
	~MapData() override;

	// те же объекты и фильтры, что и в панели «Места и компьютеры»
	QList<MapLocation> locations() const;
	MapLocation location(QUuid uid) const;

	// подключиться к перечисленным компьютерам; остальные свои подключения закрываются
	void watch(const ComputerList& computers, bool thumbnails);

	ComputerControlInterface::Pointer controlInterface(QUuid computer) const;
	// соединения этих компьютеров (тех, что есть)
	ComputerControlInterfaceList interfaces(const ComputerList& computers) const;
	// не закрывать до выхода: блокировка, экзамен и передача идут по соединению, которым отправлены
	void keep(const ComputerControlInterfaceList& computers);
	ComputerControlInterfaceList kept() const
	{
		ComputerControlInterfaceList list;
		list.append(m_kept.values());
		return list;
	}
	virtual ComputerControlInterface::State state(QUuid computer) const;
	virtual QImage thumbnail(QUuid computer) const;

	// картинка карточки в разделе «Компьютеры»: уже с учётом режима видимости Veyon
	virtual QImage screenImage(QUuid computer, const QImage& decoration) const
	{
		Q_UNUSED(computer)
		return decoration;
	}

	// отметить в дереве компьютеров только этот кабинет
	void selectLocation(QUuid location);

	static QString stateText(ComputerControlInterface::State state);
	// вид статуса для MapTheme::status()
	static QString stateKind(ComputerControlInterface::State state);

	// пусто, если функция отключена в настройках Veyon
	Feature remoteFeature(bool control) const;
	bool startRemoteAccess(QUuid computer, bool control);

	// от этого зависит только показ редакторов, это не защита файла настроек; у преподавателя те же права (UserRole.h)
	virtual bool isAdministrator() const
	{
		return m_isAdministrator;
	}

	// кто вошёл на самом деле: для подписи в боковой панели
	bool isWindowsAdministrator() const
	{
		return m_isWindowsAdministrator;
	}

	VeyonMaster& master() const
	{
		return m_master;
	}

private:
	void collect(const QModelIndex& parent, QList<MapLocation>& locations) const;

	VeyonMaster& m_master;
	QHash<QUuid, ComputerControlInterface::Pointer> m_interfaces;
	QHash<QUuid, ComputerControlInterface::Pointer> m_kept;
	bool m_thumbnails = false;
	const bool m_isAdministrator;
	const bool m_isWindowsAdministrator;
};
