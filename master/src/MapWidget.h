// SPDX-License-Identifier: GPL-2.0-or-later
// Четыре экрана «Карты кабинетов»: этаж, редактор этажа, кабинет, расстановка ПК.

#pragma once

#include "ComputerControlInterface.h"
#include "Feature.h"
#include <QStackedWidget>
#include <QPixmap>
#include <QSet>
#include <QTimer>

#include "FloorPlan.h"
#include "MapData.h"

class CommandBar;
class Callout;
class FloorCanvas;
class QAction;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSlider;
class RoomCanvas;
class UserConfig;

class MapWidget : public QStackedWidget
{
	Q_OBJECT
public:
	enum Page { OverviewPage, FloorEditorPage, RoomPage, PlacementPage };

	MapWidget(MapData& data, UserConfig& config, QWidget* parent = nullptr);

	// подключения к компьютерам держатся только пока карта на экране
	void setActive(bool active);

	// false, если пользователь не захотел терять несохранённые изменения
	bool leaveEditor();

	void showOverview();
	void showRoom(QUuid location, QUuid computer = {});
	void editFloor();
	void editPlacement(QUuid location);

	// схемы заменены извне («Настройки» → «Загрузить из файла»)
	void reload();
	QString backgroundDirectory() const;
	QImage background(const QString& fileName) const;

	ComputerControlInterfaceList selectedInterfaces() const;

private:
	QWidget* createOverviewPage();
	QWidget* createFloorEditorPage();
	QWidget* createRoomPage();
	QWidget* createPlacementPage();

	void refresh();
	// интерактивные доски кабинета (версия с трансляцией): список берётся у программы трансляции раз в 5 с
	void loadBoards();
	void applyBoards();
	void nextBoardShot();
	QPair<int, int> boardCount(const QString& room) const; // доски кабинета: (в сети, всего) - в счётчиках рядом с ПК		// снимок экрана доски кабинета для карточки на схеме
	void refreshBoardCallout();
	// кабинет, где стоит этот ПК преподавателя (только там на схеме отметка «Преподаватель»): его запись в каталоге Veyon
	// или номер кабинета в имени ПК (Teacher-604 -> 604); пусто - не узнан
	QUuid teacherRoom(QString* name = nullptr) const;
	QUuid findTeacherRoom(QString* name) const;	// подсказка с действиями выбранной доски
	void refreshWatch();
	void refreshOverview();
	void refreshRoom();
	void refreshEditorPanel();
	void refreshUnplaced();
	void setFloorIndex(int index);
	void search(const QString& text);
	void addFloor();
	// команда выбранному ПК открытого кабинета, а без выбора — всем в кабинете
	void runInRoom(const Feature& feature);
	void renameCurrentFloor();
	void deleteCurrentFloor();
	void loadBackground();
	bool saveFloor();
	void savePlacement();
	bool store();

	const FloorRoom* selectedRoom() const;
	QString roomTitle(QUuid location) const;
	void paintRoomComputers(QPainter& painter, const FloorRoom& room, const QRectF& rect);

	MapData& m_data;
	UserConfig& m_config;
	FloorPlan m_plan;
	QList<MapLocation> m_locations;
	mutable QUuid m_teacherRoom;		// кэш teacherRoom(): адаптеры и каталог не перечитываются на каждой перерисовке
	mutable QString m_teacherName;
	mutable qint64 m_teacherRoomAt = 0;
	QHash<QString, QImage> m_backgrounds;
	int m_floor = 0;
	QUuid m_location;
	bool m_active = false;
	bool m_dirty = false;

	// рабочие копии редакторов
	Floor m_editedFloor;
	RoomLayout m_editedLayout;
	RoomLayout m_shownLayout;

	QTimer m_timer;
	class BoardHost* m_boardHost = nullptr;
	QTimer m_boardTimer;
	struct BoardRow
	{
		QString id, name, room, ip, mac;	// id "cfg:<uid>" - доска есть в Configurator, но не привязана
		bool online = false, live = false;
	};
	QList<BoardRow> m_boardRows;
	QHash<QString, QPixmap> m_boardShots;
	QString m_boardSummary;
	QHash<QString, qint64> m_boardShotAt;
	bool m_boardShotBusy = false;
	class Callout* m_boardCallout = nullptr;
	class QLabel* m_boardName = nullptr;
	class QLabel* m_boardState = nullptr;
	class QPushButton* m_boardCast = nullptr;
	class QPushButton* m_boardWake = nullptr;
	class QPushButton* m_boardPower = nullptr;

	// этаж
	FloorCanvas* m_floorCanvas;
	QComboBox* m_floorBox;
	QLineEdit* m_search;
	QPushButton* m_editFloorButton;
	QPushButton* m_renameFloorButton;
	QPushButton* m_deleteFloorButton;
	CommandBar* m_commandBar;
	QPushButton* m_roomScreenshot;
	ComputerControlInterfaceList m_roomInterfaces;
	Callout* m_roomCallout;
	QLabel* m_roomName;
	QLabel* m_roomSummary;
	QPushButton* m_openRoomButton;
	QLabel* m_overviewHint;

	// редактор этажа
	FloorCanvas* m_editorCanvas;
	QPushButton* m_selectTool;
	QPushButton* m_drawTool;
	QPushButton* m_editorChip;
	QLabel* m_editorHint;
	QWidget* m_roomFields;
	QLabel* m_editedRoomName;
	QLineEdit* m_numberEdit;
	QComboBox* m_locationBox;
	QPushButton* m_openPlacementButton;
	QPushButton* m_deleteRoomButton;
	QAction* m_showBackground;
	QSlider* m_transparency;
	QLabel* m_transparencyLabel;

	// кабинет
	RoomCanvas* m_roomCanvas;
	QPushButton* m_backButton;
	QComboBox* m_roomBox;
	QLabel* m_onlineChip;
	QLabel* m_offlineChip;
	QPushButton* m_editPlacementButton;
	Callout* m_computerCallout;
	QLabel* m_computerName;
	QLabel* m_computerState;
	QPushButton* m_viewButton;
	QPushButton* m_controlButton;

	// расстановка
	RoomCanvas* m_placementCanvas;
	QLabel* m_placementSubtitle;
	QWidget* m_seatBox;
	QLabel* m_allPlaced;
	QPushButton* m_placementSelectTool;
	QListWidget* m_unplaced;
	QLabel* m_placementName;
	QPushButton* m_rotateButton;
	QPushButton* m_removeButton;
};
