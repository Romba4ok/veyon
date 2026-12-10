// SPDX-License-Identifier: GPL-2.0-or-later
// Боковая панель и переключение разделов: карта кабинетов, компьютеры, настройки.

#pragma once

#include <QWidget>

#include "ComputerControlInterface.h"

class ComputerMonitoringWidget;
class ComputersPage;
class MapData;
class SettingsPage;
class MapWidget;
class QButtonGroup;
class QStackedWidget;
class VeyonMaster;

class MasterShell : public QWidget
{
	Q_OBJECT
public:
	enum Section { MapSection, ComputersSection, SettingsSection };

	// view, content и controls — сетка, панели и скрытые элементы управления прежнего Veyon Master;
	// data можно подменить в проверке
	MasterShell(VeyonMaster& master, ComputerMonitoringWidget* view, QWidget* content, QWidget* controls,
				MapData* data = nullptr, QWidget* parent = nullptr);

	ComputersPage* computers() const
	{
		return m_computers;
	}

	SettingsPage* settings() const
	{
		return m_settings;
	}

	void showSection(Section section);

	MapWidget* map() const
	{
		return m_map;
	}

	// true, если выбранные компьютеры нужно брать с карты, а не из сетки мониторинга
	bool isMapShown() const;
	ComputerControlInterfaceList mapSelection() const;

	bool canClose();

	// соединения карты, по которым уходили команды
	ComputerControlInterfaceList keptComputers() const;

protected:
	void resizeEvent(QResizeEvent* event) override;

private:
	QWidget* createSidebar();

	VeyonMaster& m_master;
	MapData* m_data;
	MapWidget* m_map;
	ComputersPage* m_computers;
	SettingsPage* m_settings;
	QStackedWidget* m_pages;
	QButtonGroup* m_navigation;
	QWidget* m_sidebar = nullptr;
};
