// SPDX-License-Identifier: GPL-2.0-or-later

#include <QDragEnterEvent>
#include <QKeyEvent>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>

#include <cmath>

#include "MapTheme.h"
#include "RoomCanvas.h"


static constexpr double GridStep = 25;
// размеры места в редакторе (координаты кабинета)
static constexpr double SeatWidth = 130;
static constexpr double SeatHeight = 70;
static constexpr double DoorWidth = 90;


RoomCanvas::RoomCanvas(MapData& data, bool editable, QWidget* parent) :
	QWidget(parent),
	m_data(data),
	m_editable(editable)
{
	setMouseTracking(true);
	setMinimumSize(360, 270);
	setFocusPolicy(Qt::StrongFocus);
	setAcceptDrops(editable);
}



void RoomCanvas::setRoom(RoomLayout* layout, const ComputerList& computers)
{
	m_layout = layout;
	m_computers = computers;
	m_computer = QUuid();
	m_desk = -1;
	m_dragging = false;
	update();
	Q_EMIT selectionChanged();
}



void RoomCanvas::zoom(double factor)
{
	m_zoom = qBound(0.6, m_zoom * factor, 2.0);
	update();
	Q_EMIT viewChanged();
}



QRectF RoomCanvas::selectedRect() const
{
	const auto all = seats();
	if (all.contains(m_computer) == false)
	{
		return {};
	}
	return itemRect(all[m_computer].position, cardWidth(all)).adjusted(0, -30, 0, 0);
}



void RoomCanvas::selectComputer(QUuid computer)
{
	m_computer = computer;
	m_desk = -1;
	update();
	Q_EMIT selectionChanged();
}



void RoomCanvas::rotateSelected()
{
	if (m_layout == nullptr || m_editable == false)
	{
		return;
	}

	Seat* seat = nullptr;
	if (m_computer.isNull() == false && m_layout->computers.contains(m_computer))
	{
		seat = &m_layout->computers[m_computer];
	}
	else if (m_desk >= 0 && m_desk < m_layout->desks.size())
	{
		seat = &m_layout->desks[m_desk];
	}

	if (seat)
	{
		seat->rotation = (seat->rotation + 90) % 360;
		update();
		Q_EMIT changed();
	}
}



void RoomCanvas::removeSelected()
{
	if (m_layout == nullptr || m_editable == false)
	{
		return;
	}

	if (m_computer.isNull() == false && m_layout->computers.remove(m_computer))
	{
		m_computer = QUuid();
	}
	else if (m_desk >= 0 && m_desk < m_layout->desks.size())
	{
		m_layout->desks.removeAt(m_desk);
		m_desk = -1;
	}
	else
	{
		return;
	}

	m_dragging = false;
	update();
	Q_EMIT selectionChanged();
	Q_EMIT changed();
}



void RoomCanvas::placeComputer(QUuid computer, QPointF roomPoint)
{
	if (m_layout == nullptr || m_editable == false)
	{
		return;
	}

	// только компьютеры этого кабинета: данные перетаскивания могут прийти откуда угодно
	for (const auto& candidate : std::as_const(m_computers))
	{
		if (candidate.networkObjectUid() == computer)
		{
			auto point = placementPoint(roomPoint);
			for (const auto& desk : std::as_const(m_layout->desks))
			{
				if (QLineF(desk.position, point).length() < 60)
				{
					point = desk.position;
				}
			}
			m_layout->computers[computer].position = point;
			selectComputer(computer);
			Q_EMIT changed();
			return;
		}
	}
}



double RoomCanvas::scale() const
{
	return m_zoom * std::min((width() - 24) / FloorPlan::RoomWidth, (height() - 24) / FloorPlan::RoomHeight);
}



QPointF RoomCanvas::origin() const
{
	return {(width() - FloorPlan::RoomWidth * scale()) / 2, (height() - FloorPlan::RoomHeight * scale()) / 2};
}



QPointF RoomCanvas::toWidget(QPointF roomPoint) const
{
	return origin() + roomPoint * scale();
}



QPointF RoomCanvas::toRoom(QPointF widgetPoint) const
{
	return (widgetPoint - origin()) / scale();
}



QHash<QUuid, Seat> RoomCanvas::seats() const
{
	if (m_layout == nullptr)
	{
		return {};
	}

	QList<QUuid> uids;
	for (const auto& computer : m_computers)
	{
		uids.append(computer.networkObjectUid());
	}

	// в редакторе нерасставленные компьютеры лежат в списке справа, а не на плане
	auto result = FloorPlan::arrange(*m_layout, uids);
	if (m_editable)
	{
		for (const auto& uid : std::as_const(uids))
		{
			if (m_layout->computers.contains(uid) == false)
			{
				result.remove(uid);
			}
		}
	}

	return result;
}



