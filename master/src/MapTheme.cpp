// SPDX-License-Identifier: GPL-2.0-or-later

#include <QAction>
#include <QApplication>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QLineEdit>
#include <QFontDatabase>
#include <QGraphicsOpacityEffect>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QMenu>
#include <QPointer>
#include <QProxyStyle>
#include <QRegularExpression>
#include <QTimer>
#include <QUuid>
#include <QVariantAnimation>
#include <QVBoxLayout>
#include <QStyledItemDelegate>
#include <QStyleHints>
#include <QKeyEvent>
#include <QPainterPath>
#include <QPixmap>
#include <QStyle>
#include <QStyleOptionButton>

#include <cmath>

#include "MapTheme.h"

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif


bool MapTheme::motion()
{
	if (qApp->property("noMotion").toBool())
	{
		return false;
	}
#ifdef Q_OS_WIN
	BOOL enabled = TRUE;
	SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0);
	return enabled;
#else
	return true;
#endif
}



double MapTheme::ease(double& value, bool on, const QWidget* repaint)
{
	const double target = on ? 1 : 0;
	value += (target - value) * 0.25;
	if (motion() == false || repaint == nullptr || qAbs(target - value) < 0.02)
	{
		return value = target;
	}
	auto widget = const_cast<QWidget*>(repaint);
	QTimer::singleShot(16, widget, [widget]() { widget->update(); });
	return value;
}



void MapTheme::reveal(QWidget* widget, bool slide)
{
	if (motion() == false || widget == nullptr || widget->graphicsEffect())
	{
		return;
	}

	auto effect = new QGraphicsOpacityEffect(widget);
	effect->setOpacity(0);
	widget->setGraphicsEffect(effect);

	// анимация — дочерняя для эффекта и умирает вместе с ним
	auto animation = new QVariantAnimation(effect);
	animation->setDuration(160);
	animation->setStartValue(0.0);
	animation->setEndValue(1.0);
	animation->setEasingCurve(QEasingCurve::OutQuint);
	const auto home = widget->pos();
	QObject::connect(animation, &QVariantAnimation::valueChanged, widget, [=](const QVariant& value) {
		effect->setOpacity(value.toDouble());
		if (slide)
		{
			widget->move(home + QPoint(0, qRound((1 - value.toDouble()) * 6)));
		}
	});
	QObject::connect(animation, &QVariantAnimation::finished, widget,
					 [widget]() { widget->setGraphicsEffect(nullptr); }, Qt::QueuedConnection);
	animation->start();
}



MapTheme::Status MapTheme::status(const QString& kind)
{
	return kind == QLatin1String("online") ? Status{Success, SuccessText, SuccessLight} :
		   kind == QLatin1String("waiting") ? Status{Warning, WarningText, WarningLight} :
		   kind == QLatin1String("failed") ? Status{Error, ErrorText, ErrorLight} :
											 Status{Offline, TextSecondary, Neutral};
}



void MapTheme::paintShadow(QPainter& p, const QRectF& card, double radius, double strength)
{
	p.save();
	p.setPen(Qt::NoPen);
	p.setBrush(QColor(16, 24, 40, qRound(3 * strength)));
	for (int i = 1; i <= 3; ++i)
	{
		p.drawRoundedRect(card.adjusted(-i * 0.5, 0, i * 0.5, i), radius + i, radius + i);
	}
	p.restore();
}



QFont MapTheme::headingFont(QFont font, int pixelSize)
{
	font.setFamilies({QStringLiteral("Manrope"), QStringLiteral("Segoe UI")});
	font.setPixelSize(pixelSize);
	font.setWeight(QFont::ExtraBold);
	return font;
}



