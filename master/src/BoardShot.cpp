// SPDX-License-Identifier: GPL-2.0-or-later

#include <QDateTime>
#include <QKeyEvent>
#include <QWheelEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

#include "BoardShot.h"
#include "MapTheme.h"

namespace
{

constexpr int FrameWidth = 8;

}


BoardShot::BoardShot(QWidget* parent) :
	QWidget(parent)
{
	setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
}


void BoardShot::setCompact()
{
	m_compact = true;
	setCursor(Qt::ArrowCursor);
	setFocusPolicy(Qt::NoFocus);
	setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
	updateGeometry();
}


void BoardShot::setInteractive()
{
	m_compact = false;
	setCursor(Qt::PointingHandCursor);
	setFocusPolicy(Qt::StrongFocus);
	setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
	updateGeometry();
}


QSize BoardShot::minimumSizeHint() const
{
	return m_compact ? QSize(120, 70) : QSize(320, 200);
}


void BoardShot::setPicture(const QPixmap& picture)
{
	m_picture = picture;
	update();
}


void BoardShot::setPlaceholder(const QString& text)
{
	m_placeholder = text;
	update();
}


void BoardShot::setDim(bool dim)
{
	if (m_dim != dim)
	{
		m_dim = dim;
		update();
	}
}


QRectF BoardShot::pictureRect() const
{
	QRectF area = QRectF(rect());
	if (m_compact == false)
	{
		area.adjust(FrameWidth, FrameWidth, -FrameWidth, -FrameWidth);
	}
	if (m_picture.isNull())
	{
		return area;
	}
	const auto size = QSizeF(m_picture.size()).scaled(area.size(), Qt::KeepAspectRatio);
	return QRectF(area.center().x() - size.width() / 2, area.center().y() - size.height() / 2, size.width(), size.height());
}


void BoardShot::paintEvent(QPaintEvent*)
{
	QPainter painter(this);
	painter.setRenderHint(QPainter::Antialiasing);
	painter.setRenderHint(QPainter::SmoothPixmapTransform);

	if (m_compact)
	{
		// тёмная плитка, как экран в карточке
		QPainterPath tile;
		tile.addRoundedRect(QRectF(rect()), 8, 8);
		painter.setClipPath(tile);
		painter.fillRect(rect(), MapTheme::TextPrimary);
		if (m_picture.isNull())
		{
			painter.setPen(MapTheme::Offline);
			MapTheme::paintIcon(painter, MapTheme::Icon::Device, QRectF(width() / 2.0 - 11, height() / 2.0 - 34, 22, 22), MapTheme::Offline);
			painter.drawText(rect().adjusted(12, 20, -12, 0), Qt::AlignCenter | Qt::TextWordWrap, m_placeholder);
			return;
		}
		painter.drawPixmap(pictureRect(), m_picture, QRectF(m_picture.rect()));
		if (m_dim)
		{
			painter.fillRect(rect(), QColor(24, 24, 27, 170));
		}
		return;
	}

	// рабочее место: чёрная рамка вокруг экрана
	const auto screen = m_picture.isNull() ? QRectF(rect()).adjusted(FrameWidth, FrameWidth, -FrameWidth, -FrameWidth) : pictureRect();
	const auto outer = screen.adjusted(-FrameWidth, -FrameWidth, FrameWidth, FrameWidth);
	painter.setPen(Qt::NoPen);
	painter.setBrush(MapTheme::TextPrimary);
	painter.drawRoundedRect(outer, 16, 16);
	QPainterPath inner;
	inner.addRoundedRect(screen, 8, 8);
	painter.setClipPath(inner);
	painter.fillRect(screen, MapTheme::TextPrimary);
	if (m_picture.isNull())
	{
		painter.setPen(MapTheme::Offline);
		painter.drawText(screen.adjusted(12, 8, -12, -8), Qt::AlignCenter | Qt::TextWordWrap, m_placeholder);
	}
	else
	{
		painter.drawPixmap(screen, m_picture, QRectF(m_picture.rect()));
		if (m_dim)
		{
			painter.fillRect(screen, QColor(24, 24, 27, 170));
		}
	}
	painter.setClipping(false);
	if (hasFocus())
	{
		// клавиатура ПК печатает на устройстве
		painter.setBrush(Qt::NoBrush);
		painter.setPen(QPen(MapTheme::Primary, 2));
		painter.drawRoundedRect(outer.adjusted(1, 1, -1, -1), 15, 15);
	}
}


