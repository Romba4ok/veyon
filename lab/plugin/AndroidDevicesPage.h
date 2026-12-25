// SPDX-License-Identifier: GPL-2.0-or-later
// Вкладка Veyon Configurator «Android-устройства»: интерактивные доски отдельно от компьютеров - название, кабинет
// (из «Кабинетов и компьютеров»), MAC и, по желанию, IP. Хранится в Lab/AndroidDevices (master/src/AndroidDevices.h),
// Master по этому списку сам привязывает доски по ключу Veyon. Кнопка переносит сюда доски, заведённые раньше среди ПК.
#pragma once

#include "ConfigurationPage.h"

#include <QList>
#include <QPair>
#include <QUuid>

class QLabel;
class QPushButton;
class QTableWidget;

class AndroidDevicesPage : public ConfigurationPage
{
	Q_OBJECT
public:
	explicit AndroidDevicesPage(QWidget* parent = nullptr);

	void resetWidgets() override;
	void connectWidgetsToProperties() override {}
	void applyConfiguration() override {}

private:
	void fill();
	void store();				// таблица -> настройки (Configurator включит «Применить»)
	void addDevice();
	void removeDevice();
	void migrate();				// доски из «Кабинетов и компьютеров» -> сюда
	int boardsAmongComputers() const;
	QList<QPair<QUuid, QString>> locations() const;

	QTableWidget* m_table;
	QPushButton* m_migrate;
	QLabel* m_hint;
	bool m_filling = false;
};