double RoomCanvas::cardWidth(const QHash<QUuid, Seat>& seats) const
{
	// крупные карточки, пока соседи не начинают перекрываться
	double width = 175;
	for (auto a = seats.constBegin(); a != seats.constEnd(); ++a)
	{
		for (auto b = seats.constBegin(); b != seats.constEnd(); ++b)
		{
			if (a.key() != b.key())
			{
				const auto dx = std::abs(a->position.x() - b->position.x());
				const auto dy = std::abs(a->position.y() - b->position.y());
				width = std::min(width, std::max(dx - 8, (dy - 40) / 0.78));
			}
		}
	}
	return std::max(width, 80.0);
}



QRectF RoomCanvas::itemRect(QPointF roomPoint, double card) const
{
	const auto size = m_editable ? QSizeF(SeatWidth, SeatHeight) : QSizeF(card, card * 0.78);
	return {toWidget(roomPoint) - QPointF(size.width(), size.height()) * scale() / 2, size * scale()};
}



QPointF RoomCanvas::placementPoint(QPointF point) const
{
	if (m_snap)
	{
		point = {std::round(point.x() / GridStep) * GridStep, std::round(point.y() / GridStep) * GridStep};
	}
	return {qBound(SeatWidth / 2, point.x(), FloorPlan::RoomWidth - SeatWidth / 2),
			qBound(SeatHeight / 2 + 20, point.y(), FloorPlan::RoomHeight - SeatHeight / 2 - 20)};
}



QUuid RoomCanvas::computerAt(QPointF widgetPoint) const
{
	const auto all = seats();
	const auto card = cardWidth(all);
	for (auto it = all.constBegin(); it != all.constEnd(); ++it)
	{
		if (itemRect(it->position, card).contains(widgetPoint))
		{
			return it.key();
		}
	}
	return {};
}



int RoomCanvas::deskAt(QPointF widgetPoint) const
{
	if (m_layout)
	{
		for (int i = int(m_layout->desks.size()) - 1; i >= 0; --i)
		{
			if (itemRect(m_layout->desks[i].position, SeatWidth).contains(widgetPoint))
			{
				return i;
			}
		}
	}
	return -1;
}



bool RoomCanvas::isOccupied(const Seat& desk) const
{
	const auto all = seats();
	for (const auto& seat : all)
	{
		if (QLineF(seat.position, desk.position).length() < 60)
		{
			return true;
		}
	}
	return false;
}



void RoomCanvas::moveDoor(QPointF point)
{
	const double distances[] = {point.y(), FloorPlan::RoomWidth - point.x(), FloorPlan::RoomHeight - point.y(), point.x()};
	m_layout->doorSide = int(std::min_element(std::begin(distances), std::end(distances)) - std::begin(distances));

	const auto horizontal = m_layout->doorSide % 2 == 0;
	const auto length = horizontal ? FloorPlan::RoomWidth : FloorPlan::RoomHeight;
	const auto along = (horizontal ? point.x() : point.y()) - DoorWidth / 2;
	m_layout->doorPosition = qBound(0.01, along / length, (length - DoorWidth) / length - 0.01);

	update();
	Q_EMIT changed();
}



void RoomCanvas::paintWalls(QPainter& p)
{
	const QRectF room(toWidget({0, 0}), toWidget({FloorPlan::RoomWidth, FloorPlan::RoomHeight}));

	p.setPen(QPen(MapTheme::BorderStrong, 10, Qt::SolidLine, Qt::SquareCap, Qt::RoundJoin));
	p.setBrush(MapTheme::Surface);
	p.drawRoundedRect(room, 18, 18);

	if (m_editable && m_snap)
	{
		p.setPen(QPen(MapTheme::Wall, 2));
		for (double x = GridStep; x < FloorPlan::RoomWidth; x += GridStep)
		{
			for (double y = GridStep; y < FloorPlan::RoomHeight; y += GridStep)
			{
				p.drawPoint(toWidget({x, y}));
			}
		}
	}

	// дверь: проём в стене и дуга открывания внутрь
	const auto side = m_layout->doorSide;
	const auto start = m_layout->doorPosition * (side % 2 == 0 ? FloorPlan::RoomWidth : FloorPlan::RoomHeight);
	const QPointF hinge = side == 0 ? QPointF(start, 0) : side == 1 ? QPointF(FloorPlan::RoomWidth, start) :
						  side == 2 ? QPointF(start, FloorPlan::RoomHeight) : QPointF(0, start);
	const QPointF alongWall = side % 2 == 0 ? QPointF(1, 0) : QPointF(0, 1);
	const QPointF inward = side == 0 ? QPointF(0, 1) : side == 1 ? QPointF(-1, 0) : side == 2 ? QPointF(0, -1) : QPointF(1, 0);

	p.setPen(QPen(MapTheme::Surface, 12, Qt::SolidLine, Qt::FlatCap));
	p.drawLine(toWidget(hinge), toWidget(hinge + alongWall * DoorWidth));

	p.setPen(QPen(MapTheme::Wall, 1.8));
	QPainterPath door;
	door.moveTo(toWidget(hinge));
	door.lineTo(toWidget(hinge + inward * DoorWidth));
	door.cubicTo(toWidget(hinge + inward * DoorWidth + alongWall * DoorWidth * 0.55),
				 toWidget(hinge + alongWall * DoorWidth + inward * DoorWidth * 0.55),
				 toWidget(hinge + alongWall * DoorWidth));
	p.drawPath(door);
}



