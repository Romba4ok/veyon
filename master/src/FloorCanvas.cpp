// SPDX-License-Identifier: GPL-2.0-or-later

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>

#include <cmath>

#include "FloorCanvas.h"
#include "MapTheme.h"


static constexpr double GridStep = 20;
static constexpr double MinimumRoomWidth = 40;
static constexpr double MinimumRoomHeight = 30;


FloorCanvas::FloorCanvas(QWidget* parent) :
	QWidget(parent)
{
	setMouseTracking(true);
	setMinimumSize(360, 260);
	setFocusPolicy(Qt::StrongFocus);
	setMouseTracking(true);
}



void FloorCanvas::setFloor(Floor* floor, const QImage& background)
{
	m_floor = floor;
	m_background = background;
	m_selected = -1;
	m_drag = Drag::None;
	update();
	Q_EMIT viewChanged();
}



void FloorCanvas::setMode(Mode mode)
{
	m_mode = mode;
	setCursor(mode == Mode::Draw ? Qt::CrossCursor : Qt::ArrowCursor);
	update();
}



void FloorCanvas::setSelected(int index)
{
	if (m_floor == nullptr || index >= m_floor->rooms.size())
	{
		index = -1;
	}
	if (index != m_selected)
	{
		m_selected = index;
		update();
		Q_EMIT selectionChanged();
	}
}



void FloorCanvas::removeSelected()
{
	if (m_floor && m_mode != Mode::View && m_selected >= 0 && m_selected < m_floor->rooms.size())
	{
		m_floor->rooms.removeAt(m_selected);
		m_selected = -1;
		m_drag = Drag::None;
		update();
		Q_EMIT selectionChanged();
		Q_EMIT changed();
	}
}



void FloorCanvas::zoom(double factor)
{
	m_zoom = qBound(0.5, m_zoom * factor, 4.0);
	if (m_zoom <= 1)
	{
		m_pan = {};
	}
	update();
	Q_EMIT viewChanged();
}



QRectF FloorCanvas::selectedRect() const
{
	return m_floor && m_selected >= 0 && m_selected < m_floor->rooms.size() ? toWidget(m_floor->rooms[m_selected].rect)
																		   : QRectF();
}



double FloorCanvas::scale() const
{
	return m_zoom * std::min((width() - 24) / FloorPlan::FloorWidth, (height() - 24) / FloorPlan::FloorHeight);
}



QPointF FloorCanvas::origin() const
{
	return QPointF((width() - FloorPlan::FloorWidth * scale()) / 2, (height() - FloorPlan::FloorHeight * scale()) / 2) + m_pan;
}



QRectF FloorCanvas::toWidget(const QRectF& rect) const
{
	return {origin() + rect.topLeft() * scale(), rect.size() * scale()};
}



QPointF FloorCanvas::toPlan(QPointF point) const
{
	return (point - origin()) / scale();
}



QList<QPointF> FloorCanvas::handles(const QRectF& r) const
{
	// по часовой стрелке, начиная с левого верхнего угла
	return {r.topLeft(), {r.center().x(), r.top()}, r.topRight(), {r.right(), r.center().y()},
			r.bottomRight(), {r.center().x(), r.bottom()}, r.bottomLeft(), {r.left(), r.center().y()}};
}



int FloorCanvas::roomAt(QPointF planPoint) const
{
	if (m_floor)
	{
		for (int i = int(m_floor->rooms.size()) - 1; i >= 0; --i)
		{
			if (m_floor->rooms[i].rect.contains(planPoint))
			{
				return i;
			}
		}
	}
	return -1;
}



double FloorCanvas::snapped(double value) const
{
	return m_snap ? std::round(value / GridStep) * GridStep : value;
}



