// SPDX-License-Identifier: GPL-2.0-or-later

#include <QApplication>
#include <QProxyStyle>
#include <QStyledItemDelegate>
#include <QStyleHints>
#include <QKeyEvent>
#include <QPainterPath>
#include <QPixmap>
#include <QStyle>
#include <QStyleOptionButton>

#include "MapTheme.h"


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
		p.drawRoundedRect(QRectF(2.5, 4, 19, 13), 1.8, 1.8);
		line(12, 17, 12, 20.5);
		line(8, 20.5, 16, 20.5);
		if (type == Icon::MonitorOff)
		{
			line(9.5, 8, 14.5, 13);
			line(14.5, 8, 9.5, 13);
		}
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
	}

	p.restore();
}



QIcon MapTheme::icon(Icon type, const QColor& color)
{
	QPixmap pixmap(48, 48);
	pixmap.fill(Qt::transparent);
	QPainter painter(&pixmap);
	paintIcon(painter, type, pixmap.rect(), color);
	painter.end();
	return {pixmap};
}



void MapTheme::setPicture(QPushButton* button, Icon type)
{
	button->setIcon(icon(type));
	if (button->text().isEmpty() == false)
	{
		button->setText(QStringLiteral("  ") + button->text());
	}
}



void MapTheme::ComboBox::paintEvent(QPaintEvent* event)
{
	QComboBox::paintEvent(event);
	QPainter painter(this);
	paintIcon(painter, Icon::ChevronDown, QRectF(width() - 28, (height() - 20) / 2.0, 20, 20),
			  isEnabled() ? Text : Offline);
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
			  isEnabled() ? Text : Offline);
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
	painter.setPen(QPen(Qt::white, 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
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
		palette.setColor(role, Qt::white);
	}
	for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText, QPalette::ToolTipText, QPalette::HighlightedText})
	{
		palette.setColor(role, Text);
	}
	palette.setColor(QPalette::AlternateBase, Canvas);
	palette.setColor(QPalette::PlaceholderText, Muted);
	palette.setColor(QPalette::Mid, Line);
	palette.setColor(QPalette::Dark, Wall);
	palette.setColor(QPalette::Highlight, AccentSoft);
	palette.setColor(QPalette::Accent, Accent);
	return palette;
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
		return hint == SH_Button_FocusPolicy ? int(Qt::TabFocus)
											 : QProxyStyle::styleHint(hint, option, widget, data);
	}
};


class ListDelegate : public QStyledItemDelegate
{
public:
	using QStyledItemDelegate::QStyledItemDelegate;

	QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
	{
		const auto size = QStyledItemDelegate::sizeHint(option, index);
		return {size.width(), isSeparator(index) ? 9 : 36};
	}

	void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
	{
		if (isSeparator(index))
		{
			painter->fillRect(QRect(option.rect.left() + 8, option.rect.center().y(), option.rect.width() - 16, 1),
							  MapTheme::Line);
			return;
		}
		QStyledItemDelegate::paint(painter, option, index);
	}

private:
	static bool isSeparator(const QModelIndex& index)
	{
		return index.data(Qt::AccessibleDescriptionRole).toString() == QLatin1String("separator");
	}
};

}



MapTheme::ComboBox::ComboBox()
{
	setItemDelegate(new ListDelegate(this));
}



void MapTheme::apply()
{
	QApplication::setStyle(new ThemeStyle);
	QGuiApplication::styleHints()->setColorScheme(Qt::ColorScheme::Light);
	QApplication::setPalette(palette());
	qApp->setStyleSheet(styleSheet());
}