void RoomCanvas::paintThumbnail(QPainter& p, const Computer& computer, const QRectF& card, bool selected)
{
	const auto uid = computer.networkObjectUid();
	const auto online = m_data.state(uid) == ComputerControlInterface::State::Connected;

	// имя с точкой статуса над карточкой
	auto font = MapTheme::headingFont(this->font(), qBound(11, int(card.width() / 10), 18));
	p.setFont(font);
	const auto name = p.fontMetrics().elidedText(computer.displayName(), Qt::ElideRight, int(card.width()));
	const auto textWidth = p.fontMetrics().horizontalAdvance(name);
	const QRectF label(card.center().x() - textWidth / 2.0 + 8, card.top() - font.pixelSize() - 12, textWidth, font.pixelSize() + 6);
	p.setPen(MapTheme::TextPrimary);
	p.drawText(label, Qt::AlignCenter, name);
	p.setPen(Qt::NoPen);
	const auto colors = MapTheme::status(MapData::stateKind(m_data.state(uid)));
	p.setBrush(colors.dot);
	p.drawEllipse(QPointF(label.left() - 10, label.center().y()), 5, 5);

	const auto lift = MapTheme::ease(m_lift[uid], uid == m_hover && selected == false, this);
	const auto body = card.translated(0, -3 * lift);
	MapTheme::paintShadow(p, body, 16, 1 + lift);
	p.setPen(QPen(selected ? MapTheme::Primary : lift > 0 ? MapTheme::BorderStrong : MapTheme::Border, selected ? 1.5 : 1));
	p.setBrush(selected ? MapTheme::SelectedBackground : MapTheme::Surface);
	p.drawRoundedRect(body, 16, 16);

	const auto inset = std::max(6.0, body.width() * 0.045);
	const auto screen = body.adjusted(inset, inset, -inset, -inset);
	const auto image = online ? m_data.thumbnail(uid) : QImage{};
	if (image.isNull() == false)
	{
		// скруглён сам снимок: подложка вокруг него читалась бы как чёрные поля
		const auto size = QSizeF(image.size()).scaled(screen.size(), Qt::KeepAspectRatio);
		const QRectF picture(screen.center() - QPointF(size.width() / 2, size.height() / 2), size);
		QPainterPath clip;
		clip.addRoundedRect(picture, 10, 10);
		p.save();
		p.setClipPath(clip);
		p.drawImage(picture, image);
		p.restore();
		return;
	}
	p.setPen(Qt::NoPen);
	p.setBrush(MapTheme::Neutral);
	p.drawRoundedRect(screen, 10, 10);

	const auto iconSize = screen.height() * 0.38;
	MapTheme::paintIcon(p, MapTheme::Icon::Monitor,
						{screen.center().x() - iconSize / 2, screen.top() + screen.height() * 0.14, iconSize, iconSize},
						colors.dot);
	font = this->font();
	font.setPixelSize(qBound(9, int(card.width() / 13), 14));
	p.setFont(font);
	p.setPen(colors.text);
	p.drawText(screen.adjusted(2, screen.height() * 0.52, -2, 0), Qt::AlignHCenter | Qt::AlignTop,
			   online ? QStringLiteral("Загрузка…") : MapData::stateText(m_data.state(uid)));
}



