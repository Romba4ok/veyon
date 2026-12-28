// SPDX-License-Identifier: GPL-2.0-or-later
// Трансляция на доски: ПК включает показ своего экрана на привязанных досках. Один и тот же список — окном «Показать мой
// экран» в разделе «Android-устройства» и отдельной страницей «Трансляция» в версии только для показа. Команды доскам шлёт программа трансляции
// (caspian-host.exe или прежняя CaspianScreen.exe) через свой локальный API /api/cast; закрытие окна показ не останавливает.

#pragma once

#include <QDialog>
#include <QHash>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <QWidget>

#include "BoardHost.h"
#include "MapData.h"

class BoardShot;
class MapData;
class QCheckBox;
class QTreeWidget;
class QTreeWidgetItem;
class QFrame;
class QGridLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QVBoxLayout;


class BoardCastPanel : public QWidget
{
	Q_OBJECT
public:
	// boards — dev_id досок, выбранных заранее: показ на них начинается сразу; page — страница боковой панели
	// (доски добавляют в Configurator, здесь только «Привязать» заведённые там), иначе содержимое окна (с кнопкой «Закрыть»)
	// data — кабинеты Veyon: на странице доски разбиты по кабинетам, как «Компьютеры» (без него — общий список)
	BoardCastPanel(const QStringList& boards, bool page, QWidget* parent = nullptr, MapData* data = nullptr);

signals:
	void closeRequested();

protected:
	void showEvent(QShowEvent* event) override;
	void hideEvent(QHideEvent* event) override;
	void resizeEvent(QResizeEvent* event) override;

private:
	struct Row
	{
		QWidget* widget = nullptr;
		QCheckBox* check = nullptr;
		QLabel* state = nullptr;
		QLabel* room = nullptr;
		BoardShot* thumb = nullptr;	// миниатюра экрана доски (вид «Плитки»)
		QStringList perms;
		QString name, roomName;
		bool selectable = false;
		bool live = false;	// показывает экран этого ПК: снимок её экрана - снова этот экран, не снимаем
		QPushButton* roomButton = nullptr;	// выбор кабинета - только если доска не заведена в Configurator
		qint64 shotAt = 0;
	};

	void refresh();
	void apply(const QJsonObject& cast);
	void command(const QString& path, const QByteArray& body);
	void start(const QStringList& boards);
	void updateApp(const QStringList& boards); // «Обновить приложение»: доски сами скачивают APK с этого ПК
	void updateButtons();
	QStringList checked() const;
	QStringList shown() const;
	void relayout();						// фильтр по кабинету и поиску, плитки или список, заголовки кабинетов
	void refreshTree();						// слева, как в «Компьютерах»: кабинеты и доски в них с отметками
	bool matches(const Row& row) const;
	void nextThumbnail();
	void chooseRoom(const QString& id, QWidget* anchor);
	QStringList roomNames() const;

	BoardHost m_host;
	QTimer m_timer;
	QStringList m_wanted;	// ещё не запущенные из выбранных заранее
	QHash<QString, Row> m_rows;
	QSet<QString> m_active;
	QLabel* m_note;
	QFrame* m_controlBanner;
	QLabel* m_controlText;
	QFrame* m_pairBanner = nullptr;	// доски из Configurator, ещё не привязанные к этому ПК, и «Привязать»
	QLabel* m_pairText = nullptr;
	QGridLayout* m_list;
	MapData* m_data;
	QList<MapLocation> m_locations;
	qint64 m_locationsAt = 0;
	QTreeWidget* m_rooms = nullptr;	// кабинеты слева: выбор кабинета и отметки досок
	QString m_room;				// показанный кабинет: пусто - все, NoRoom - без кабинета
	QString m_treeKey;			// состав дерева: перестраивается только при изменении
	bool m_treeSync = false;
	QLineEdit* m_search = nullptr;
	QPushButton* m_tilesButton = nullptr;
	QScrollArea* m_scroll = nullptr;
	QList<QWidget*> m_headers;
	QTimer m_shotTimer;
	bool m_tiles = true;
	bool m_shotBusy = false;
	int m_columns = 0;
	QPushButton* m_start;
	QPushButton* m_stop;
	QPushButton* m_update;
	QPushButton* m_power = nullptr; // выключить отмеченные доски (страница «Трансляция»)
	QPushButton* m_reboot = nullptr;
	QPushButton* m_wake = nullptr;
	QCheckBox* m_selectAll = nullptr;	// общая панель сверху, как в «Компьютерах»
	QLabel* m_counter = nullptr;
	QString m_updateVersion; // версия APK, которую раздаёт этот ПК; пусто — раздавать нечего
	int m_updateBuild = 0;
	QHash<QString, QPair<qint64, QString>> m_updateNotes; // dev_id -> (когда, итог обновления): показывается 2 минуты
	bool m_refreshing = false;
	bool m_busy = false;
	bool m_started = false;
};


class BoardCastDialog : public QDialog
{
public:
	BoardCastDialog(const QStringList& boards, QWidget* parent = nullptr);
};