void MapTheme::paintIcon(QPainter& p, Icon type, const QRectF& rect, const QColor& color)
{
	p.save();
	p.setRenderHint(QPainter::Antialiasing);
	p.translate(rect.topLeft());
	p.scale(rect.width() / 24.0, rect.height() / 24.0);
	p.setPen(QPen(color, 1.9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
	p.setBrush(Qt::NoBrush);

	const auto line = [&p](double x1, double y1, double x2, double y2) { p.drawLine(QPointF(x1, y1), QPointF(x2, y2)); };

	switch (type)
	{
	case Icon::Monitor:
	case Icon::MonitorOff:
	case Icon::MonitorCheck:
	case Icon::MonitorUser:
	case Icon::MonitorSlash:
		p.drawRoundedRect(QRectF(2.5, 4, 19, 13), 1.8, 1.8);
		line(12, 17, 12, 20.5);
		line(8, 20.5, 16, 20.5);
		if (type == Icon::MonitorOff)
		{
			line(9.5, 8, 14.5, 13);
			line(14.5, 8, 9.5, 13);
		}
		else if (type == Icon::MonitorCheck)
		{
			p.drawPolyline(QPolygonF{{7, 10}, {10.5, 13}, {16.5, 7.5}});
		}
		else if (type == Icon::MonitorUser)
		{
			p.drawEllipse(QPointF(12, 8), 1.7, 1.7);
			p.drawArc(QRectF(7.5, 12, 9, 5), 0, 180 * 16);
		}
		else if (type == Icon::MonitorSlash)
		{
			line(4, 18, 19, 3);
		}
		break;
	case Icon::Align:
		line(3, 6, 21, 6);
		line(3, 12, 17, 12);
		line(3, 18, 12, 18);
		break;
	case Icon::Heart: {
		QPainterPath heart;
		heart.moveTo(12, 20);
		heart.cubicTo(-5, 9, 5, -1, 12, 7);
		heart.cubicTo(19, -1, 29, 9, 12, 20);
		p.drawPath(heart);
		break;
	}
	case Icon::Layers:
		p.drawPolygon(QPolygonF{{3, 8}, {12, 3}, {21, 8}, {12, 13}});
		p.drawPolyline(QPolygonF{{3, 12}, {12, 17}, {21, 12}});
		p.drawPolyline(QPolygonF{{3, 16}, {12, 21}, {21, 16}});
		break;
	case Icon::Building:
		p.drawRoundedRect(QRectF(6, 3, 12, 17), 2, 2);
		line(3, 21, 21, 21);
		line(10, 7, 10, 9);
		line(14, 7, 14, 9);
		line(10, 13, 10, 15);
		line(14, 13, 14, 15);
		break;
	case Icon::AutoSize:
		p.drawPolygon(QPolygonF{{3, 19}, {5, 21}, {15, 11}, {13, 9}});
		line(17, 2, 17, 8);
		line(14, 5, 20, 5);
		line(7, 4, 7, 8);
		line(5, 6, 9, 6);
		break;
	case Icon::Gear:
		p.drawEllipse(QPointF(12, 12), 3.2, 3.2);
		p.drawEllipse(QPointF(12, 12), 7, 7);
		for (int i = 0; i < 8; ++i)
		{
			line(12, 2.5, 12, 5);
			p.translate(12, 12);
			p.rotate(45);
			p.translate(-12, -12);
		}
		break;
	case Icon::Person:
		p.drawEllipse(QPointF(12, 8), 4.2, 4.2);
		p.drawArc(QRectF(4, 14, 16, 14), 0, 180 * 16);
		line(4, 21, 20, 21);
		break;
	case Icon::Pencil:
		p.drawPolygon(QPolygonF{{4, 20}, {5, 15.5}, {15.5, 5}, {19, 8.5}, {8.5, 19}});
		line(13.5, 7, 17, 10.5);
		break;
	case Icon::Cursor:
		p.drawPolygon(QPolygonF{{6, 3}, {19, 14}, {13, 14.5}, {16, 20.5}, {13, 22}, {10, 15.5}, {6, 19}});
		break;
	case Icon::Rooms:
		p.drawRect(QRectF(9, 3, 6, 5));
		p.drawRect(QRectF(2.5, 16, 6, 5));
		p.drawRect(QRectF(15.5, 16, 6, 5));
		line(12, 8, 12, 12);
		line(5.5, 12, 18.5, 12);
		line(5.5, 12, 5.5, 16);
		line(18.5, 12, 18.5, 16);
		break;
	case Icon::Search:
		p.drawEllipse(QPointF(10.5, 10.5), 6.5, 6.5);
		line(15.5, 15.5, 21, 21);
		break;
	case Icon::Back:
		line(4, 12, 20, 12);
		line(4, 12, 10, 6);
		line(4, 12, 10, 18);
		break;
	case Icon::Image:
		p.drawRoundedRect(QRectF(3, 4, 18, 16), 2, 2);
		p.drawEllipse(QPointF(8.5, 9.5), 1.6, 1.6);
		p.drawPolyline(QPolygonF{{4, 18}, {10, 13}, {13, 15.5}, {16.5, 12}, {21, 16}});
		break;
	case Icon::DrawRoom:
		p.setPen(QPen(color, 1.9, Qt::DashLine));
		p.drawRect(QRectF(3, 3, 14, 14));
		p.setPen(QPen(color, 1.9, Qt::SolidLine, Qt::RoundCap));
		line(18, 15, 18, 22);
		line(14.5, 18.5, 21.5, 18.5);
		break;
	case Icon::Desk:
		p.drawRect(QRectF(3, 5, 18, 9));
		line(5, 14, 5, 20);
		line(19, 14, 19, 20);
		break;
	case Icon::Door:
		p.drawPolygon(QPolygonF{{7, 4}, {17, 2.5}, {17, 21.5}, {7, 20}});
		line(14.5, 12, 14.5, 13);
		break;
	case Icon::Rotate:
		p.drawArc(QRectF(4, 4, 16, 16), 40 * 16, 290 * 16);
		p.drawPolyline(QPolygonF{{19.5, 3.5}, {19, 8.5}, {14, 8}});
		break;
	case Icon::Lock:
		p.drawRoundedRect(QRectF(5, 10, 14, 11), 2, 2);
		p.drawArc(QRectF(8, 3, 8, 10), 0, 180 * 16);
		line(8, 8, 8, 10);
		line(16, 8, 16, 10);
		line(12, 14, 12, 17);
		break;
	case Icon::Message:
		p.drawPolygon(QPolygonF{{3, 4}, {21, 4}, {21, 17}, {10, 17}, {5, 21}, {5, 17}, {3, 17}});
		break;
	case Icon::Camera:
		p.drawPolygon(QPolygonF{{3, 7}, {7.5, 7}, {9, 4.5}, {15, 4.5}, {16.5, 7}, {21, 7}, {21, 20}, {3, 20}});
		p.drawEllipse(QPointF(12, 13), 4, 4);
		break;
	case Icon::Play:
		p.drawRoundedRect(QRectF(3, 3, 18, 18), 3, 3);
		p.drawPolygon(QPolygonF{{10, 8}, {16, 12}, {10, 16}});
		break;
	case Icon::Grid:
		for (double x : {4.0, 14.0})
		{
			for (double y : {4.0, 14.0})
			{
				p.drawRoundedRect(QRectF(x, y, 6, 6), 1, 1);
			}
		}
		break;
	case Icon::Shield:
	{
		QPainterPath shield(QPointF(12, 3));
		shield.lineTo(20, 6);
		shield.lineTo(20, 11);
		shield.cubicTo(20, 16.5, 16, 19.5, 12, 21);
		shield.cubicTo(8, 19.5, 4, 16.5, 4, 11);
		shield.lineTo(4, 6);
		shield.closeSubpath();
		p.drawPath(shield);
		break;
	}
	case Icon::External:
		p.drawPolyline(QPolygonF{{11, 5}, {4, 5}, {4, 20}, {19, 20}, {19, 13}});
		p.drawPolyline(QPolygonF{{14, 4}, {20, 4}, {20, 10}});
		line(20, 4, 11, 13);
		break;
	case Icon::Refresh:
		p.drawArc(QRectF(4, 4, 16, 16), 30 * 16, 140 * 16);
		p.drawArc(QRectF(4, 4, 16, 16), 210 * 16, 140 * 16);
		p.drawPolyline(QPolygonF{{19.5, 3.5}, {19, 8}, {14.5, 7.5}});
		p.drawPolyline(QPolygonF{{4.5, 20.5}, {5, 16}, {9.5, 16.5}});
		break;
	case Icon::Info:
		p.drawEllipse(QRectF(3, 3, 18, 18));
		line(12, 11, 12, 17);
		line(12, 7.4, 12, 7.5);
		break;
	case Icon::Question:
	{
		p.drawEllipse(QRectF(3, 3, 18, 18));
		QPainterPath question(QPointF(9.5, 9));
		question.cubicTo(9.5, 5.8, 15, 5.8, 15, 9);
		question.cubicTo(15, 11, 12, 11, 12, 13);
		p.drawPath(question);
		line(12, 16.5, 12, 16.6);
		break;
	}
	case Icon::Warning:
	case Icon::Error:
		if (type == Icon::Warning)
		{
			p.drawPolygon(QPolygonF{{12, 3}, {21.5, 20}, {2.5, 20}});
		}
		else
		{
			p.drawEllipse(QRectF(3, 3, 18, 18));
		}
		line(12, 8.6, 12, 12.8);
		line(12, 16.3, 12, 16.4);
		break;
	case Icon::Eye:
	{
		QPainterPath eye(QPointF(2.5, 12));
		eye.cubicTo(7, 4.5, 17, 4.5, 21.5, 12);
		eye.cubicTo(17, 19.5, 7, 19.5, 2.5, 12);
		p.drawPath(eye);
		p.drawEllipse(QPointF(12, 12), 3.2, 3.2);
		break;
	}
	case Icon::Fullscreen:
		p.drawPolyline(QPolygonF{{4, 9}, {4, 4}, {9, 4}});
		p.drawPolyline(QPolygonF{{15, 4}, {20, 4}, {20, 9}});
		p.drawPolyline(QPolygonF{{20, 15}, {20, 20}, {15, 20}});
		p.drawPolyline(QPolygonF{{9, 20}, {4, 20}, {4, 15}});
		break;
	case Icon::Close:
		line(6, 6, 18, 18);
		line(18, 6, 6, 18);
		break;
	case Icon::Keyboard:
		p.drawRoundedRect(QRectF(2.5, 6, 19, 12), 2, 2);
		for (double x : {6.5, 10.2, 13.8, 17.5})
		{
			line(x, 10, x, 10.1);
		}
		line(8, 14.5, 16, 14.5);
		break;
	case Icon::Folder:
		p.drawPolygon(QPolygonF{{3, 5.5}, {9.5, 5.5}, {11.5, 8}, {21, 8}, {21, 19}, {3, 19}});
		break;
	case Icon::Window:
		p.drawRoundedRect(QRectF(3, 4, 18, 16), 2, 2);
		line(3, 9, 21, 9);
		line(6, 6.5, 6.1, 6.5);
		break;
	case Icon::Power:
		p.drawArc(QRectF(4, 5, 16, 16), 120 * 16, 300 * 16);
		line(12, 3, 12, 12);
		break;
	case Icon::Briefcase:
		p.drawRoundedRect(QRectF(3, 8, 18, 12), 2, 2);
		p.drawPolyline(QPolygonF{{9, 8}, {9, 4.5}, {15, 4.5}, {15, 8}});
		line(3, 13, 21, 13);
		break;
	case Icon::Globe:
		p.drawEllipse(QRectF(3, 3, 18, 18));
		p.drawEllipse(QRectF(8, 3, 8, 18));
		line(3, 12, 21, 12);
		break;
	case Icon::Download:
		line(12, 4, 12, 15);
		p.drawPolyline(QPolygonF{{7, 10}, {12, 15}, {17, 10}});
		p.drawPolyline(QPolygonF{{4, 17}, {4, 20}, {20, 20}, {20, 17}});
		break;
	case Icon::Filter:
		p.drawPolygon(QPolygonF{{3, 4.5}, {21, 4.5}, {14, 12.5}, {14, 19.5}, {10, 17.5}, {10, 12.5}});
		break;
	case Icon::ChevronRight:
		p.drawPolyline(QPolygonF{{9, 6}, {15, 12}, {9, 18}});
		break;
	case Icon::ChevronDown:
		p.drawPolyline(QPolygonF{{6, 9}, {12, 15}, {18, 9}});
		break;
	case Icon::Check:
		p.drawPolyline(QPolygonF{{5, 12}, {10, 17}, {19, 7}});
		break;
	case Icon::Key:
		p.drawEllipse(QPointF(7.5, 15.5), 4, 4);
		line(10.5, 12.5, 20.5, 2.5);
		line(17, 6, 20, 9);
		line(14, 9, 16.5, 11.5);
		break;
	case Icon::Plus:
		line(12, 5, 12, 19);
		line(5, 12, 19, 12);
		break;
	case Icon::Clock:
		p.drawEllipse(QRectF(3, 3, 18, 18));
		p.drawPolyline(QPolygonF{{12, 7}, {12, 12}, {15.5, 14}});
		break;
	case Icon::Home:
		p.drawPolyline(QPolygonF{{3.5, 11}, {12, 3.5}, {20.5, 11}});
		p.drawPolyline(QPolygonF{{6, 9.5}, {6, 20}, {18, 20}, {18, 9.5}});
		p.drawPolyline(QPolygonF{{10, 20}, {10, 14}, {14, 14}, {14, 20}});
		break;
	case Icon::Sun:
		p.drawEllipse(QPointF(12, 12), 4, 4);
		for (int i = 0; i < 8; ++i)
		{
			const double angle = i * M_PI / 4;
			line(12 + 6.8 * std::cos(angle), 12 + 6.8 * std::sin(angle), 12 + 9 * std::cos(angle), 12 + 9 * std::sin(angle));
		}
		break;
	case Icon::Moon:
	{
		QPainterPath moon(QPointF(20, 14.5));
		moon.cubicTo(13.5, 17.5, 6, 12, 9.5, 4);
		moon.cubicTo(3, 5, 1.5, 14, 8, 19.5);
		moon.cubicTo(13, 23, 19, 19, 20, 14.5);
		p.drawPath(moon);
		break;
	}
	case Icon::Send:
		p.drawPolygon(QPolygonF{{21, 3}, {3, 10.5}, {10, 13.5}, {13, 21}});
		line(10, 13.5, 21, 3);
		break;
	case Icon::Volume:
		p.drawPolygon(QPolygonF{{3.5, 9.5}, {8, 9.5}, {13, 5}, {13, 19}, {8, 14.5}, {3.5, 14.5}});
		p.drawArc(QRectF(11, 8, 8, 8), -50 * 16, 100 * 16);
		p.drawArc(QRectF(10, 4.5, 14, 15), -50 * 16, 100 * 16);
		break;
	case Icon::Cast:
		p.drawPolyline(QPolygonF{{3, 7}, {3, 5}, {21, 5}, {21, 19}, {14, 19}});
		p.drawArc(QRectF(-4, 12, 16, 16), 0, 90 * 16);
		p.drawArc(QRectF(-1, 15, 10, 10), 0, 90 * 16);
		line(3, 20, 3.1, 20);
		break;
	case Icon::Undo:
		p.drawPolyline(QPolygonF{{8, 5}, {3.5, 9.5}, {8, 14}});
		{
			QPainterPath arrow(QPointF(4, 9.5));
			arrow.lineTo(14, 9.5);
			arrow.cubicTo(19, 9.5, 20.5, 19, 13, 19);
			arrow.lineTo(9, 19);
			p.drawPath(arrow);
		}
		break;
	case Icon::Device:
		p.drawRoundedRect(QRectF(6.5, 2.5, 11, 19), 2, 2);
		line(10.5, 18.3, 13.5, 18.3);
		break;
	case Icon::Pulse:
		p.drawPolyline(QPolygonF{{2.5, 12}, {7, 12}, {9.5, 5}, {13.5, 19}, {16, 12}, {21.5, 12}});
		break;
	case Icon::Tag:
		p.drawPolygon(QPolygonF{{3, 12.5}, {3, 4.5}, {11, 4.5}, {21, 14.5}, {13, 21.5}});
		p.drawEllipse(QPointF(7.5, 9), 1.2, 1.2);
		break;
	case Icon::Usb:
		line(12, 3, 12, 18);
		p.drawEllipse(QPointF(12, 19.5), 1.8, 1.8);
		p.drawPolyline(QPolygonF{{12, 12}, {7, 9}, {7, 7}});
		p.drawRect(QRectF(5.5, 5, 3, 2));
		p.drawPolyline(QPolygonF{{12, 9}, {17, 7}, {17, 6}});
		p.drawEllipse(QPointF(17, 5), 1.2, 1.2);
		break;
	case Icon::Mic:
		p.drawRoundedRect(QRectF(9, 3, 6, 11), 3, 3);
		p.drawArc(QRectF(5.5, 8, 13, 10), 180 * 16, 180 * 16);
		line(12, 18, 12, 21);
		line(8.5, 21, 15.5, 21);
		break;
	case Icon::Printer:
		p.drawPolyline(QPolygonF{{7, 8}, {7, 3.5}, {17, 3.5}, {17, 8}});
		p.drawRoundedRect(QRectF(3, 8, 18, 8.5), 2, 2);
		p.drawRect(QRectF(7, 13, 10, 7.5));
		break;
	case Icon::Bluetooth:
		p.drawPolyline(QPolygonF{{7, 8}, {17, 16}, {12, 20.5}, {12, 3.5}, {17, 8}, {7, 16}});
		break;
	case Icon::Disc:
		p.drawEllipse(QRectF(3, 3, 18, 18));
		p.drawEllipse(QPointF(12, 12), 3, 3);
		break;
	case Icon::Users:
		p.drawEllipse(QPointF(9, 8), 3.4, 3.4);
		p.drawArc(QRectF(2.5, 13, 13, 12), 0, 180 * 16);
		p.drawEllipse(QPointF(17, 9), 2.6, 2.6);
		p.drawArc(QRectF(14.5, 14, 8, 8), 0, 130 * 16);
		break;
	case Icon::CheckCircle:
		p.drawEllipse(QRectF(3, 3, 18, 18));
		p.drawPolyline(QPolygonF{{8, 12.3}, {11, 15.3}, {16.2, 9.2}});
		break;
	case Icon::Card:
		p.drawRoundedRect(QRectF(3, 5, 18, 14), 2, 2);
		line(3, 10, 21, 10);
		line(6.5, 15, 10, 15);
		break;
	case Icon::Doc:
		p.drawPolyline(QPolygonF{{14, 3.5}, {6, 3.5}, {6, 20.5}, {18, 20.5}, {18, 8}, {14, 3.5}, {14, 8}, {18, 8}});
		line(9, 13, 15, 13);
		line(9, 16.5, 15, 16.5);
		break;
	case Icon::Wifi:
		p.drawArc(QRectF(2.5, 7, 19, 19), 50 * 16, 80 * 16);
		p.drawArc(QRectF(6, 11, 12, 12), 45 * 16, 90 * 16);
		line(12, 19, 12, 19.1);
		break;
	case Icon::Trash:
		line(4, 6.5, 20, 6.5);
		p.drawPolyline(QPolygonF{{9, 6.5}, {9, 4}, {15, 4}, {15, 6.5}});
		p.drawPolyline(QPolygonF{{6, 6.5}, {7, 20.5}, {17, 20.5}, {18, 6.5}});
		line(10, 10.5, 10, 17);
		line(14, 10.5, 14, 17);
		break;
	case Icon::Sliders:
		line(4, 7, 20, 7);
		line(4, 17, 20, 17);
		p.drawEllipse(QPointF(9, 7), 2.4, 2.4);
		p.drawEllipse(QPointF(15, 17), 2.4, 2.4);
		break;
	case Icon::Chip:
		p.drawRoundedRect(QRectF(6, 6, 12, 12), 2, 2);
		p.drawRect(QRectF(9.5, 9.5, 5, 5));
		for (double v : {9.0, 15.0})
		{
			line(v, 3, v, 6);
			line(v, 18, v, 21);
			line(3, v, 6, v);
			line(18, v, 21, v);
		}
		break;
	}

	p.restore();
}



QIcon MapTheme::icon(Icon type, const QColor& color)
{
	// Маски из menu-icons.svg в четырёхкратном разрешении для сборок без QtSvg.
	static const QList<Icon> symbols{
		Icon::Monitor, Icon::Lock, Icon::Message, Icon::Shield, Icon::External,
		Icon::Folder, Icon::Play, Icon::Globe, Icon::Download, Icon::Refresh,
		Icon::Camera, Icon::Power, Icon::Person, Icon::Back, Icon::Eye,
		Icon::Fullscreen, Icon::Window, Icon::Keyboard, Icon::ChevronRight, Icon::AutoSize,
		Icon::Align, Icon::Grid, Icon::Heart, Icon::Layers, Icon::Building};
	static const QPixmap sheet(QStringLiteral(":/master/menu-icons.png"));
	const auto column = symbols.indexOf(type);
	if (column >= 0 && !sheet.isNull())
	{
		const auto side = sheet.height();
		auto glyph = sheet.copy(column * side, 0, side, side);
		QPainter ink(&glyph);
		ink.setCompositionMode(QPainter::CompositionMode_SourceIn);
		ink.fillRect(glyph.rect(), color);
		ink.end();
		return QIcon(glyph);
	}
	QPixmap pixmap(48, 48);
	pixmap.fill(Qt::transparent);
	QPainter painter(&pixmap);
	paintIcon(painter, type, pixmap.rect(), color);
	painter.end();
	return {pixmap};
}



QIcon MapTheme::menuIcon(Icon type, const QColor& color)
{
	auto result = icon(type, color);
	const auto active = icon(type, color == Error ? ErrorText : PrimaryPressed).pixmap(48, 48);
	result.addPixmap(active, QIcon::Active);
	result.addPixmap(active, QIcon::Selected);
	result.addPixmap(active, QIcon::Normal, QIcon::On);
	result.addPixmap(active, QIcon::Active, QIcon::On);
	return result;
}


void MapTheme::setPicture(QPushButton* button, Icon type)
{
	const auto kind = button->property("kind").toString();
	const auto color = kind == QLatin1String("primary") ? Surface :
					   kind == QLatin1String("danger") ? ErrorText :
					   kind == QLatin1String("soft") ? TextPrimary :
					   kind == QLatin1String("outline") ? TextPrimary : TextSecondary;
	auto picture = icon(type, color);
	picture.addPixmap(icon(type, Disabled).pixmap(48, 48), QIcon::Disabled);
	button->setIcon(picture);
	if (button->text().isEmpty() == false)
	{
		button->setText(QStringLiteral("  ") + button->text());
	}
}



void MapTheme::ComboBox::paintEvent(QPaintEvent* event)
{
	QComboBox::paintEvent(event);
	QPainter painter(this);
	const QRectF tile(width() - 31, (height() - 24) / 2.0, 24, 24);
	painter.setRenderHint(QPainter::Antialiasing);
	if (objectName() == QStringLiteral("computersRoom"))
	{
		paintIcon(painter, Icon::ChevronDown, tile.adjusted(2, 2, -2, -2), isEnabled() ? Primary : Disabled);
		return;
	}
	// строки «Панели управления»: простая стрелка без плашки, как на макетах
	if (property("plainChevron").toBool())
	{
		paintIcon(painter, Icon::ChevronDown, tile.adjusted(2, 2, -2, -2), isEnabled() ? TextSecondary : Disabled);
		return;
	}
	painter.setPen(Qt::NoPen);
	painter.setBrush(isEnabled() ? (hasFocus() ? SelectedBackground : PrimaryLight) : Neutral);
	painter.drawRoundedRect(tile, 5, 5);
	paintIcon(painter, Icon::ChevronDown, tile.adjusted(3, 3, -3, -3), isEnabled() ? PrimaryText : Disabled);
}



void MapTheme::MenuButton::keyPressEvent(QKeyEvent* event)
{
	if (menu() && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter || event->key() == Qt::Key_Down))
	{
		showMenu();
		return;
	}
	QPushButton::keyPressEvent(event);
}



void MapTheme::MenuButton::paintEvent(QPaintEvent* event)
{
	QPushButton::paintEvent(event);
	if (text().isEmpty())
	{
		return; // кнопка-значок: стрелке негде стоять
	}
	QPainter painter(this);
	paintIcon(painter, Icon::ChevronDown, QRectF(width() - 30, (height() - 20) / 2.0, 20, 20),
			  isEnabled() ? PrimaryText : Disabled);
}



void MapTheme::CheckBox::paintEvent(QPaintEvent* event)
{
	QCheckBox::paintEvent(event);
	if (checkState() == Qt::Unchecked)
	{
		return;
	}

	QStyleOptionButton option;
	initStyleOption(&option);
	QPainter painter(this);
	painter.setRenderHint(QPainter::Antialiasing);
	painter.setPen(QPen(Surface, 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
	const QRectF box = style()->subElementRect(QStyle::SE_CheckBoxIndicator, &option, this);
	const auto at = [&box](double x, double y) { return box.topLeft() + QPointF(box.width() * x, box.height() * y); };
	if (checkState() == Qt::PartiallyChecked)
	{
		painter.drawLine(at(0.25, 0.5), at(0.75, 0.5));
	}
	else
	{
		painter.drawPolyline(QPolygonF{at(0.22, 0.52), at(0.42, 0.72), at(0.8, 0.3)});
	}
}



QPalette MapTheme::palette()
{
	// явная светлая палитра: тёмная тема Windows не должна давать тёмные элементы на белом
	QPalette palette;
	for (auto role : {QPalette::Window, QPalette::Base, QPalette::Button, QPalette::Light, QPalette::ToolTipBase})
	{
		palette.setColor(role, Surface);
	}
	for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText, QPalette::ToolTipText, QPalette::HighlightedText})
	{
		palette.setColor(role, TextPrimary);
	}
	palette.setColor(QPalette::AlternateBase, Background);
	palette.setColor(QPalette::PlaceholderText, TextSecondary);
	palette.setColor(QPalette::Mid, Border);
	palette.setColor(QPalette::Dark, Wall);
	palette.setColor(QPalette::Highlight, SelectedBackground);
	palette.setColor(QPalette::Accent, Primary);
	palette.setColor(QPalette::Link, PrimaryText);
	for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
	{
		palette.setColor(QPalette::Disabled, role, Disabled);
	}
	return palette;
}


void MapTheme::HeaderBand::paintEvent(QPaintEvent* event)
{
	QFrame::paintEvent(event);
	if (!property("waves").toBool())
		return;
	QPainter painter(this);
	painter.setRenderHint(QPainter::Antialiasing);
	painter.translate(width(), height());
	painter.scale(std::min(width() * 0.32, 320.0), height());
	QPainterPath wave;
	wave.moveTo(-1, 0);
	wave.cubicTo(-0.8, -0.65, -0.55, -0.12, -0.3, -0.55);
	wave.quadTo(-0.12, -0.95, 0, -1);
	wave.lineTo(0, 0);
	wave.closeSubpath();
	painter.fillPath(wave, PrimaryLight);
	painter.scale(0.60, 0.82);
	painter.fillPath(wave, SelectedBackground);
}

QPixmap MapTheme::badge(Icon symbol, const QColor& ink, const QColor& fill)
{
	QPixmap pixmap(88, 88);
	pixmap.setDevicePixelRatio(2);
	pixmap.fill(Qt::transparent);
	QPainter painter(&pixmap);
	painter.setRenderHint(QPainter::Antialiasing);
	painter.setPen(Qt::NoPen);
	painter.setBrush(fill);
	painter.drawRoundedRect(QRectF(0, 0, 44, 44), 10, 10);
	MapTheme::paintIcon(painter, symbol, QRectF(9, 9, 26, 26), ink);
	return pixmap;
}


namespace
{

class VeilWidget : public QWidget
{
public:
	explicit VeilWidget(QWidget* parent) :
		QWidget(parent)
	{
		setObjectName(QStringLiteral("scrim"));
		setAttribute(Qt::WA_NoSystemBackground);
		setGeometry(parent->rect());
	}

protected:
	void paintEvent(QPaintEvent*) override
	{
		QPainter painter(this);
		auto color = MapTheme::TextPrimary;
		color.setAlphaF(0.45);
		painter.fillRect(rect(), color);
	}
};

}

MapTheme::Scrim::Scrim(QWidget* parent)
{
	const auto top = parent ? parent->window() : nullptr;
	// окно ещё не показано (проверка mapcheck, offscreen) — затемнять нечего
	if (top == nullptr || top->isVisible() == false)
	{
		return;
	}
	m_veil = new VeilWidget(top);
	m_veil->show();
	m_veil->raise();
	MapTheme::reveal(m_veil, false);
}

MapTheme::Scrim::~Scrim()
{
	delete m_veil;
}

bool MapTheme::confirmDestructive(QWidget* parent, const QString& title, const QString& text,
								  const QString& action)
{
	Scrim scrim(parent);
	QDialog dialog(parent);
	dialog.setObjectName(QStringLiteral("confirmationDialog"));
	dialog.setWindowTitle(title);
	dialog.setMinimumWidth(460);
	dialog.setMaximumWidth(540);

	auto layout = new QVBoxLayout(&dialog);
	layout->setContentsMargins(2, 2, 2, 2);	// не закрывать красную рамку окна
	layout->setSpacing(0);
	auto body = new QVBoxLayout;
	body->setContentsMargins(22, 20, 22, 18);
	body->setSpacing(12);
	auto header = new QHBoxLayout;
	header->setSpacing(14);
	auto badge = new QLabel;
	badge->setPixmap(MapTheme::badge(Icon::Warning, ErrorText, ErrorLight));
	header->addWidget(badge, 0, Qt::AlignVCenter);
	auto heading = new QLabel(title);
	heading->setTextFormat(Qt::PlainText);
	heading->setWordWrap(true);
	heading->setProperty("kind", QStringLiteral("heading"));
	header->addWidget(heading, 1);
	body->addLayout(header);

	auto details = new QLabel(text);
	details->setObjectName(QStringLiteral("confirmationDetail"));
	details->setWordWrap(true);
	details->setOpenExternalLinks(false);
	body->addWidget(details);
	layout->addLayout(body);

	auto footer = new QFrame;
	footer->setObjectName(QStringLiteral("confirmationFooter"));
	auto buttons = new QHBoxLayout(footer);
	buttons->setContentsMargins(24, 16, 24, 16);
	buttons->setSpacing(10);
	buttons->addStretch();
	auto cancel = new QPushButton(QStringLiteral("Отмена"));
	cancel->setObjectName(QStringLiteral("cancelConfirmation"));
	cancel->setProperty("kind", QStringLiteral("cancel"));
	auto confirm = new QPushButton(action);
	confirm->setObjectName(QStringLiteral("confirmAction"));
	confirm->setProperty("kind", QStringLiteral("destructive"));
	buttons->addWidget(cancel);
	buttons->addWidget(confirm);
	layout->addWidget(footer);
	QObject::connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
	QObject::connect(confirm, &QPushButton::clicked, &dialog, &QDialog::accept);
	cancel->setDefault(true);
	cancel->setFocus();
	return dialog.exec() == QDialog::Accepted;
}



namespace
{

// щелчок мышью не оставляет на кнопке рамку фокуса — она появляется только при переходе с клавиатуры
class ThemeStyle : public QProxyStyle
{
public:
	ThemeStyle() :
		QProxyStyle(QStringLiteral("Fusion"))
	{
	}

	int styleHint(StyleHint hint, const QStyleOption* option, const QWidget* widget,
				  QStyleHintReturn* data) const override
	{
		if (hint == SH_DialogButtonLayout)
		{
			return QDialogButtonBox::MacLayout;	// «Отмена» слева от главной кнопки, как в окнах команд
		}
		return hint == SH_Button_FocusPolicy ? int(Qt::TabFocus)
											 : QProxyStyle::styleHint(hint, option, widget, data);
	}

	int pixelMetric(PixelMetric metric, const QStyleOption* option, const QWidget* widget) const override
	{
		if (metric == PM_SmallIconSize && qobject_cast<const QMenu*>(widget))
		{
			const auto name = widget->objectName();
			return name == QStringLiteral("groupPowerMenu") || name == QStringLiteral("groupSessionMenu") ||
				   name == QStringLiteral("groupToolsMenu") ? 28 : 20;
		}
		return metric == PM_MessageBoxIconSize ? 44 : QProxyStyle::pixelMetric(metric, option, widget);
	}

	QIcon standardIcon(StandardPixmap pixmap, const QStyleOption* option, const QWidget* widget) const override
	{
		using namespace MapTheme;
		switch (pixmap)
		{
		case SP_MessageBoxInformation: return QIcon(badge(Icon::Info, TextPrimary, Neutral));
		case SP_MessageBoxQuestion: return QIcon(badge(Icon::Question, PrimaryText, PrimaryLight));
		case SP_MessageBoxWarning: return QIcon(badge(Icon::Warning, WarningText, WarningLight));
		case SP_MessageBoxCritical: return QIcon(badge(Icon::Error, ErrorText, ErrorLight));
		default: return QProxyStyle::standardIcon(pixmap, option, widget);
		}
	}
};


#ifdef Q_OS_WIN
// заголовок окна белый: иначе Windows красит активный в тёмный или акцентный цвет
class LightCaption : public QObject
{
public:
	using QObject::QObject;

	bool eventFilter(QObject* object, QEvent* event) override
	{
		const auto widget = event->type() == QEvent::Show ? qobject_cast<QWidget*>(object) : nullptr;
		if (widget && widget->isWindow())
		{
			using SetAttribute = HRESULT (WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
			static const auto set = reinterpret_cast<SetAttribute>(reinterpret_cast<void*>(GetProcAddress(
				LoadLibraryExW(L"dwmapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32), "DwmSetWindowAttribute")));
			if (set)
			{
				const auto window = reinterpret_cast<HWND>(widget->winId());
				const COLORREF back = RGB(MapTheme::Surface.red(), MapTheme::Surface.green(), MapTheme::Surface.blue());
				const COLORREF text = RGB(MapTheme::TextPrimary.red(), MapTheme::TextPrimary.green(), MapTheme::TextPrimary.blue());
				set(window, 35, &back, sizeof(back));	// DWMWA_CAPTION_COLOR, только Windows 11
				set(window, 36, &text, sizeof(text));	// DWMWA_TEXT_COLOR
			}
		}
		return false;
	}
};
#endif


// окна из официального ядра и плагинов (вход, таймер выключения) пересобрать нельзя:
// шапка со значком и подписи над полями добавляются при показе
class DialogDecorator : public QObject
{
public:
	using QObject::QObject;

	bool eventFilter(QObject* object, QEvent* event) override
	{
		if (event->type() != QEvent::Show)
		{
			return false;
		}
		const auto dialog = qobject_cast<QDialog*>(object);
		if (dialog == nullptr || dialog->property("decorated").toBool())
		{
			return false;
		}
		using namespace MapTheme;
		const auto name = dialog->objectName();
		if (qobject_cast<QMessageBox*>(dialog))
		{
			dialog->setProperty("decorated", true);
			dialog->setMinimumWidth(460);
			if (const auto buttons = dialog->findChild<QDialogButtonBox*>())
			{
				buttons->setAttribute(Qt::WA_StyledBackground);
			}
			// без пояснения текст и есть всё сообщение: длинный набираем обычным шрифтом, а не заголовком
			const auto box = static_cast<QMessageBox*>(dialog);
			const auto label = dialog->findChild<QLabel*>(QStringLiteral("qt_msgbox_label"));
			if (label && box->informativeText().isEmpty() && box->text().size() > 80)
			{
				label->setProperty("long", true);
				label->style()->unpolish(label);
				label->style()->polish(label);
			}
			dialog->adjustSize();
			return false;
		}
		struct Spec { Icon icon; QString title, ok; };
		static const QHash<QString, Spec> specs{
			{QStringLiteral("PasswordDialog"), {Icon::Lock, QStringLiteral("Вход в Veyon CCU"), QStringLiteral("Войти")}},
			{QStringLiteral("UserLoginDialog"), {Icon::Person, QStringLiteral("Войти на компьютер"), QStringLiteral("Войти")}},
			{QStringLiteral("PowerDownTimeInputDialog"), {Icon::Power, QStringLiteral("Выключить с задержкой"), QStringLiteral("Запустить таймер")}}};
		const auto spec = specs.find(name);
		const auto root = qobject_cast<QVBoxLayout*>(dialog->layout());
		if (spec == specs.end() || root == nullptr)
		{
			return false;
		}
		dialog->setProperty("decorated", true);
		dialog->setWindowTitle(spec->title);
		dialog->setMinimumWidth(460);
		root->setContentsMargins(24, 22, 24, 18);
		root->setSpacing(14);

		auto header = new QHBoxLayout;
		header->setSpacing(14);
		auto badgeLabel = new QLabel;
		badgeLabel->setPixmap(badge(spec->icon, PrimaryPressed, PrimaryLight));
		auto title = new QLabel(spec->title);
		title->setProperty("kind", QStringLiteral("heading"));
		header->addWidget(badgeLabel);
		header->addWidget(title, 1);
		root->insertLayout(0, header);

		// «подпись — поле» в две колонки превращается в подпись над полем
		for (int i = 0; i < root->count(); ++i)
		{
			if (const auto grid = qobject_cast<QGridLayout*>(root->itemAt(i)->layout()); grid && grid->columnCount() == 2)
			{
				QList<QLayoutItem*> items;
				while (grid->count() > 0)
				{
					items.append(grid->takeAt(0));
				}
				grid->setVerticalSpacing(6);
				for (int n = 0; n + 1 < items.size(); n += 2)
				{
					grid->addItem(items[n], n, 0);
					grid->addItem(items[n + 1], n + 1, 0);
				}
			}
		}
		if (const auto password = dialog->findChild<QLineEdit*>(QStringLiteral("password")))
		{
			const auto reveal = password->addAction(icon(Icon::Eye), QLineEdit::TrailingPosition);
			reveal->setCheckable(true);
			reveal->setToolTip(QStringLiteral("Показать пароль"));
			QObject::connect(reveal, &QAction::toggled, password, [password](bool shown) {
				password->setEchoMode(shown ? QLineEdit::Normal : QLineEdit::Password);
			});
		}
		if (const auto buttons = dialog->findChild<QDialogButtonBox*>())
		{
			buttons->setAttribute(Qt::WA_StyledBackground);
			if (const auto ok = buttons->button(QDialogButtonBox::Ok))
			{
				ok->setText(spec->ok);
			}
			if (const auto cancel = buttons->button(QDialogButtonBox::Cancel))
			{
				cancel->setText(QStringLiteral("Отмена"));
			}
		}
		dialog->adjustSize();
		return false;
	}
};


class ListDelegate : public QStyledItemDelegate
{
public:
	explicit ListDelegate(QComboBox* combo) : QStyledItemDelegate(combo), m_combo(combo) {}

	QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
	{
		const auto size = QStyledItemDelegate::sizeHint(option, index);
		const int rowHeight = m_combo->objectName() == QStringLiteral("computersRoom") ? 40 : 36;
		return {size.width(), isSeparator(index) ? 9 : rowHeight};
	}

	void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
	{
		if (isSeparator(index))
		{
			painter->fillRect(QRect(option.rect.left() + 8, option.rect.center().y(), option.rect.width() - 16, 1),
							  MapTheme::Border);
			return;
		}
		if (m_combo->objectName() == QStringLiteral("computersRoom"))
		{
			using namespace MapTheme;
			const bool current = index.row() == m_combo->currentIndex();
			const bool highlighted = option.state.testFlag(QStyle::State_Selected);
			const auto bounds = option.rect.adjusted(2, 1, -2, -1);
			painter->save();
			painter->setRenderHint(QPainter::Antialiasing);
			painter->setPen(Qt::NoPen);
			painter->setBrush(current ? SelectedBackground : highlighted ? Neutral : Surface);
			painter->drawRoundedRect(bounds, 8, 8);
			const auto color = current ? PrimaryText : TextPrimary;
			const auto icon = index.data(Qt::UserRole).toUuid().isNull() ? Icon::Gear : Icon::Monitor;
			paintIcon(*painter, icon, QRectF(bounds.left() + 10, bounds.center().y() - 10, 20, 20),
					  current ? PrimaryPressed : TextSecondary);
			const auto label = bounds.adjusted(38, 0, -28, 0);
			painter->setPen(color);
			painter->drawText(label, Qt::AlignVCenter | Qt::AlignLeft,
							  option.fontMetrics.elidedText(index.data().toString(), Qt::ElideRight, label.width()));
			painter->restore();
		}
		else
		{
			QStyledItemDelegate::paint(painter, option, index);
		}
		if (index.row() == m_combo->currentIndex())
		{
			MapTheme::paintIcon(*painter, MapTheme::Icon::Check,
								QRectF(option.rect.right() - 25, option.rect.center().y() - 9, 18, 18),
								MapTheme::PrimaryText);
		}
	}

private:
	static bool isSeparator(const QModelIndex& index)
	{
		return index.data(Qt::AccessibleDescriptionRole).toString() == QLatin1String("separator");
	}

	QComboBox* m_combo;
};

}



MapTheme::ComboBox::ComboBox()
{
	setItemDelegate(new ListDelegate(this));
}



void MapTheme::apply()
{
	// шрифты из resources/fonts.qrc; плагины живут в том же процессе и видят их же
	for (const auto name : {"Inter-Regular", "Inter-Medium", "Inter-SemiBold", "Manrope-variable"})
	{
		QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/%1.ttf").arg(QLatin1String(name)));
	}
	auto font = QApplication::font();
	font.setFamilies({QStringLiteral("Inter"), QStringLiteral("Segoe UI")});
	QApplication::setFont(font);
	QApplication::setStyle(new ThemeStyle);
	QGuiApplication::styleHints()->setColorScheme(Qt::ColorScheme::Light);
#ifdef Q_OS_WIN
	qApp->installEventFilter(new LightCaption(qApp));
#endif
	qApp->installEventFilter(new DialogDecorator(qApp));
	QApplication::setPalette(palette());
	qApp->setStyleSheet(styleSheet());
}



QString MapTheme::resolve(QString style)
{
#define MAP_THEME_ENTRY(color, value) {QStringLiteral(#color), color.name()},
	static const QHash<QString, QString> colors{MAP_THEME_COLORS(MAP_THEME_ENTRY)};
#undef MAP_THEME_ENTRY

	static const QRegularExpression token(QStringLiteral("@(\\w+)"));
	for (auto match = token.match(style); match.hasMatch(); match = token.match(style, match.capturedStart() + 1))
	{
		const auto color = colors.value(match.captured(1));
		Q_ASSERT_X(color.isEmpty() == false, "MapTheme::resolve", qPrintable(match.captured()));
		style.replace(match.capturedStart(), match.capturedLength(), color);
	}
	return style;
}



QString MapTheme::styleSheet()
{
	return resolve(QStringLiteral(R"(
QStackedWidget > QWidget, #settingsPage, #computersPage { background: transparent; color: @TextPrimary; }
#pages { background: @Background; }
QDialog, QStackedWidget > QDialog { background: @Surface; color: @TextPrimary; }
QLabel { background: transparent; color: @TextPrimary; font-size: 15px; }
#confirmationDialog { border: 2px solid @Error; }
#confirmationDialog QLabel#confirmationDetail { color: @TextSecondary; font-size: 15px; }
#confirmationDialog QPushButton { min-width: 96px; }
#confirmationDialog QFrame#confirmationFooter { background: @Surface; border: none; border-top: 1px solid @Border; }
QMessageBox QLabel#qt_msgbox_label { font-family: Manrope; font-size: 19px; font-weight: 800; padding: 6px 8px; }
QMessageBox QLabel#qt_msgbox_label[long="true"] { font-family: Inter; font-size: 15px; font-weight: 400; }
QMessageBox QLabel#qt_msgbox_informativelabel { color: @TextSecondary; font-size: 15px; padding: 0 8px; }
QInputDialog QLabel { font-size: 15px; font-weight: 600; padding: 4px 0; }
QInputDialog QDialogButtonBox { border-top: 1px solid @Border; padding-top: 8px; }
QMessageBox QDialogButtonBox, #PasswordDialog QDialogButtonBox, #UserLoginDialog QDialogButtonBox,
#PowerDownTimeInputDialog QDialogButtonBox { border-top: 1px solid @Border; padding-top: 10px; }
#PasswordDialog QLabel#label, #UserLoginDialog QLabel#label, #PowerDownTimeInputDialog QLabel#label_3 {
	color: @TextSecondary; padding: 0; }
#PasswordDialog QLabel#label_2, #PasswordDialog QLabel#label_3, #UserLoginDialog QLabel#label_2,
#UserLoginDialog QLabel#label_3 { font-weight: 600; }
#PasswordDialog QLineEdit, #UserLoginDialog QLineEdit { background: @InputBackground; border: 1px solid @Border;
	border-radius: 10px; padding: 0 14px; min-height: 40px; font-size: 15px; }
#PasswordDialog QLineEdit:focus, #UserLoginDialog QLineEdit:focus { background: @Surface; border: 2px solid @Primary; padding: 0 13px; }
#PowerDownTimeInputDialog QSpinBox { background: @InputBackground; border: 1px solid @Border; border-radius: 10px;
	min-height: 46px; font-family: Manrope; font-size: 22px; font-weight: 700; }
#PowerDownTimeInputDialog QSpinBox:focus { background: @Surface; border: 2px solid @Primary; }
#PowerDownTimeInputDialog QPushButton[kind="soft"] { min-width: 48px; max-width: 48px; padding: 0; font-size: 20px; }
#textInputDialog QLabel[kind="subheading"] { font-size: 15px; padding-bottom: 4px; }

#sidebar { background: @Surface; border: none; border-right: 1px solid @Border; }
#sidebar QLabel#appName { font-family: Manrope; font-size: 19px; font-weight: 800; }
#sidebar QLabel#college { font-size: 13px; color: @TextSecondary; }
#sidebar QPushButton { text-align: left; padding: 12px; border: none; border-radius: 10px;
	font-size: 15px; font-weight: 500; color: @TextPrimary; background: transparent; }
#sidebar QPushButton:hover { background: @PrimaryLight; }
#sidebar QPushButton:pressed { background: @SelectedBackground; }
#sidebar QPushButton:checked, #sidebar QPushButton:checked:hover { background: transparent; color: @PrimaryText; font-weight: 600; }
#sidebar QPushButton:focus { border: 2px solid @PrimaryPressed; padding: 10px; }
#roleCard { background: @Surface; border: 1px solid @Border; border-radius: 10px; }
#roleCard QLabel { font-size: 15px; font-weight: 600; }

QFrame[kind="card"] { background: @Surface; border: 1px solid @Border; border-radius: 12px; }
QFrame[kind="separator"] { background: @Border; max-height: 1px; min-height: 1px; border: none; }
QFrame[kind="divider"] { background: @Border; border: none; }
QLabel[kind="title"] { font-family: Manrope; font-size: 30px; font-weight: 800; }
QLabel[kind="heading"], QLabel[kind="large"] { font-family: Manrope; font-size: 19px; font-weight: 800; }
QLabel[kind="subheading"] { font-weight: 600; }
QLabel[kind="code"] { font-family: Manrope; font-size: 44px; font-weight: 800; color: @ActionFill; }
QLabel[kind="codeSmall"] { font-family: Manrope; font-size: 30px; font-weight: 800; color: @ActionFill; }
QLabel[kind="muted"] { color: @TextSecondary; }
QLabel[kind="error"] { color: @ErrorText; }
QLabel[kind="success"] { color: @SuccessText; }
QLabel[kind="online"], QLabel[kind="offline"], QLabel[kind="waiting"], QLabel[kind="failed"] {
	border-radius: 17px; padding: 8px 16px; font-weight: 600; }
QLabel[kind="online"] { background: @SuccessLight; color: @SuccessText; }
QLabel[kind="offline"] { background: @Neutral; color: @TextSecondary; }
QLabel[kind="waiting"] { background: @WarningLight; color: @WarningText; }
QLabel[kind="failed"] { background: @ErrorLight; color: @ErrorText; }
#settingsContent, #settingsScroll, #settingsScroll > QWidget { background: transparent; border: none; }

QPushButton { background: @Surface; color: @TextPrimary; border: 1px solid @Border; border-radius: 10px;
	padding: 8px 14px; min-height: 22px; font-size: 15px; font-weight: 600; }
QPushButton:hover { background: @Neutral; border-color: @BorderStrong; }
QPushButton:pressed { background: @Border; border-color: @BorderStrong; }
QPushButton:checked { background: @SelectedBackground; border-color: @SelectedBorder; color: @PrimaryText; }
QPushButton:focus { border: 2px solid @PrimaryPressed; padding: 7px 13px; }
QPushButton[kind="primary"], QDialog QPushButton:default {
	background: @ActionFill; border-color: @ActionFill; color: @Surface; font-weight: 700; }
QPushButton[kind="primary"]:hover, QDialog QPushButton:default:hover { background: @ActionHover; border-color: @ActionHover; }
QPushButton[kind="primary"]:pressed, QDialog QPushButton:default:pressed { background: @ActionPressed; border-color: @ActionPressed; }
QPushButton[kind="primary"]:focus { border: 2px solid @Primary; }
QDialog QPushButton[kind="primary"]:focus, QDialog QPushButton:default:focus { border: 2px solid @Primary; }
QPushButton[kind="outline"] { background: @Surface; border-color: @BorderStrong; color: @TextPrimary; }
QPushButton[kind="soft"] { background: @Neutral; border-color: @Border; color: @TextPrimary; }
QPushButton[kind="outline"]:hover { background: @Neutral; border-color: @Offline; }
QPushButton[kind="soft"]:hover { background: @Surface; border-color: @TextSecondary; }
QPushButton[kind="outline"]:pressed, QPushButton[kind="soft"]:pressed { background: @Border; }
QPushButton[kind="outline"]:focus { border-color: @Primary; }
QDialog QPushButton[kind="outline"]:focus, QPushButton[kind="soft"]:focus { border-color: @Primary; }
QPushButton[kind="danger"], QDialog QPushButton[kind="danger"] { background: @Surface; border-color: @Error; color: @ErrorText; }
QPushButton[kind="danger"]:hover, QDialog QPushButton[kind="danger"]:hover { background: @ErrorLight; border-color: @Error; }
QPushButton[kind="danger"]:pressed { background: @ErrorBorder; }
QPushButton[kind="danger"]:focus, QDialog QPushButton[kind="danger"]:focus { border: 2px solid @ErrorText; }
QDialog QPushButton[kind="destructive"] { background: @Error; border-color: @Error; color: @Surface; }
QDialog QPushButton[kind="destructive"]:hover { background: @ErrorHover; border-color: @ErrorHover; }
QDialog QPushButton[kind="destructive"]:pressed { background: @ErrorPressed; border-color: @ErrorPressed; }
QDialog QPushButton[kind="destructive"]:focus { border: 2px solid @ErrorBorder; }
QDialog QPushButton[kind="cancel"], QDialog QPushButton[kind="cancel"]:default {
	background: @Neutral; color: @TextPrimary; border-color: @BorderStrong; }
QDialog QPushButton[kind="cancel"]:hover { background: @Border; border-color: @BorderStrong; }
QDialog QPushButton[kind="cancel"]:pressed { background: @BorderStrong; }
QDialog QPushButton[kind="cancel"]:focus, QDialog QPushButton[kind="cancel"]:default:focus { border: 2px solid @Primary; }
QPushButton:disabled, QPushButton[kind]:disabled, QDialog QPushButton:disabled,
QDialog QPushButton[kind]:disabled, QDialog QPushButton:default:disabled {
	background: @ActionDisabled; border-color: @ActionDisabled; color: @TextSecondary; }
QPushButton[kind="link"] { border: none; border-radius: 4px; background: transparent; padding: 4px 0; min-height: 0;
	color: @TextSecondary; text-decoration: underline; }
QPushButton[kind="link"]:hover { color: @TextPrimary; background: @Neutral; }
QPushButton[kind="link"]:pressed { background: @Border; }
QPushButton[kind="link"]:focus { border: none; padding: 4px 0; background: @SelectedBackground; color: @PrimaryText; }
QPushButton[kind="link"]:disabled { background: transparent; color: @Disabled; }
QPushButton::menu-indicator { image: none; width: 0; }

QLabel[kind="pill"] { border-radius: 11px; padding: 3px 10px; font-size: 12px; font-weight: 600; background: @Neutral; color: @TextSecondary; }
QLabel[kind="pill"][tone="online"] { background: @SuccessLight; color: @SuccessText; }
QLabel[kind="pill"][tone="waiting"] { background: @WarningLight; color: @WarningText; }
QLabel[kind="pill"][tone="failed"] { background: @ErrorLight; color: @ErrorText; }
QLabel[kind="pill"][tone="group"] { background: @PrimaryLight; color: @PrimaryText; }
QLabel[kind="stat"] { font-family: Manrope; font-size: 24px; font-weight: 800; }
QPushButton[kind="chip"] { border-radius: 15px; padding: 3px 14px; min-height: 24px; font-size: 13px; font-weight: 600;
	background: @Surface; border: 1px solid @Border; color: @TextSecondary; }
QPushButton[kind="chip"]:hover { background: @Neutral; border-color: @BorderStrong; }
QPushButton[kind="chip"]:checked { background: @SelectedBackground; border-color: @SelectedBorder; color: @PrimaryText; }
QPushButton[kind="round"] { border-radius: 15px; padding: 0; min-height: 30px; min-width: 30px; max-width: 30px; max-height: 30px;
	background: @Surface; border: 1px solid @Border; }
QPushButton[kind="round"]:hover { background: @Primary; border-color: @Primary; }
QToolButton[kind="tile"], QToolButton[kind="rail"] { background: @Surface; border: 1px solid @Border; border-radius: 12px;
	color: @TextPrimary; font-size: 14px; font-weight: 600; padding: 10px 6px; }
QToolButton[kind="rail"] { border: none; background: transparent; font-size: 12px; font-weight: 500; color: @TextSecondary; padding: 8px 4px; }
QToolButton[kind="tile"]:hover, QToolButton[kind="rail"]:hover { background: @Neutral; }
QToolButton[kind="tile"]:pressed, QToolButton[kind="rail"]:pressed { background: @Border; }
QToolButton[kind="tile"]:checked, QToolButton[kind="rail"]:checked { background: @SelectedBackground; color: @PrimaryText; border-color: @SelectedBorder; }
QToolButton[kind="tile"][tone="danger"] { color: @ErrorText; }
QToolButton[kind="tile"]:disabled, QToolButton[kind="rail"]:disabled { color: @Disabled; background: @Surface; }
QFrame[kind="card"][selected="true"] { border: 2px solid @Primary; }
QFrame#boardGroupBar { background: @Surface; border: 1px solid @SelectedBorder; border-radius: 12px; }
QFrame#boardSegments { background: @Neutral; border: none; border-radius: 12px; }
QFrame#boardSegments QPushButton { background: transparent; border: none; border-radius: 9px; color: @TextSecondary; padding: 7px 12px; }
QFrame#boardSegments QPushButton:checked { background: @Surface; color: @TextPrimary; border: 1px solid @Border; }
QPushButton[kind="pick"] { text-align: left; border-radius: 10px; padding: 8px 12px; background: @Surface; border: 1px solid @Border; font-weight: 500; }
QPushButton[kind="pick"]:hover { background: @Neutral; }
QPushButton[kind="pick"]:checked { background: @PrimaryLight; border: 1px solid @SelectedBorder; color: @PrimaryText; }
QDialogButtonBox QPushButton { min-width: 96px; }

QLineEdit, QComboBox { background: @Surface; color: @TextPrimary; border: 1px solid @Border; border-radius: 10px;
	padding: 8px 14px; min-height: 22px; font-size: 15px; selection-background-color: @SelectedBorder; selection-color: @TextPrimary; }
QLineEdit:hover, QComboBox:hover { border-color: @BorderStrong; }
QComboBox:focus, QComboBox:on { border: 2px solid @Primary; padding: 7px 13px; }
QLineEdit:focus { border-color: @Primary; }
QPlainTextEdit { background: @Surface; color: @TextPrimary; border: 1px solid @Border; border-radius: 10px;
	padding: 8px 12px; font-size: 15px; selection-background-color: @SelectedBorder; selection-color: @TextPrimary; }
QPlainTextEdit:hover { border-color: @BorderStrong; }
QPlainTextEdit:focus { border-color: @Primary; }
QDialog QLineEdit:focus { border-color: @Primary; }
QLineEdit[invalid="true"] { border-bottom: 2px solid @Error; padding-bottom: 7px; }
QLineEdit:disabled, QComboBox:disabled { background: @Neutral; color: @Disabled; border-color: @Border; }
QComboBox { combobox-popup: 0; }
QComboBox:hover { border-color: @SelectedBorder; }
QComboBox::drop-down { border: none; width: 30px; }
QComboBox QAbstractItemView { background: @Surface; color: @TextPrimary; border: 1px solid @BorderStrong;
	border-radius: 12px; padding: 4px; outline: 0; font-size: 15px;
	selection-background-color: @SelectedBackground; selection-color: @PrimaryText; }
QComboBox QAbstractItemView::item { padding: 0 29px 0 8px; border-radius: 8px; color: @TextPrimary; }
QComboBox QAbstractItemView::item:hover, QComboBox QAbstractItemView::item:selected {
	background: @PrimaryLight; color: @TextPrimary; border-left: 3px solid @ActionFill; padding-left: 5px; }

QCheckBox { color: @TextPrimary; font-size: 15px; spacing: 8px; }
QCheckBox:disabled, QRadioButton:disabled { color: @Disabled; }
QCheckBox::indicator { width: 16px; height: 16px; border: 1px solid @Offline; border-radius: 5px; background: @Surface; }
QCheckBox::indicator:hover { border-color: @TextSecondary; }
QCheckBox::indicator:checked, QCheckBox::indicator:indeterminate { border-color: @PrimaryPressed; background: @PrimaryPressed; }
QCheckBox::indicator:focus { border: 2px solid @PrimaryText; }
QCheckBox::indicator:disabled { border-color: @Border; background: @Neutral; }
QCheckBox::indicator:checked:disabled { border-color: @BorderStrong; background: @BorderStrong; }
QRadioButton { color: @TextPrimary; font-size: 15px; spacing: 8px; }
QRadioButton::indicator { width: 16px; height: 16px; border: 1px solid @Offline; border-radius: 9px; background: @Surface; }
QRadioButton::indicator:hover { border-color: @TextSecondary; }
QRadioButton::indicator:checked { width: 8px; height: 8px; border: 5px solid @PrimaryPressed; }
QRadioButton::indicator:disabled { border-color: @Border; background: @Neutral; }

QMenu { background: @Surface; color: @TextPrimary; border: 1px solid @SelectedBorder; border-radius: 12px;
 padding: 5px; font-size: 15px; menu-scrollable: 1; max-height: 440px; }
QMenu::item { padding: 9px 26px; border: 1px solid transparent; border-radius: 8px; }
QMenu::item:checked, QMenu::item:selected { background: @SelectedBackground; color: @PrimaryText; }
QMenu::item:disabled { color: @Disabled; background: transparent; }
QMenu::icon { padding-left: 8px; }
QMenu::separator { height: 1px; background: @Border; margin: 4px 8px; }
QMenu QSlider { margin: 8px 16px; }
QMenu#groupSessionMenu::item:selected, QMenu#groupToolsMenu::item:selected { font-weight: 600; }
QSpinBox, QDoubleSpinBox { background: @Surface; color: @TextPrimary; border: 1px solid @BorderStrong;
	border-radius: 10px; min-height: 24px; padding: 4px 7px; }
QSpinBox:focus, QDoubleSpinBox:focus { border-color: @Primary; }

#computersRoom { background: @Surface; border: 1px solid @Primary; font-weight: 600; }
#computersRoom:focus, #computersRoom:on { border: 2px solid @Primary; }
#computersRoom QAbstractItemView { border: 1px solid @BorderStrong; padding: 4px; background: @Surface; }
QMenu#filtersMenu { border-color: @BorderStrong; }
QMenu#filtersMenu::item:checked, QMenu#filtersMenu::item:selected { border-color: @SelectedBorder; }
QMenu#sizeMenu::item:checked { background: @SelectedBackground; color: @PrimaryText; }
QMenu#sizeMenu QSlider::handle:horizontal { background: @Surface; border: 2px solid @Primary;
	width: 15px; margin: -6px 0; border-radius: 9px; }

QToolButton { color: @TextPrimary; }
QDialog QToolButton { background: transparent; border: 1px solid transparent; border-radius: 10px; padding: 4px; }
QDialog QToolButton:hover { background: @Neutral; }
QDialog QToolButton:pressed { background: @Border; }
QToolButton:checked, QDialog QToolButton:checked { background: @SelectedBackground; }
#commandBar QPushButton { padding: 8px 8px; }
#commandBar QPushButton:focus { padding: 7px 7px; }
#commandBar QPushButton:hover { background: @PrimaryLight; border-color: @SelectedBorder; color: @PrimaryText; }
#commandBar QPushButton:open { background: @SelectedBackground; border-color: @SelectedBorder; color: @PrimaryText; }
#commandBar QPushButton:disabled:hover { background: @ActionDisabled; border-color: @ActionDisabled; color: @TextSecondary; }
#commandBar QPushButton[kind="link"] { padding: 4px 0; }
QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 2px; }
QScrollBar::handle { background: @BorderStrong; border-radius: 3px; min-height: 30px; min-width: 30px; }
QScrollBar::handle:hover { background: @Offline; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }

QListWidget#unplaced { background: @Surface; color: @TextPrimary; border: none; font-size: 15px; font-weight: 600; }
QListWidget#unplaced::item { background: @Surface; border: 1px solid @Border; border-radius: 10px; padding: 8px; margin-bottom: 8px; }
QListWidget#unplaced::item:hover { background: @Neutral; }
QListWidget#unplaced::item:selected { background: @SelectedBackground; border-color: @Primary; color: @TextPrimary; }
QDialog QPlainTextEdit, QDialog QTextEdit, QDialog QTreeView, QDialog QTableView, QDialog QListView {
	background: @Surface; color: @TextPrimary; border: 1px solid @Border; border-radius: 12px;
	selection-background-color: @SelectedBackground; selection-color: @TextPrimary; }
QDialog QTreeView::item:hover, QDialog QTableView::item:hover, QDialog QListView::item:hover { background: @Neutral; }
QDialog QTreeView::item:selected, QDialog QTableView::item:selected, QDialog QListView::item:selected {
	background: @SelectedBackground; color: @TextPrimary; }
QGroupBox { border: 1px solid @Border; border-radius: 12px; margin-top: 24px; padding: 8px; font-size: 15px; }
QGroupBox::title { subcontrol-origin: margin; subcontrol-position: top left; padding: 0 4px; font-weight: 600; }
#computersPage QSplitter QTreeView, #computersPage QSplitter QListView { background: @Surface; color: @TextPrimary;
	border: 1px solid @Border; border-radius: 12px; padding: 8px; font-size: 15px;
	selection-background-color: @SelectedBackground; selection-color: @TextPrimary; }
#computersPage QSplitter QTreeView::item:hover { background: @Neutral; }
#computersPage QSplitter QTreeView::item:selected { background: @SelectedBackground; color: @TextPrimary; }
QTreeWidget#castRooms { background: @Surface; color: @TextPrimary; border: 1px solid @Border; border-radius: 12px; padding: 8px;
	font-size: 15px; selection-background-color: @SelectedBackground; selection-color: @TextPrimary; }
QTreeWidget#castRooms::item { padding: 4px 2px; }
QTreeWidget#castRooms::item:hover { background: @Neutral; }
QTreeWidget#castRooms::item:selected { background: @SelectedBackground; color: @TextPrimary; }
#computersPage QToolButton { background: @Surface; border: 1px solid @Border; border-radius: 10px; padding: 6px; }
#computersPage QToolButton:hover { background: @Neutral; border-color: @BorderStrong; }
#computersPage QToolButton:pressed { background: @Border; }
#computersPage QToolButton:checked { background: @SelectedBackground; border-color: @SelectedBorder; }
#computersPage QToolButton:focus { border: 2px solid @PrimaryPressed; padding: 5px; }
QHeaderView::section { background: @Background; color: @TextSecondary; border: none; border-bottom: 1px solid @Border; padding: 8px; font-weight: 600; }
QTabWidget::pane { border: 1px solid @Border; border-radius: 12px; top: -1px; }
QTabBar::tab { background: transparent; border: none; border-bottom: 2px solid transparent; padding: 8px 16px; color: @TextSecondary; font-size: 15px; }
QTabBar::tab:hover { color: @TextPrimary; background: @Neutral; }
QTabBar::tab:selected { color: @PrimaryText; border-bottom-color: @Primary; font-weight: 600; }
QToolTip { background: @TextPrimary; color: @Surface; border: none; padding: 6px 10px; }

#commandDialog QFrame#commandHeader { background: @Surface; border: none; }
#commandDialog QFrame#commandFooter { background: @Surface; border-top: 1px solid @Border; }
#commandDialog QLabel#headerIcon { background: @PrimaryLight; border: none; border-radius: 10px; }
#commandDialog QLabel#target, #commandDialog QLabel#subtitle { color: @TextSecondary; font-size: 13px; }
#commandDialog QFrame#commandHistory { background: @Surface; border: none; border-top: 1px solid @Border; }
#commandDialog QLabel#collectStats { font-size: 15px; font-weight: 600; }
#commandDialog QTreeWidget#collections QHeaderView::section { background: @InputBackground; color: @TextSecondary;
	border: none; border-bottom: 1px solid @Border; padding: 7px 4px; font-size: 13px; }
