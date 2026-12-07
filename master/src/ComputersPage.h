// SPDX-License-Identifier: GPL-2.0-or-later
// Раздел «Компьютеры»: новое оформление вокруг прежней сетки мониторинга Veyon.

#pragma once

#include <QPointer>
#include <QTimer>
#include <QWidget>

#include "ComputerControlInterface.h"
#include "Feature.h"

class CommandBar;
class ComputerMonitoringWidget;
class QAction;
class MapData;
class QAbstractButton;
class QComboBox;
class QLineEdit;
class QMenu;
class QPushButton;
class QStackedWidget;

class ComputersPage : public QWidget
{
	Q_OBJECT
public:
	// controls — скрытая строка состояния с прежними элементами управления
	ComputersPage(MapData& data, ComputerMonitoringWidget* view, QWidget* content, QWidget* controls,
				  QWidget* parent = nullptr);
	// действия карточки лежат внутри сетки, а она переживает эту страницу
	~ComputersPage() override
	{
		delete m_cardActions;
	}

	// пределы ручного размера миниатюр, общие с «Настройками»
	static constexpr int MinimumCardSize = 130;
	static constexpr int MaximumCardSize = 600;

	void refresh();

	// выделенные компьютеры, а если ничего не выделено — все показанные
	void run(const Feature& feature);

protected:
	bool eventFilter(QObject* object, QEvent* event) override;

private:
	QWidget* createFilterRow();
	QWidget* createEmptyState();
	QWidget* createNoResults();
	QWidget* createBottomBar();
	void createCardActions();

	// «Просмотр» и «Управление» на единственной выделенной карточке
	void placeCardActions();
	void resetFilters();

	void fillSizeMenu(QMenu* menu);
	Feature feature(const char* name) const;
	void refreshRooms();
	void refreshActions();

	template<class T>
	T* control(const char* name) const;

	MapData& m_data;
	ComputerMonitoringWidget* m_view;
	QWidget* m_controls;
	QTimer m_timer;
	QStringList m_roomItems;

	QWidget* m_filterRow;
	CommandBar* m_bar;
	QWidget* m_bottom;
	QComboBox* m_roomBox;
	QLineEdit* m_search;
	QPushButton* m_filterButton;
	QList<QAction*> m_filters;
	QStackedWidget* m_stack;
	QWidget* m_empty;
	QWidget* m_noResults;
	QWidget* m_content;
	QPointer<QWidget> m_cardActions;
	QPushButton* m_viewButton;
	QPushButton* m_controlButton;
	QPushButton* m_screenshotButton;
};
