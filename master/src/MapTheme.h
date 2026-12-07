// SPDX-License-Identifier: GPL-2.0-or-later
// Цвета, контурные значки и таблица стилей новых экранов.

#pragma once

#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QIcon>
#include <QPainter>
#include <QPalette>
#include <QPushButton>

namespace MapTheme
{

inline const QColor Accent{0xFF, 0x79, 0x00};
inline const QColor AccentSoft{0xFF, 0xF0, 0xE3};
inline const QColor AccentDark{0xC2, 0x41, 0x0C};
inline const QColor Online{0x11, 0x94, 0x4A};
inline const QColor Offline{0x8A, 0x8F, 0x98};
inline const QColor Text{0x11, 0x13, 0x18};
inline const QColor Muted{0x6B, 0x72, 0x80};
inline const QColor Line{0xE2, 0xE4, 0xE9};
inline const QColor Border{0xD8, 0xDB, 0xE0};
inline const QColor Hover{0xF4, 0xF5, 0xF7};
inline const QColor Disabled{0x8A, 0x8F, 0x98};
inline const QColor AccentLine{0xFF, 0xC9, 0x99};
// подписи статусов и их подложки: текст темнее точки, чтобы читался на светлом
inline const QColor OnlineText{0x14, 0x7A, 0x47};
inline const QColor OnlineSoft{0xE3, 0xF6, 0xEB};
inline const QColor OfflineText{0x59, 0x62, 0x73};
inline const QColor OfflineSoft{0xEE, 0xF0, 0xF3};
inline const QColor Error{0xB4, 0x23, 0x18};
inline const QColor Wall{0x9A, 0x9E, 0xA6};
inline const QColor Canvas{0xF7, 0xF8, 0xFA};

enum class Icon {
	Monitor, MonitorOff, Gear, Person, Pencil, Cursor, Rooms, Search, Back,
	Image, DrawRoom, Desk, Door, Rotate, ChevronDown,
	Lock, Message, Camera, Play, Grid,
	Shield, External, Refresh, Info,
	Eye, Fullscreen, Close, Keyboard,
	Folder, Window, Power, Briefcase, Globe, Download, Filter, ChevronRight
};

void paintIcon(QPainter& painter, Icon icon, const QRectF& rect, const QColor& color);
QIcon icon(Icon type, const QColor& color = Text);
QString styleSheet();
QPalette palette();
// светлая тема для всех окон программы: подтверждений, ввода, окон плагинов
void apply();

// значок с отступом от подписи, как на макетах
void setPicture(QPushButton* button, Icon icon);

// QSS не умеет рисовать стрелку и галочку без файлов картинок — дорисовываем сами
class ComboBox : public QComboBox
{
public:
	// строки раскрытого списка по 36 px, разделитель остаётся тонкой чертой
	ComboBox();

protected:
	void paintEvent(QPaintEvent* event) override;
};

// кнопка с меню и такой же стрелкой, как у выпадающих списков;
// место под стрелку дают пробелы в конце подписи: padding у кнопки с меню Qt не учитывает
class MenuButton : public QPushButton
{
public:
	using QPushButton::QPushButton;

protected:
	void paintEvent(QPaintEvent* event) override;
	// Qt сам открывает меню только пробелом
	void keyPressEvent(QKeyEvent* event) override;
};

class CheckBox : public QCheckBox
{
public:
	using QCheckBox::QCheckBox;

protected:
	void paintEvent(QPaintEvent* event) override;
};

}