#commandDialog QTreeWidget#collections::item { padding: 5px 0; border-bottom: 1px solid @Neutral; }
#commandDialog QPushButton[kind="historyTab"] { background: transparent; color: @TextSecondary; border-color: transparent;
	border-radius: 8px; min-height: 18px; padding: 5px 10px; font-size: 13px; }
#commandDialog QPushButton[kind="historyTab"]:hover { background: @Neutral; }
#commandDialog QPushButton[kind="historyTab"]:checked { background: @SelectedBackground; color: @PrimaryText; border-color: @SelectedBorder; }
#commandDialog QPushButton[kind="historyTab"]:focus { border-color: @ActionFill; }
#commandDialog #commandHistory QListWidget { padding: 2px 4px; }
#commandDialog #commandHistory QPushButton[kind="link"] { padding: 2px 4px; }
#commandDialog QLabel[kind="error"] { border-left: 2px solid @Error; padding: 3px 0 3px 8px; }
#commandDialog QListWidget { background: @Surface; color: @TextPrimary; border: 1px solid @Border; border-radius: 12px; padding: 4px;
	font-size: 15px; font-weight: 500; outline: 0; }
#commandDialog QListWidget:focus { border-color: @Primary; }
#commandDialog QListWidget::item { background: @Surface; border: 1px solid transparent; border-radius: 8px; padding: 2px 8px; margin: 0; }
#commandDialog QListWidget#files::item { padding: 0; }
#commandDialog QListWidget::item:hover { background: @Neutral; }
#commandDialog QListWidget::item:selected { background: @SelectedBackground; border-color: @SelectedBorder; color: @TextPrimary; }
#commandDialog QListWidget::item:disabled { background: transparent; color: @TextSecondary; }
#commandDialog QTreeView { background: @Surface; color: @TextPrimary;
	border: 1px solid @Border; border-radius: 12px; padding: 6px; font-size: 15px; }