QString MapTheme::styleSheet()
{
	auto style = QStringLiteral(R"(
QStackedWidget > QWidget, #settingsPage, #computersPage, QDialog { background: #FFFFFF; color: @text; }
QLabel { background: transparent; color: @text; font-size: 15px; }
#sidebar { background: @surface; border: none; border-right: 1px solid @line; }
#sidebar QLabel#appName { font-size: 23px; font-weight: 700; }
#sidebar QLabel#college { font-size: 15px; color: @muted; }
#sidebar QPushButton { text-align: left; padding: 14px 16px; border: none; border-radius: 8px;
	font-size: 18px; font-weight: 500; color: @text; background: transparent; }
#sidebar QPushButton:hover { background: @offlineSoft; }
#sidebar QPushButton:checked { background: @accentSoft; color: @accentDark; font-weight: 700; }
#sidebar QPushButton:focus { border: 2px solid @accentDark; padding: 12px 14px; }
#roleCard { background: #FFFFFF; border: 1px solid @line; border-radius: 10px; }
#roleCard QLabel { font-size: 18px; font-weight: 600; }

QFrame[kind="card"] { background: #FFFFFF; border: 1px solid @line; border-radius: 12px; }
QFrame[kind="separator"] { background: @line; max-height: 1px; min-height: 1px; border: none; }
QFrame[kind="divider"] { background: @border; border: none; }
QLabel[kind="title"] { font-size: 28px; font-weight: 700; }
QLabel[kind="heading"], QLabel[kind="large"] { font-size: 18px; font-weight: 700; }
QLabel[kind="subheading"] { font-weight: 700; }
QLabel[kind="muted"] { color: @muted; }
QLabel[kind="error"] { color: @error; }
QLabel[kind="online"] { background: @onlineSoft; color: @onlineText; border-radius: 8px; padding: 8px 16px; font-weight: 600; }
QLabel[kind="offline"] { background: @offlineSoft; color: @offlineText; border-radius: 8px; padding: 8px 16px; font-weight: 600; }
#settingsContent, #settingsScroll { background: #FFFFFF; border: none; }

QPushButton { background: #FFFFFF; color: @text; border: 1px solid @border; border-radius: 8px;
	padding: 8px 14px; min-height: 22px; font-size: 15px; font-weight: 600; }
QPushButton:hover { background: @hover; }
QPushButton:checked { background: @accentSoft; border-color: @accentLine; color: @accentDark; }
QPushButton:focus { border: 2px solid @accentDark; padding: 7px 13px; }
QPushButton:disabled { color: @disabled; background: @hover; }
QPushButton[kind="primary"], QDialog QPushButton:default { background: @accent; border-color: @accent; color: @text; }
QPushButton[kind="primary"]:hover, QDialog QPushButton:default:hover { background: #FF8C21; }
QPushButton[kind="primary"]:focus, QDialog QPushButton:default:focus { border: 2px solid @text; }
QPushButton[kind="primary"]:disabled { background: #FFD8B3; border-color: #FFD8B3; color: #7A5C40; }
QPushButton[kind="link"] { border: none; border-radius: 4px; background: transparent; padding: 4px 0; min-height: 0;
	color: @accentDark; text-decoration: underline; }
QPushButton[kind="link"]:focus { border: none; padding: 4px 0; background: @accentSoft; }
QPushButton[kind="link"]:disabled { background: transparent; color: @disabled; }
QPushButton::menu-indicator { image: none; width: 0; }
QDialogButtonBox QPushButton { min-width: 96px; }

QLineEdit, QComboBox { background: #FFFFFF; color: @text; border: 1px solid @border; border-radius: 8px;
	padding: 8px 12px; min-height: 22px; font-size: 15px; }
QLineEdit:hover, QComboBox:hover { border-color: @disabled; }
QLineEdit:focus, QComboBox:focus, QComboBox:on { border: 2px solid @accentDark; padding: 7px 11px; }
QLineEdit:disabled, QComboBox:disabled { background: @hover; color: @disabled; border-color: @border; }
QComboBox { combobox-popup: 0; }
QComboBox::drop-down { border: none; width: 30px; }
QComboBox QAbstractItemView { background: #FFFFFF; color: @text; border: 1px solid @border; padding: 4px; outline: 0;
	font-size: 15px; selection-background-color: @accentSoft; selection-color: @text; }
QComboBox QAbstractItemView::item { padding: 0 8px; border-radius: 6px; color: @text; }
QComboBox QAbstractItemView::item:hover, QComboBox QAbstractItemView::item:selected { background: @accentSoft; color: @text; }

QCheckBox { color: @text; font-size: 15px; spacing: 8px; }
QCheckBox::indicator { width: 16px; height: 16px; border: 1px solid @disabled; border-radius: 4px; background: #FFFFFF; }
QCheckBox::indicator:checked, QCheckBox::indicator:indeterminate { border-color: @accent; background: @accent; }
QCheckBox::indicator:focus { border: 2px solid @accentDark; }

QMenu { background: #FFFFFF; color: @text; border: 1px solid @border; padding: 6px; font-size: 15px; menu-scrollable: 1; max-height: 440px; }
QMenu::item { padding: 8px 28px; border-radius: 6px; }
QMenu::item:selected { background: @accentSoft; color: @text; }
QMenu::item:disabled { color: @disabled; background: transparent; }
QMenu::icon { padding-left: 8px; }
QMenu::separator { height: 1px; background: @line; margin: 4px 8px; }
QMenu QSlider { margin: 8px 16px; }

QToolButton:checked { background: @accentSoft; }
#commandBar QPushButton { padding: 8px 8px; }
#commandBar QPushButton:focus { padding: 7px 7px; }
#commandBar QPushButton:open { background: @accentSoft; border-color: @accentLine; }
#commandBar QPushButton[kind="link"] { padding: 4px 0; }
QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 2px; }
QScrollBar::handle { background: #C9CDD4; border-radius: 3px; min-height: 30px; min-width: 30px; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }

QListWidget#unplaced { background: #FFFFFF; color: @text; border: none; font-size: 15px; font-weight: 600; }
QListWidget#unplaced::item { background: #EFF9F3; border: 1px solid #D5EBDD; border-radius: 8px; padding: 8px; margin-bottom: 8px; }
QListWidget#unplaced::item:selected { border-color: @accent; color: @text; }
QDialog QPlainTextEdit, QDialog QTextEdit, QDialog QTreeView, QDialog QTableView, QDialog QListView {
	background: #FFFFFF; color: @text; border: 1px solid @border; border-radius: 8px; }
QGroupBox { border: 1px solid @line; border-radius: 8px; margin-top: 24px; padding: 8px; font-size: 15px; }
QGroupBox::title { subcontrol-origin: margin; subcontrol-position: top left; padding: 0 4px; font-weight: 700; }
#computersPage QSplitter QTreeView, #computersPage QSplitter QListView { background: #FFFFFF; color: @text;
	border: 1px solid @line; border-radius: 10px; padding: 6px; font-size: 15px; }
#computersPage QToolButton { background: #FFFFFF; border: 1px solid @border; border-radius: 8px; padding: 6px; }
#computersPage QToolButton:hover { background: @hover; }
#computersPage QToolButton:checked { background: @accentSoft; border-color: @accentLine; }
#computersPage QToolButton:focus { border: 2px solid @accentDark; padding: 5px; }
QHeaderView::section { background: @surface; color: @text; border: none; border-bottom: 1px solid @line; padding: 8px; font-weight: 600; }
QTabWidget::pane { border: 1px solid @line; border-radius: 8px; top: -1px; }
QTabBar::tab { background: transparent; border: none; border-bottom: 2px solid transparent; padding: 8px 16px; color: @muted; font-size: 15px; }
QTabBar::tab:selected { color: @accentDark; border-bottom-color: @accent; font-weight: 600; }
QToolTip { background: @text; color: #FFFFFF; border: none; padding: 5px 8px; }

#commandDialog QListWidget { background: #FFFFFF; color: @text; border: 1px solid @line; border-radius: 8px; padding: 4px;
	font-size: 15px; font-weight: 500; outline: 0; }
#commandDialog QListWidget:focus { border-color: @accentDark; }
#commandDialog QListWidget::item { background: #FFFFFF; border: 1px solid transparent; border-radius: 6px; padding: 2px 8px; margin: 0; }
#commandDialog QListWidget#files::item { padding: 0; }
#commandDialog QListWidget::item:hover { background: @hover; }
#commandDialog QListWidget::item:selected { background: @accentSoft; border-color: @accentLine; color: @text; }
#commandDialog QListWidget::item:disabled { background: transparent; color: @muted; }
#commandDialog QTextEdit, #commandDialog QPlainTextEdit, #commandDialog QTreeView { background: #FFFFFF; color: @text;
	border: 1px solid @border; border-radius: 8px; padding: 6px; font-size: 15px; }
#commandDialog QTextEdit:focus, #commandDialog QPlainTextEdit:focus, #commandDialog QTreeView:focus { border: 2px solid @accentDark; padding: 5px; }
#commandDialog QRadioButton { color: @text; font-size: 15px; spacing: 8px; }
#commandDialog QProgressBar { border: 1px solid @border; border-radius: 6px; text-align: center; color: @text; background: #FFFFFF; }
#commandDialog QProgressBar::chunk { background: #FFB266; border-radius: 5px; }
QSlider { min-height: 24px; }
QSlider::groove:horizontal { height: 6px; background: @line; border-radius: 3px; }
QSlider::sub-page:horizontal { background: @accent; border-radius: 3px; }
QSlider::handle:horizontal { background: #FFFFFF; border: 1px solid @disabled; width: 16px; margin: -6px 0; border-radius: 9px; }
QSlider::handle:horizontal:focus { border: 2px solid @accentDark; }
#settingsPage QSlider::handle:horizontal { border: 3px solid @accent; width: 18px; margin: -9px 0; border-radius: 12px; }
#settingsPage QSlider::handle:horizontal:focus { border-color: @accentDark; }
)");

	// цвета заданы в MapTheme.h; имена-приставки заменяются после длинных (@accentSoft раньше @accent)
	const std::pair<const char*, const QColor*> colors[] = {
		{"@accentSoft", &AccentSoft}, {"@accentDark", &AccentDark}, {"@accentLine", &AccentLine}, {"@accent", &Accent},
		{"@onlineText", &OnlineText}, {"@onlineSoft", &OnlineSoft}, {"@offlineText", &OfflineText},
		{"@offlineSoft", &OfflineSoft}, {"@disabled", &Disabled}, {"@surface", &Canvas}, {"@border", &Border},
		{"@hover", &Hover}, {"@error", &Error}, {"@muted", &Muted}, {"@line", &Line}, {"@text", &Text}};
	for (const auto& [name, color] : colors)
	{
		style.replace(QLatin1String(name), color->name());
	}
	return style;
}
