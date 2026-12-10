// SPDX-License-Identifier: GPL-2.0-or-later
// План этажа: просмотр кабинетов и редактирование их границ.

#pragma once

#include <QImage>
#include <QWidget>

#include <functional>

#include "FloorPlan.h"

class FloorCanvas : public QWidget
{
	Q_OBJECT
public:
	enum class Mode { View, Select, Draw };

	explicit FloorCanvas(QWidget* parent = nullptr);

	// floor принадлежит вызывающему и должен жить, пока не передан другой
	void setFloor(Floor* floor, const QImage& background);

	void setMode(Mode mode);
	// сетка: точки на плане и привязка к ним
	void setSnap(bool snap)
	{
		m_snap = snap;
		update();
	}

	int selected() const
	{
		return m_selected;
	}
	void setSelected(int index);
	void removeSelected();

	void zoom(double factor);

	// выбранный кабинет в координатах виджета; пусто, если ничего не выбрано
	QRectF selectedRect() const;

	// рисует значки компьютеров внутри кабинета (координаты экрана)
	std::function<void(QPainter&, const FloorRoom&, const QRectF&)> drawContent;

	QRectF toWidget(const QRectF& rect) const;
	QPointF toPlan(QPointF point) const;

Q_SIGNALS:
	void selectionChanged();
	void roomActivated();
	void changed();
	// выбранный кабинет мог переместиться на экране
	void viewChanged();

protected:
	void paintEvent(QPaintEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void mouseMoveEvent(QMouseEvent* event) override;
	void mouseReleaseEvent(QMouseEvent* event) override;
	void mouseDoubleClickEvent(QMouseEvent* event) override;
	void wheelEvent(QWheelEvent* event) override;
	void keyPressEvent(QKeyEvent* event) override;
	void leaveEvent(QEvent* event) override;
	void resizeEvent(QResizeEvent* event) override;

private:
	double scale() const;
	QPointF origin() const;
	QList<QPointF> handles(const QRectF& rect) const;
	int roomAt(QPointF planPoint) const;
	double snapped(double value) const;

	Floor* m_floor = nullptr;
	QImage m_background;
	Mode m_mode = Mode::View;
	bool m_snap = false;
	int m_selected = -1;
	double m_zoom = 1;
	QPointF m_pan;

	enum class Drag { None, Pan, Move, Resize, Draw };
	Drag m_drag = Drag::None;
	int m_handle = -1;
	QPointF m_dragStart;
	QPointF m_panStart;
	int m_hover = -1;
	QRectF m_rectStart;
};