void BoardShot::mousePressEvent(QMouseEvent* event)
{
	if (m_compact)
	{
		QWidget::mousePressEvent(event);
		return;
	}
	if (event->button() == Qt::LeftButton)
	{
		m_start = event->position();
		m_startTime = QDateTime::currentMSecsSinceEpoch();
		setFocus();
		update();
		const auto area = pictureRect();
		if (m_picture.isNull() == false && area.contains(m_start))
		{
			emit pressed((m_start.x() - area.left()) / area.width(), (m_start.y() - area.top()) / area.height());
		}
	}
}


void BoardShot::mouseDoubleClickEvent(QMouseEvent* event)
{
	if (m_compact && event->button() == Qt::LeftButton)
	{
		emit activated();
		return;
	}
	QWidget::mouseDoubleClickEvent(event);
}


void BoardShot::mouseMoveEvent(QMouseEvent* event)
{
	if (m_compact || m_startTime == 0 || (event->buttons() & Qt::LeftButton) == 0 || m_picture.isNull())
	{
		QWidget::mouseMoveEvent(event);
		return;
	}
	const auto area = pictureRect();
	emit dragged(qBound(0.0, (event->position().x() - area.left()) / area.width(), 1.0),
				 qBound(0.0, (event->position().y() - area.top()) / area.height(), 1.0));
}


void BoardShot::mouseReleaseEvent(QMouseEvent* event)
{
	if (m_compact)
	{
		QWidget::mouseReleaseEvent(event);
		return;
	}
	if ((event->button() == Qt::RightButton || event->button() == Qt::MiddleButton) && pictureRect().contains(event->position()))
	{
		emit otherButton(event->button());
		return;
	}
	if (event->button() != Qt::LeftButton || m_picture.isNull() || m_startTime == 0)
	{
		return;
	}

	const auto area = pictureRect();
	const auto norm = [&area](const QPointF& point) {
		return QPointF(qBound(0.0, (point.x() - area.left()) / area.width(), 1.0),
					   qBound(0.0, (point.y() - area.top()) / area.height(), 1.0));
	};
	const auto from = norm(m_start);
	const auto to = norm(event->position());
	const auto milliseconds = int(QDateTime::currentMSecsSinceEpoch() - m_startTime);
	m_startTime = 0;
	// нажали вне картинки (поля рамки): ни касания, ни свайпа
	if (area.contains(m_start) == false)
	{
		return;
	}
	emit gesture(from.x(), from.y(), to.x(), to.y(), milliseconds);
}


void BoardShot::wheelEvent(QWheelEvent* event)
{
	const auto area = pictureRect();
	if (m_compact || m_picture.isNull() || area.contains(event->position()) == false)
	{
		QWidget::wheelEvent(event);
		return;
	}
	const auto delta = event->angleDelta();
	const bool horizontal = delta.x() != 0 || event->modifiers().testFlag(Qt::ShiftModifier);
	const double steps = (delta.x() != 0 ? delta.x() : delta.y()) / 120.0;
	emit wheeled((event->position().x() - area.left()) / area.width(), (event->position().y() - area.top()) / area.height(), steps, horizontal);
	event->accept();
}


void BoardShot::keyPressEvent(QKeyEvent* event)
{
	if (m_compact)
	{
		QWidget::keyPressEvent(event);
		return;
	}

	static const QHash<int, QString> names{
		{Qt::Key_Backspace, QStringLiteral("Backspace")}, {Qt::Key_Delete, QStringLiteral("Delete")},
		{Qt::Key_Return, QStringLiteral("Enter")}, {Qt::Key_Enter, QStringLiteral("Enter")}, {Qt::Key_Tab, QStringLiteral("Tab")},
		{Qt::Key_Escape, QStringLiteral("Escape")}, {Qt::Key_Left, QStringLiteral("ArrowLeft")}, {Qt::Key_Right, QStringLiteral("ArrowRight")},
		{Qt::Key_Home, QStringLiteral("Home")}, {Qt::Key_End, QStringLiteral("End")},
		{Qt::Key_Up, QStringLiteral("ArrowUp")}, {Qt::Key_Down, QStringLiteral("ArrowDown")},
		{Qt::Key_PageUp, QStringLiteral("PageUp")}, {Qt::Key_PageDown, QStringLiteral("PageDown")}};

	if (event->matches(QKeySequence::Paste))
	{
		emit pasteRequested();
		return;
	}
	if (const auto name = names.value(event->key()); name.isEmpty() == false)
	{
		emit keyPressed(name);
		return;
	}
	// Ctrl и Alt — сочетания ПК, а не текст
	if (event->text().isEmpty() == false && event->text().at(0).isPrint() &&
		(event->modifiers() & (Qt::ControlModifier | Qt::AltModifier)) == 0)
	{
		emit typed(event->text());
		return;
	}
	QWidget::keyPressEvent(event);
}
