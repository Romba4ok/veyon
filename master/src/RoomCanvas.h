// SPDX-License-Identifier: GPL-2.0-or-later
// Кабинет: миниатюры экранов в расстановке или редактор расстановки.

#pragma once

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

	// карточка выбранного компьютера вместе с подписью, в координатах виджета
	QRectF selectedRect() const;

	bool hasSelection() const
	{
		return m_computer.isNull() == false || m_desk >= 0;
	}
	void rotateSelected();
	void removeSelected();
	void placeComputer(QUuid computer, QPointF roomPoint);

	QPointF toWidget(QPointF roomPoint) const;
	QPointF toRoom(QPointF widgetPoint) const;

Q_SIGNALS:
	void selectionChanged();
	void computerActivated();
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

	void paintWalls(QPainter& painter);
	void paintThumbnail(QPainter& painter, const Computer& computer, const QRectF& card, bool selected);
	void paintSeat(QPainter& painter, const QString& name, bool online, const Seat& seat, bool selected);

	MapData& m_data;
	const bool m_editable;
	RoomLayout* m_layout = nullptr;
	ComputerList m_computers;
	Tool m_tool = Tool::Select;
	bool m_snap = true;
	double m_zoom = 1;
	QUuid m_computer;
	int m_desk = -1;
	bool m_dragging = false;
	QPointF m_dragOffset;
	QUuid m_hover;
	QHash<QUuid, double> m_lift;
	mutable QHash<QUuid, QRectF> m_cards;
	mutable QString m_cardsKey;
};