void FloorCanvas::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing);
	p.setRenderHint(QPainter::SmoothPixmapTransform);

	p.setPen(MapTheme::Border);
	p.setBrush(MapTheme::Surface);
	p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 22, 22);

	if (m_floor == nullptr)
	{
		return;
	}

	if (m_mode != Mode::View && m_snap)
	{
		p.setPen(QPen(MapTheme::Wall, 2));
		const auto step = GridStep * scale();
		for (double x = std::fmod(origin().x(), step); x < width(); x += step)
		{
			for (double y = std::fmod(origin().y(), step); y < height(); y += step)
			{
				p.drawPoint(QPointF(x, y));
			}
		}
	}

	if (m_floor->showBackground && m_background.isNull() == false)
	{
		const auto area = toWidget({0, 0, FloorPlan::FloorWidth, FloorPlan::FloorHeight});
		const auto size = QSizeF(m_background.size()).scaled(area.size(), Qt::KeepAspectRatio);
		p.setOpacity(1.0 - m_floor->transparency / 100.0);
		p.drawImage(QRectF(area.center() - QPointF(size.width() / 2, size.height() / 2), size), m_background);
		p.setOpacity(1);
	}

	const auto hasBackground = m_floor->showBackground && m_background.isNull() == false;

	for (int i = 0; i < m_floor->rooms.size(); ++i)
	{
		const auto& room = m_floor->rooms[i];
		const auto r = toWidget(room.rect);
		const auto selected = i == m_selected;

		if (selected || i == m_hover)
		{
			auto fill = selected ? MapTheme::Primary : MapTheme::TextSecondary;
			fill.setAlpha(selected ? 28 : 18);
			p.setPen(QPen(selected ? MapTheme::Primary : MapTheme::Offline, 2));
			p.setBrush(fill);
		}
		else
		{
			p.setPen(QPen(MapTheme::Wall, hasBackground ? 1 : 2.5));
			auto fill = MapTheme::Surface;
			fill.setAlpha(hasBackground ? 40 : 255);
			p.setBrush(fill);
		}
		p.drawRoundedRect(r, 10, 10);

		const auto font = MapTheme::headingFont(this->font(), qBound(11, int(r.height() / 6), 24));

		// на карте номер занимает полосу сверху, значки компьютеров — всё остальное
		auto label = r;
		if (drawContent)
		{
			label.setHeight(font.pixelSize() + 10);
			drawContent(p, room, r.adjusted(0, label.height(), 0, 0));
		}

		p.setFont(font);
		p.setPen(MapTheme::TextPrimary);
		p.drawText(label, Qt::AlignCenter, room.number);
	}

	if (m_mode != Mode::View && m_selected >= 0 && m_selected < m_floor->rooms.size())
	{
		p.setPen(QPen(MapTheme::Primary, 2));
		p.setBrush(MapTheme::Surface);
		const auto points = handles(toWidget(m_floor->rooms[m_selected].rect));
		for (const auto& point : points)
		{
			p.drawEllipse(point, 5.5, 5.5);
		}
	}
}



void FloorCanvas::mousePressEvent(QMouseEvent* event)
{
	if (m_floor == nullptr || event->button() != Qt::LeftButton)
	{
		return;
	}

	const auto position = event->position();
	m_dragStart = toPlan(position);

	if (m_mode == Mode::Draw)
	{
		const auto corner = QPointF(snapped(m_dragStart.x()), snapped(m_dragStart.y()));
		m_floor->rooms.append({QString::number(m_floor->rooms.size() + 1), {}, QRectF(corner, QSizeF(1, 1))});
		m_selected = int(m_floor->rooms.size()) - 1;
		m_rectStart = m_floor->rooms[m_selected].rect;
		m_drag = Drag::Draw;
		update();
		return;
	}

	if (m_mode == Mode::Select && m_selected >= 0)
	{
		const auto points = handles(toWidget(m_floor->rooms[m_selected].rect));
		for (int i = 0; i < points.size(); ++i)
		{
			if (QLineF(points[i], position).length() <= 9)
			{
				m_drag = Drag::Resize;
				m_handle = i;
				m_rectStart = m_floor->rooms[m_selected].rect;
				return;
			}
		}
	}

	const auto room = roomAt(m_dragStart);
	setSelected(room);

	if (m_mode == Mode::Select && room >= 0)
	{
		m_drag = Drag::Move;
		m_rectStart = m_floor->rooms[room].rect;
	}
	else if (room < 0)
	{
		m_drag = Drag::Pan;
		m_dragStart = position;
		m_panStart = m_pan;
	}
}



void FloorCanvas::leaveEvent(QEvent* event)
{
	m_hover = -1;
	update();
	QWidget::leaveEvent(event);
}



