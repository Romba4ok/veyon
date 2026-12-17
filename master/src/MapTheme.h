// SPDX-License-Identifier: GPL-2.0-or-later
// Цвета, контурные значки и таблица стилей новых экранов.

#pragma once

#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QFrame>
#include <QIcon>
#include <QPainter>
#include <QPointer>
#include <QPalette>
#include <QPushButton>

namespace MapTheme
{

// единственное место, где заданы цвета; в таблицах стилей — те же имена с @
#define MAP_THEME_COLORS(X) \
	X(Primary, 0xFF7900) \
	X(PrimaryPressed, 0xEA580C) \
	X(PrimaryText, 0xAA3600) \
	X(PrimaryLight, 0xFFF4EA) \
	X(ActionFill, 0xC94B00) \
	X(ActionHover, 0xB64300) \
	X(ActionPressed, 0xA73B00) \
	X(InputBackground, 0xF8F9FB) \
	X(ActionDisabled, 0xDFE1E5) \
	X(SelectedBackground, 0xFFE8D2) \
	X(SelectedBorder, 0xFFB77A) \
	X(Background, 0xF8F9FB) \
	X(Surface, 0xFFFFFF) \
	X(Neutral, 0xF2F4F7) \
	X(Border, 0xE4E7EC) \
	X(BorderStrong, 0xD0D5DD) \
	X(TextPrimary, 0x18181B) \
	X(TextSecondary, 0x667085) \
	X(Disabled, 0x858D9D) \
	X(Success, 0x16A34A) \
	X(SuccessText, 0x087525) \
	X(SuccessLight, 0xE8F5E9) \
	X(SuccessBar, 0x56D979) \
	X(InfoText, 0x2563EB) \
	X(InfoLight, 0xDBEAFE) \
	X(Warning, 0xF18A00) \
	X(WarningText, 0x93370D) \
	X(WarningLight, 0xFFF0D7) \
	X(Error, 0xDC2626) \
	X(ErrorText, 0xB42318) \
	X(ErrorHover, 0x912018) \
	X(ErrorPressed, 0x7A1B16) \
	X(ErrorLight, 0xFEE2E2) \
	X(ErrorBorder, 0xFFB9B2) \
	X(ErrorBar, 0xFDA29B) \
	X(Offline, 0x98A2B3) \
	X(Wall, 0xB4BAC5)

#define MAP_THEME_DECLARE(name, value) inline const QColor name{QRgb(value)};
MAP_THEME_COLORS(MAP_THEME_DECLARE)
#undef MAP_THEME_DECLARE

// движение: выключено вместе с «эффектами анимации» Windows или свойством qApp "noMotion"
bool motion();
// шаг значения 0..1 к цели из paintEvent; пока не дошло, сам просит перерисовку
double ease(double& value, bool on, const QWidget* repaint);
// появление: проявляется и (slide) всплывает снизу
void reveal(QWidget* widget, bool slide = true);

// цвета статуса компьютера: kind — "online", "waiting", "failed" или "offline"
struct Status { QColor dot, text, back; };
Status status(const QString& kind);

// лёгкая тень под приподнятой карточкой и всплывающими подсказками
void paintShadow(QPainter& painter, const QRectF& card, double radius, double strength = 1);
// шрифт заголовков
QFont headingFont(QFont font, int pixelSize);

enum class Icon {
	Monitor, MonitorOff, Gear, Person, Pencil, Cursor, Rooms, Search, Back,
	Image, DrawRoom, Desk, Door, Rotate, ChevronDown,
	Lock, Message, Camera, Play, Grid,
	Shield, External, Refresh, Info,
	Eye, Fullscreen, Close, Keyboard, Question, Warning, Error,
	Folder, Window, Power, Briefcase, Globe, Download, Filter, ChevronRight, Check,
	MonitorCheck, MonitorUser, MonitorSlash, AutoSize, Align, Heart, Layers, Building, Key, Plus,
	Clock, Usb, Mic, Printer, Bluetooth, Disc, Users, CheckCircle, Card, Doc, Wifi, Trash, Sliders, Chip,
	Home, Sun, Moon, Send, Volume, Cast, Undo, Device, Pulse, Tag
};

void paintIcon(QPainter& painter, Icon icon, const QRectF& rect, const QColor& color);
QIcon icon(Icon type, const QColor& color = TextSecondary);
QIcon menuIcon(Icon type, const QColor& color = TextSecondary);
QPixmap badge(Icon type, const QColor& ink, const QColor& fill);
QString styleSheet();
// подставляет цвета вместо @Имя в дополнительных стилях окна
QString resolve(QString style);
QPalette palette();

// затемнение окна на время модального окна над ним (45 %, как на макете «Confirm» и «Recipients»);
// живёт, пока жив объект; без движения появляется сразу
class Scrim
{
public:
	explicit Scrim(QWidget* parent);
	~Scrim();
	Scrim(const Scrim&) = delete;
	Scrim& operator=(const Scrim&) = delete;

private:
	QPointer<QWidget> m_veil;
};

bool confirmDestructive(QWidget* parent, const QString& title, const QString& text, const QString& action);
// светлая тема для всех окон программы: подтверждений, ввода, окон плагинов
void apply();

class HeaderBand : public QFrame
{
protected:
	void paintEvent(QPaintEvent* event) override;
};

// значок с отступом от подписи, как на макетах
// цвет значка берётся из вида кнопки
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
