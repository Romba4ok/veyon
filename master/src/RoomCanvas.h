// SPDX-License-Identifier: GPL-2.0-or-later
// Кабинет: миниатюры экранов в расстановке или редактор расстановки.

#pragma once

#include <QPixmap>
#include <QSet>
#include <QWidget>

#include "FloorPlan.h"
#include "MapData.h"

class RoomCanvas : public QWidget
{
	Q_OBJECT
public:
	enum class Tool { Select, Desk, Door };

	static constexpr const char* ComputerMimeType = "application/x-veyon-computer";

	RoomCanvas(MapData& data, bool editable, QWidget* parent = nullptr);

	// layout принадлежит вызывающему и должен жить, пока не передан другой
	void setRoom(RoomLayout* layout, const ComputerList& computers);

	// интерактивные доски кабинета (их кабинет выбирают в «Трансляции»): рисуются у стены, в редакторе их двигают,
	// в кабинете щелчок открывает «Экран доски»
	struct BoardMark
	{
		QString id, name;
		bool live = false;		// показывает экран этого ПК
		bool online = false;	// приложение на доске отвечает
		QPixmap screen;			// снимок экрана доски (пусто - не получен или доска показывает этот ПК)
		bool teacher = false;	// не доска, а компьютер преподавателя: только место на плане, без действий
	};
	// ключ места компьютера преподавателя в RoomLayout::boards
	static QString teacherId()
	{
		return QStringLiteral("teacher");
	}
	// стол преподавателя: сохранённый или у стены с доской (напротив двери), лицом к ученикам; нужен и схеме этажа
	static Seat teacherSeat(const RoomLayout* layout);
	void setBoards(const QList<BoardMark>& boards);
	QString selectedBoard() const
	{
		return m_board;
	}
	// место выбранной доски в координатах виджета (для подсказки с действиями)
	QRectF selectedBoardRect() const;

	void setTool(Tool tool)
	{
		m_tool = tool;
	}
	// сетка: точки на плане и привязка к ним
	void setSnap(bool snap)
	{
		m_snap = snap;
		update();
	}
	void zoom(double factor);

	QUuid selectedComputer() const
	{
		return m_computer;
	}
	void selectComputer(QUuid computer);
	// все компьютеры кабинета сразу (кнопка «выбрать все» на панели команд)
	void selectAllComputers();
	// выбранные: все, если выбраны все, иначе один
	QList<QUuid> selectedComputers() const;

	// карточка выбранного компьютера вместе с подписью, в координатах виджета
	QRectF selectedRect() const;

	bool hasSelection() const
	{
		return m_computer.isNull() == false || m_desk >= 0 || (m_editable && m_board.isEmpty() == false);
	}
	void rotateSelected();
	void removeSelected();
	void placeComputer(QUuid computer, QPointF roomPoint);

	QPointF toWidget(QPointF roomPoint) const;
	QPointF toRoom(QPointF widgetPoint) const;

Q_SIGNALS:
	void selectionChanged();
	void computerActivated();
	void boardActivated(const QString& id);
	void changed();
	void viewChanged();

protected:
	void paintEvent(QPaintEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void mouseMoveEvent(QMouseEvent* event) override;
	void mouseReleaseEvent(QMouseEvent* event) override;
	void mouseDoubleClickEvent(QMouseEvent* event) override;
	void keyPressEvent(QKeyEvent* event) override;
	void leaveEvent(QEvent* event) override;
	void resizeEvent(QResizeEvent* event) override;
	void dragEnterEvent(QDragEnterEvent* event) override;
	void dragMoveEvent(QDragMoveEvent* event) override;
	void dropEvent(QDropEvent* event) override;

private:
	// кабинет растянут по всему виджету, поэтому масштабы по осям разные; предметы берут меньший
	QSizeF axisScale() const;
	double scale() const;
	QPointF origin() const;
	// карточки кабинета в координатах виджета: самые крупные, при которых не перекрываются
	const QHash<QUuid, QRectF>& cards() const;
	QHash<QUuid, Seat> seats() const;
	// стол в редакторе: размер, насколько он ужат из-за соседей, и место на экране
	QSizeF seatSize(const Seat& seat) const;
	double fit(const Seat& seat) const;
	QRectF seatRect(const Seat& seat) const;
	QPointF placementPoint(QPointF roomPoint) const;
	QUuid computerAt(QPointF widgetPoint) const;
	int deskAt(QPointF widgetPoint) const;
	bool isOccupied(const Seat& desk) const;
	void moveDoor(QPointF roomPoint);
	Seat boardSeat(const QString& id) const;	// место доски: сохранённое или у стены напротив двери
	QRectF boardRect(const Seat& seat, bool teacher = false) const;	// в редакторе
	QRectF boardBox(const QString& id) const;	// место карточки доски на экране (в кабинете - из cards())
	bool isTeacher(const QString& id) const;
	QString boardAt(QPointF widgetPoint) const;
	void paintBoards(QPainter& painter);

	void paintWalls(QPainter& painter);
	void paintThumbnail(QPainter& painter, const Computer& computer, const QRectF& card, bool selected);
	void paintSeat(QPainter& painter, const QString& name, bool online, const Seat& seat, bool selected, bool teacher = false);
	void paintTeacher(QPainter& painter, const QString& name, const QRectF& card);	// в кабинете: карточка как у ПК, без экрана

	MapData& m_data;
	const bool m_editable;
	RoomLayout* m_layout = nullptr;
	ComputerList m_computers;
	Tool m_tool = Tool::Select;
	bool m_snap = true;
	double m_zoom = 1;
	QUuid m_computer;
	QSet<QUuid> m_multi; // выбор сразу всех компьютеров; щелчок по одному возвращает одиночный выбор
	int m_desk = -1;
	bool m_dragging = false;
	QPointF m_dragOffset;
	QUuid m_hover;
	QHash<QUuid, double> m_lift;
	mutable QHash<QUuid, QRectF> m_cards;
	mutable QString m_cardsKey;
	mutable QHash<QString, QRectF> m_boardCards;	// доски и компьютер преподавателя в кабинете: ПК их обходят
	QList<BoardMark> m_boards;
	QString m_board;		// выбранная (в редакторе - перетаскиваемая) доска
	bool m_boardDrag = false;
	QString m_boardHover;
};