void FloorCanvas::mouseMoveEvent(QMouseEvent* event)
{
	const auto hover = m_floor && m_mode == Mode::View && m_drag == Drag::None ? roomAt(toPlan(event->position())) : -1;
	if (hover != m_hover)
	{
		m_hover = hover;
		setCursor(hover < 0 ? Qt::ArrowCursor : Qt::PointingHandCursor);
		update();
	}

	if (m_floor == nullptr || m_drag == Drag::None)
	{
		return;
	}

	if (m_drag == Drag::Pan)
	{
		m_pan = m_panStart + event->position() - m_dragStart;
		update();
		Q_EMIT viewChanged();
		return;
	}

	const auto point = toPlan(event->position());
	auto& rect = m_floor->rooms[m_selected].rect;

	if (m_drag == Drag::Move)
	{
		const auto target = m_rectStart.topLeft() + point - m_dragStart;
		rect.moveTo(qBound(0.0, snapped(target.x()), FloorPlan::FloorWidth - rect.width()),
					qBound(0.0, snapped(target.y()), FloorPlan::FloorHeight - rect.height()));
	}
	else
	{
		const auto x = qBound(0.0, snapped(point.x()), FloorPlan::FloorWidth);
		const auto y = qBound(0.0, snapped(point.y()), FloorPlan::FloorHeight);
		if (m_drag == Drag::Draw)
		{
			rect = QRectF(m_rectStart.topLeft(), QPointF(x, y)).normalized();
		}
		else
		{
			double left = m_rectStart.left(), top = m_rectStart.top(), right = m_rectStart.right(), bottom = m_rectStart.bottom();
			if (m_handle == 0 || m_handle == 6 || m_handle == 7) left = std::min(x, right - MinimumRoomWidth);
			if (m_handle == 2 || m_handle == 3 || m_handle == 4) right = std::max(x, left + MinimumRoomWidth);
			if (m_handle == 0 || m_handle == 1 || m_handle == 2) top = std::min(y, bottom - MinimumRoomHeight);
			if (m_handle == 4 || m_handle == 5 || m_handle == 6) bottom = std::max(y, top + MinimumRoomHeight);
			rect = QRectF(QPointF(left, top), QPointF(right, bottom));
		}
	}

	update();
}



void FloorCanvas::mouseReleaseEvent(QMouseEvent*)
{
	const auto drag = m_drag;
	m_drag = Drag::None;

	if (m_floor == nullptr || drag == Drag::None || drag == Drag::Pan)
	{
		return;
	}

	const auto rect = m_floor->rooms[m_selected].rect;
	if (drag == Drag::Draw && (rect.width() < MinimumRoomWidth || rect.height() < MinimumRoomHeight))
	{
		// случайный щелчок, а не нарисованный кабинет
		removeSelected();
		return;
	}

	if (rect != m_rectStart)
	{
		Q_EMIT changed();
	}
	if (drag == Drag::Draw)
	{
		Q_EMIT selectionChanged();
	}
}



void FloorCanvas::mouseDoubleClickEvent(QMouseEvent* event)
{
	if (m_mode == Mode::View && roomAt(toPlan(event->position())) >= 0)
	{
		Q_EMIT roomActivated();
	}
}



void FloorCanvas::wheelEvent(QWheelEvent* event)
{
	zoom(event->angleDelta().y() > 0 ? 1.15 : 1 / 1.15);
}



void FloorCanvas::resizeEvent(QResizeEvent* event)
{
	QWidget::resizeEvent(event);
	Q_EMIT viewChanged();
}



void FloorCanvas::keyPressEvent(QKeyEvent* event)
{
	if (event->key() == Qt::Key_Delete)
	{
		removeSelected();
		return;
	}
	// на карте кабинет выбирается и с клавиатуры
	if (m_mode == Mode::View && m_floor && m_floor->rooms.isEmpty() == false)
	{
		const auto count = int(m_floor->rooms.size());
		switch (event->key())
		{
		case Qt::Key_Right:
		case Qt::Key_Down:
			setSelected((m_selected + 1) % count);
			return;
		case Qt::Key_Left:
		case Qt::Key_Up:
			setSelected((std::max(m_selected, 0) + count - 1) % count);
			return;
		case Qt::Key_Return:
		case Qt::Key_Enter:
			if (m_selected >= 0)
			{
				Q_EMIT roomActivated();
			}
			return;
		case Qt::Key_Escape:
			setSelected(-1);
			return;
		default:
			break;
		}
	}
	QWidget::keyPressEvent(event);
}