void RoomCanvas::paintSeat(QPainter& p, const QString& name, bool online, const Seat& seat, bool selected)
{
	const auto s = scale();
	p.save();
	p.translate(toWidget(seat.position));

	// стул показывает, с какой стороны сидят
	p.save();
	p.rotate(seat.rotation);
	p.setPen(QPen(MapTheme::Offline, 1.5));
	p.setBrush(MapTheme::Surface);
	p.drawRoundedRect(QRectF(-28 * s, (SeatHeight / 2 + 5) * s, 56 * s, 18 * s), 8 * s, 8 * s);
	p.restore();

	// при повороте на 90° стол «стоит» вертикально, подпись остаётся горизонтальной
	const auto turned = seat.rotation % 180 != 0;
	const QSizeF size(turned ? SeatHeight * s : SeatWidth * s, turned ? SeatWidth * s * 0.8 : SeatHeight * s);
	const QRectF box(-size.width() / 2, -size.height() / 2, size.width(), size.height());

	const auto empty = name.isEmpty();
	if (empty)
	{
		p.setPen(QPen(selected ? MapTheme::Primary : MapTheme::Wall, selected ? 2.5 : 1.2, Qt::DashLine));
		p.setBrush(MapTheme::Surface);
	}
	else
	{
		p.setPen(QPen(selected ? MapTheme::Primary : online ? MapTheme::Success : MapTheme::Wall, selected ? 3 : 1.2));
		p.setBrush(selected ? MapTheme::SelectedBackground : online ? MapTheme::SuccessLight : MapTheme::Neutral);
	}
	p.drawRoundedRect(box, 12, 12);

	auto font = this->font();
	font.setBold(empty == false);
	font.setPixelSize(qBound(9, int(17 * s), 18));
	p.setFont(font);
	p.setPen(MapTheme::TextPrimary);

	if (empty)
	{
		p.drawText(box, Qt::AlignCenter | Qt::TextWordWrap, QStringLiteral("Свободное место"));
	}
	else
	{
		const auto iconSize = 22 * s;
		auto text = box.adjusted(3, 3, -3, -3);
		const QRectF icon = turned ? QRectF(-iconSize / 2, box.top() + 6, iconSize, iconSize)
								   : QRectF(box.left() + 8 * s, -iconSize / 2, iconSize, iconSize);
		turned ? text.setTop(icon.bottom()) : text.setLeft(icon.right() + 2);
		MapTheme::paintIcon(p, online ? MapTheme::Icon::Monitor : MapTheme::Icon::MonitorOff, icon,
							online ? MapTheme::Success : MapTheme::Offline);
		p.drawText(text, Qt::AlignCenter, p.fontMetrics().elidedText(name, Qt::ElideRight, int(text.width())));
	}

	p.restore();
}



void RoomCanvas::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing);
	p.setRenderHint(QPainter::SmoothPixmapTransform);

	p.setPen(MapTheme::Border);
	p.setBrush(MapTheme::Surface);
	p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 22, 22);

	if (m_layout == nullptr)
	{
		return;
	}

	paintWalls(p);

	const auto all = seats();

	if (m_editable)
	{
		for (int i = 0; i < m_layout->desks.size(); ++i)
		{
			if (isOccupied(m_layout->desks[i]) == false)
			{
				paintSeat(p, {}, false, m_layout->desks[i], i == m_desk);
			}
		}

		if (m_dragging && m_computer.isNull() == false && all.contains(m_computer))
		{
			const auto center = toWidget(all[m_computer].position);
			p.setPen(QPen(MapTheme::Primary, 1.2, Qt::DashLine));
			p.drawLine(QPointF(toWidget({0, 0}).x(), center.y()), QPointF(toWidget({FloorPlan::RoomWidth, 0}).x(), center.y()));
			p.drawLine(QPointF(center.x(), toWidget({0, 0}).y()), QPointF(center.x(), toWidget({0, FloorPlan::RoomHeight}).y()));
		}
	}

	const auto card = cardWidth(all);
	for (const auto& computer : std::as_const(m_computers))
	{
		const auto uid = computer.networkObjectUid();
		if (all.contains(uid) == false)
		{
			continue;
		}

		if (m_editable)
		{
			paintSeat(p, computer.displayName(), m_data.state(uid) == ComputerControlInterface::State::Connected,
					  all[uid], uid == m_computer);
		}
		else
		{
			paintThumbnail(p, computer, itemRect(all[uid].position, card), uid == m_computer);
		}
	}
}



