// SPDX-License-Identifier: GPL-2.0-or-later
// Панель команд: выбор и шесть групп. Общая для «Компьютеров» и открытого кабинета на карте.

#pragma once

#include <functional>

#include <QFrame>

#include "ComputerControlInterface.h"
#include "Feature.h"

class FlowRow;
class MapData;
class QAction;
class QCheckBox;
class QLabel;
class QMenu;
class QPushButton;
class VeyonMaster;

class CommandBar : public QFrame
{
public:
	// кому уходят команды: выделенные, а без выделения — все показанные
	struct Source
	{
		std::function<ComputerControlInterfaceList()> selected;
		std::function<ComputerControlInterfaceList()> shown;
		std::function<void(const Feature&)> run;
		std::function<void()> clearSelection;
		// пусто — выбирать все сразу здесь нельзя
		std::function<void()> selectAll;
		// счётчик без выделения
		std::function<QString(int shown)> idleText;
		// без выделения режим берётся общий, из Veyon Master
		bool followsMasterMode = false;
	};

	CommandBar(MapData& data, const Source& source);

	void refresh();
	// окно просмотра одного ПК: без выбора, состояние берётся у самого соединения
	void setSingleComputer(const ComputerControlInterface::Pointer& computer, const QString& caption);
	static QIcon iconForFeature(const Feature& feature);
	// название пункта, который завершает идущий режим
	static QString activeTitle(const Feature& feature);
	// ещё одна кнопка после групп
	void addButton(QPushButton* button);

	// сколько из этих компьютеров в сети
	static int connectedCount(const MapData& data, const ComputerControlInterfaceList& computers);
	// как кнопка сетки Veyon: режим выключает остальные, повторный выбор выключает его самого
	static void runOn(VeyonMaster& master, const Feature& feature, const ComputerControlInterfaceList& computers);

private:
	void fillGroup(QMenu* menu, int group);
	QAction* addFeature(QMenu* menu, const Feature& feature);
	void addSubFeatures(QMenu* menu, const Feature& feature);

	// команды группы, разбитые разделителями; пустой список — группу не показывать
	QList<FeatureList> groupSections(int group) const;
	ComputerControlInterfaceList targets() const;
	bool isModeActive() const;
	bool isActive(const Feature& feature) const;
	bool isAvailable(const Feature& feature, int online) const;
	Feature feature(const QString& name) const;

	MapData& m_data;
	const Source m_source;
	QCheckBox* m_selection;
	QLabel* m_counter;
	FlowRow* m_commands;
	QList<QPushButton*> m_groups;
	QPushButton* m_block = nullptr;
	QPushButton* m_cleanup = nullptr;
	QPushButton* m_panel;
	QPushButton* m_update = nullptr;
	QPushButton* m_console = nullptr;
	ComputerControlInterface::Pointer m_single;
	QString m_singleCaption;
};