#commandDialog QTreeView:focus { border: 2px solid @Primary; padding: 5px; }
#commandDialog QLineEdit, #commandDialog QTextEdit, #commandDialog QPlainTextEdit, #textInputDialog QLineEdit {
	background: @Surface; border: 1px solid @BorderStrong; border-radius: 10px;
	padding: 8px 11px; font-size: 15px; }
#commandDialog QLineEdit:focus, #commandDialog QTextEdit:focus, #commandDialog QPlainTextEdit:focus, #textInputDialog QLineEdit:focus {
	border: 2px solid @Primary; padding: 7px 10px; }
#commandDialog QLineEdit[invalid="true"], #commandDialog QTextEdit[invalid="true"], #commandDialog QPlainTextEdit[invalid="true"] {
	border-color: @BorderStrong; border-bottom: 2px solid @Error; padding-bottom: 7px; }
QProgressBar { border: none; border-radius: 6px; text-align: center; color: @TextPrimary; background: @Neutral; }
QProgressBar::chunk { background: @Primary; border-radius: 6px; }
QProgressBar[result="success"]::chunk { background: @SuccessBar; }
QProgressBar[result="error"]::chunk { background: @ErrorBar; }
QSlider { min-height: 24px; }
QSlider::groove:horizontal { height: 6px; background: @Border; border-radius: 3px; }
QSlider::sub-page:horizontal { background: @Primary; border-radius: 3px; }
QSlider::handle:horizontal { background: @Surface; border: 1px solid @Offline; width: 16px; margin: -6px 0; border-radius: 9px; }
QSlider::handle:horizontal:hover { border-color: @TextSecondary; }
QSlider::handle:horizontal:focus { border: 2px solid @PrimaryPressed; }
#settingsPage QSlider::handle:horizontal { border: 3px solid @Primary; width: 18px; margin: -9px 0; border-radius: 12px; }
#settingsPage QSlider::handle:horizontal:focus { border-color: @PrimaryText; }
)"));
}