void RoomCanvas::mousePressEvent(QMouseEvent* event)
{
	if (m_layout == nullptr || event->button() != Qt::LeftButton)
	{
		return;
	}

	const auto position = event->position();

	if (m_editable && m_tool == Tool::Door)
	{
		moveDoor(toRoom(position));
		return;
	}

	if (m_editable && m_tool == Tool::Desk)
	{
		m_layout->desks.append({placementPoint(toRoom(position)), 0});
		m_computer = QUuid();
		m_desk = int(m_layout->desks.size()) - 1;
		update();
		Q_EMIT selectionChanged();
		Q_EMIT changed();
		return;
	}

	const auto computer = computerAt(position);
	m_computer = computer;
	m_desk = m_editable && computer.isNull() ? deskAt(position) : -1;

	if (m_editable && hasSelection())
	{
		const auto seat = m_computer.isNull() ? m_layout->desks[m_desk] : m_layout->computers[m_computer];
		m_dragOffset = seat.position - toRoom(position);
		m_dragging = true;
	}

	update();
	Q_EMIT selectionChanged();
}



void RoomCanvas::leaveEvent(QEvent* event)
{
	m_hover = QUuid();
	update();
	QWidget::leaveEvent(event);
}



void RoomCanvas::mouseMoveEvent(QMouseEvent* event)
{
	const auto hover = m_editable || m_layout == nullptr ? QUuid{} : computerAt(event->position());
	if (hover != m_hover)
	{
		m_hover = hover;
		setCursor(hover.isNull() ? Qt::ArrowCursor : Qt::PointingHandCursor);
		update();
	}

	if (m_dragging == false || m_layout == nullptr)
	{
		return;
	}

	const auto point = placementPoint(toRoom(event->position()) + m_dragOffset);
	Seat* seat = m_computer.isNull() ? &m_layout->desks[m_desk] : &m_layout->computers[m_computer];

	if (seat->position != point)
	{
		seat->position = point;
		update();
		Q_EMIT changed();
	}
}



void RoomCanvas::mouseReleaseEvent(QMouseEvent*)
{
	if (m_dragging)
	{
		m_dragging = false;
		if (m_computer.isNull() == false)
		{
			// компьютер, брошенный рядом со столом, встаёт точно на него
			for (const auto& desk : std::as_const(m_layout->desks))
			{
				if (QLineF(desk.position, m_layout->computers[m_computer].position).length() < 60)
				{
					m_layout->computers[m_computer].position = desk.position;
				}
			}
		}
		update();
	}
}



void RoomCanvas::mouseDoubleClickEvent(QMouseEvent* event)
{
	if (m_editable == false && computerAt(event->position()).isNull() == false)
	{
		Q_EMIT computerActivated();
	}
}



void RoomCanvas::resizeEvent(QResizeEvent* event)
{
	QWidget::resizeEvent(event);
	Q_EMIT viewChanged();
}



void RoomCanvas::keyPressEvent(QKeyEvent* event)
{
	if (event->key() == Qt::Key_Delete)
	{
		removeSelected();
		return;
	}
	// в кабинете компьютер выбирается и с клавиатуры, по рядам слева направо
	if (m_editable == false)
	{
		const auto all = seats();
		auto order = all.keys();
		std::sort(order.begin(), order.end(), [&all](const QUuid& a, const QUuid& b) {
			const auto first = all[a].position, second = all[b].position;
			return first.y() != second.y() ? first.y() < second.y() : first.x() < second.x();
		});
		const auto count = int(order.size());
		const auto current = int(order.indexOf(m_computer));
		switch (event->key())
		{
		case Qt::Key_Right:
		case Qt::Key_Down:
			if (count > 0)
			{
				selectComputer(order[(current + 1) % count]);
			}
			return;
		case Qt::Key_Left:
		case Qt::Key_Up:
			if (count > 0)
			{
				selectComputer(order[(std::max(current, 0) + count - 1) % count]);
			}
			return;
		case Qt::Key_Return:
		case Qt::Key_Enter:
			if (current >= 0)
			{
				Q_EMIT computerActivated();
			}
			return;
		case Qt::Key_Escape:
			selectComputer({});
			return;
		default:
			break;
		}
	}
	QWidget::keyPressEvent(event);
}



void RoomCanvas::dragEnterEvent(QDragEnterEvent* event)
{
	if (event->mimeData()->hasFormat(QLatin1String(ComputerMimeType)))
	{
		event->acceptProposedAction();
	}
}



void RoomCanvas::dragMoveEvent(QDragMoveEvent* event)
{
	event->acceptProposedAction();
}



void RoomCanvas::dropEvent(QDropEvent* event)
{
	placeComputer(QUuid(QString::fromLatin1(event->mimeData()->data(QLatin1String(ComputerMimeType)))),
				  toRoom(event->position()));
	event->acceptProposedAction();
}
