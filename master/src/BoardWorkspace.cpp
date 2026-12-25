// SPDX-License-Identifier: GPL-2.0-or-later

#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QFutureWatcher>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSlider>
#include <QStandardPaths>
#include <QStyle>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent>

#include "BoardAdb.h"
#include "BoardDialogs.h"
#include "BoardShot.h"
#include "BoardWorkspace.h"

using Icon = MapTheme::Icon;


namespace
{

QString g_screenshotDirectory;

QLabel* label(const QString& text, const char* kind = nullptr)
{
	auto widget = new QLabel(text);
	if (kind)
	{
		widget->setProperty("kind", QLatin1String(kind));
	}
	return widget;
}

void repolish(QWidget* widget)
{
	widget->style()->unpolish(widget);
	widget->style()->polish(widget);
}

QPushButton* roundButton(Icon icon, const char* name, const QString& tip)
{
	auto widget = new QPushButton;
	widget->setObjectName(QLatin1String(name));
	widget->setProperty("kind", QStringLiteral("round"));
	widget->setCursor(Qt::PointingHandCursor);
	widget->setAutoDefault(false);
	widget->setToolTip(tip);
	widget->setAccessibleName(tip);
	widget->setIconSize({16, 16});
	widget->setIcon(MapTheme::icon(icon, MapTheme::Primary));
	return widget;
}

QPushButton* button(const QString& text, const char* name, Icon icon, const char* kind = "outline")
{
	auto widget = new QPushButton(text);
	widget->setObjectName(QLatin1String(name));
	widget->setProperty("kind", QLatin1String(kind));
	widget->setCursor(Qt::PointingHandCursor);
	widget->setAutoDefault(false);
	widget->setIconSize({18, 18});
	MapTheme::setPicture(widget, icon);
	return widget;
}

QToolButton* tool(const QString& text, const char* name, Icon icon, const char* kind, const char* tone = nullptr)
{
	auto widget = new QToolButton;
	widget->setObjectName(QLatin1String(name));
	widget->setProperty("kind", QLatin1String(kind));
	if (tone)
	{
		widget->setProperty("tone", QLatin1String(tone));
	}
	widget->setText(text);
	widget->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
	widget->setCursor(Qt::PointingHandCursor);
	widget->setIconSize({22, 22});
	const auto color = tone && qstrcmp(tone, "danger") == 0 ? MapTheme::ErrorText : MapTheme::TextSecondary;
	QIcon picture;
	picture.addPixmap(MapTheme::icon(icon, color).pixmap(44, 44), QIcon::Normal);
	picture.addPixmap(MapTheme::icon(icon, MapTheme::Disabled).pixmap(44, 44), QIcon::Disabled);
	widget->setIcon(picture);
	return widget;
}

QVBoxLayout* rowsOf(QFrame* frame)
{
	return static_cast<QVBoxLayout*>(frame->layout());
}

}


void BoardWorkspace::setScreenshotDirectory(const QString& path)
{
	g_screenshotDirectory = path;
}


QFrame* BoardWorkspace::panel(const QString& title, Icon icon)
{
	auto frame = new QFrame;
	frame->setProperty("kind", QStringLiteral("card"));
	auto rows = new QVBoxLayout(frame);
	rows->setContentsMargins(14, 12, 14, 14);
	rows->setSpacing(10);
	auto head = new QHBoxLayout;
	head->setSpacing(8);
	auto mark = new QLabel;
	mark->setPixmap(MapTheme::icon(icon, MapTheme::TextSecondary).pixmap(36, 36));
	mark->setFixedSize(18, 18);
	mark->setScaledContents(true);
	head->addWidget(mark);
	head->addWidget(label(title, "subheading"), 1);
	rows->addLayout(head);
	return frame;
}


BoardWorkspace::BoardWorkspace(BoardLink& link, QWidget* parent) :
	QWidget(parent),
	m_link(link),
	m_shot(new BoardShot),
	m_title(label(QString(), "heading")),
	m_subtitle(label(QString(), "muted")),
	m_stateBadge(label(QString(), "pill")),
	m_note(label(QString())),
	m_speed(label(QString(), "muted")),
	m_keyboard(tool(QStringLiteral("Клавиатура"), "workKeyboard", Icon::Keyboard, "rail")),
	m_wide(tool(QStringLiteral("Весь экран"), "workWide", Icon::Fullscreen, "rail")),
	m_rail(new QFrame),
	m_side(new QWidget),
	m_columns(new QHBoxLayout),
	m_volume(new QSlider(Qt::Horizontal)),
	m_brightness(new QSlider(Qt::Horizontal)),
	m_volumeValue(label(QStringLiteral("—"), "muted")),
	m_brightnessValue(label(QStringLiteral("—"), "muted")),
	m_brightnessHint(label(QStringLiteral("Яркость недоступна: на устройстве «Удалённое управление» → «Яркость с ПК»."), "muted")),
	m_text(new QLineEdit),
	m_site(new QLineEdit),
	m_apps(new MapTheme::ComboBox),
	m_about(new QGridLayout)
{
	setObjectName(QStringLiteral("boardWorkspace"));
	// страница списка в той же стопке не должна становиться шире из-за размера рабочего места
	setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
	m_shot->setInteractive();
	m_shot->setObjectName(QStringLiteral("workShot"));
	m_title->setObjectName(QStringLiteral("workTitle"));
	m_title->setTextFormat(Qt::PlainText);
	m_subtitle->setObjectName(QStringLiteral("workSubtitle"));
	m_subtitle->setTextFormat(Qt::PlainText);
	m_stateBadge->setObjectName(QStringLiteral("workState"));
	m_note->setObjectName(QStringLiteral("workNote"));
	m_note->hide();
	m_speed->setObjectName(QStringLiteral("workSpeed"));

	auto rows = new QVBoxLayout(this);
	rows->setContentsMargins(24, 18, 24, 16);
	rows->setSpacing(12);

	// шапка: назад, название с карандашом, состояние
	auto head = new QHBoxLayout;
	head->setSpacing(12);
	auto back = roundButton(Icon::Back, "workBack", QStringLiteral("Назад к списку"));
	head->addWidget(back, 0, Qt::AlignTop);
	auto titles = new QVBoxLayout;
	titles->setSpacing(2);
	auto titleRow = new QHBoxLayout;
	titleRow->setSpacing(6);
	titleRow->addWidget(m_title);
	auto pencil = new QPushButton;
	pencil->setObjectName(QStringLiteral("workRename"));
	pencil->setProperty("kind", QStringLiteral("link"));
	pencil->setCursor(Qt::PointingHandCursor);
	pencil->setToolTip(QStringLiteral("Название и группа"));
	pencil->setAccessibleName(pencil->toolTip());
	pencil->setIcon(MapTheme::icon(Icon::Pencil));
	pencil->setIconSize({16, 16});
	titleRow->addWidget(pencil);
	titleRow->addStretch();
	titles->addLayout(titleRow);
	titles->addWidget(m_subtitle);
	head->addLayout(titles, 1);
	head->addWidget(m_note, 0, Qt::AlignVCenter);
	head->addWidget(m_stateBadge, 0, Qt::AlignVCenter);
	rows->addLayout(head);

	auto body = new QHBoxLayout;
	body->setSpacing(16);
	rows->addLayout(body, 1);

	// левая колонка быстрых кнопок
	m_rail->setProperty("kind", QStringLiteral("card"));
	m_rail->setObjectName(QStringLiteral("workRail"));
	m_rail->setFixedWidth(100);
	auto rail = new QVBoxLayout(m_rail);
	rail->setContentsMargins(4, 8, 4, 8);
	rail->setSpacing(2);
	const struct { const char* name; const char* text; Icon icon; const char* command; } quick[] = {
		{"workBackKey", "Назад", Icon::Back, "back"}, {"workHome", "Домой", Icon::Home, "home"}, {"workRecents", "Приложения", Icon::Grid, "recents"}};
	for (const auto& item : quick)
	{
		auto action = tool(QString::fromUtf8(item.text), item.name, item.icon, "rail");
		const QString command = QLatin1String(item.command);
		connect(action, &QToolButton::clicked, this, [this, command]() { send({{QStringLiteral("c"), command}}, QString()); });
		rail->addWidget(action);
		m_commands.append(action);
	}
	auto line = new QFrame;
	line->setFrameShape(QFrame::HLine);
	line->setProperty("kind", QStringLiteral("separator"));
	rail->addWidget(line);
	rail->addWidget(m_keyboard);
	auto shot = tool(QStringLiteral("Снимок"), "workScreenshot", Icon::Camera, "rail");
	rail->addWidget(shot);
	m_wide->setCheckable(true);
	rail->addWidget(m_wide);
	rail->addStretch();
	m_commands << m_keyboard;
	body->addWidget(m_rail, 0, Qt::AlignTop);

	// экран
	auto stage = new QVBoxLayout;
	stage->setSpacing(6);
	stage->addWidget(m_shot, 1);
	auto caption = new QHBoxLayout;
	auto hint = label(QStringLiteral("Щелчок — касание · Перетаскивание — свайп · Клавиатура — ввод текста"), "muted");
	hint->setWordWrap(true);
	hint->setAlignment(Qt::AlignCenter);
	m_speed->setAlignment(Qt::AlignCenter);
	caption->addWidget(hint, 1);
	caption->addWidget(m_speed);
	stage->addLayout(caption);
	body->addLayout(stage, 1);

	// правая часть: две колонки карточек
	m_scroll = new QScrollArea;
	m_scroll->setObjectName(QStringLiteral("workScroll"));
	m_scroll->setFrameShape(QFrame::NoFrame);
	m_scroll->setWidgetResizable(true);
	m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	m_side->setObjectName(QStringLiteral("workSide"));
	m_side->setLayout(m_columns);
	m_columns->setContentsMargins(0, 0, 8, 0);
	m_columns->setSpacing(14);
	m_scroll->setWidget(m_side);
	body->addWidget(m_scroll);

	auto left = new QVBoxLayout;
	left->setSpacing(12);
	auto right = new QVBoxLayout;
	right->setSpacing(12);
	m_columns->addLayout(left, 1);
	m_columns->addLayout(right, 1);

	left->addWidget(label(QStringLiteral("Управление устройством"), "heading"));

	// питание и экран
	auto power = panel(QStringLiteral("Питание и экран"), Icon::Power);
	auto tiles = new QGridLayout;
	tiles->setSpacing(8);
	const struct { const char* name; const char* text; Icon icon; const char* command; const char* done; const char* tone; int row, column; } powerTiles[] = {
		{"workWake", "Разбудить", Icon::Sun, "wake", "Экран включается", nullptr, 0, 0},
		{"workSleep", "Погасить", Icon::Moon, "sleep", "Экран гаснет", nullptr, 0, 1},
		{"workReboot", "Перезагрузить", Icon::Refresh, "reboot", "Устройство перезагружается", nullptr, 1, 0},
		{"workPowerOff", "Выключить", Icon::Power, "poweroff", "Устройство выключается", "danger", 1, 1}};
	for (const auto& item : powerTiles)
	{
		auto action = tool(QString::fromUtf8(item.text), item.name, item.icon, "tile", item.tone);
		action->setMinimumHeight(64);
		const QString command = QLatin1String(item.command);
		const QString done = QString::fromUtf8(item.done);
		const QString text = QString::fromUtf8(item.text);
		const bool danger = command == QLatin1String("reboot") || command == QLatin1String("poweroff");
		connect(action, &QToolButton::clicked, this, [this, command, done, text, danger]() {
			if (danger && MapTheme::confirmDestructive(window(), text + QStringLiteral(": ") + m_title->text(),
				command == QLatin1String("poweroff") ? QStringLiteral("Включить устройство снова можно только кнопкой на нём самом.")
													 : QStringLiteral("Устройство пропадёт из сети примерно на минуту и вернётся само."), text) == false)
			{
				return;
			}
			send({{QStringLiteral("c"), command}}, done);
		});
		tiles->addWidget(action, item.row, item.column);
		m_commands.append(action);
	}
	rowsOf(power)->addLayout(tiles);
	left->addWidget(power);

	// трансляция на устройство
	auto cast = panel(QStringLiteral("Трансляция на устройство"), Icon::Cast);
	auto showMine = button(QStringLiteral("Показать экран этого ПК"), "workCast", Icon::Device, "primary");
	connect(showMine, &QPushButton::clicked, this, [this]() {
		Board board;
		if (m_link.find(m_ip, board))
		{
			emit castRequested(board.id);
		}
	});
	auto uncast = button(QStringLiteral("Вернуть прежний ПК"), "workUncast", Icon::Undo);
	connect(uncast, &QPushButton::clicked, this, [this]() { send({{QStringLiteral("c"), QStringLiteral("uncast")}}, QStringLiteral("Устройство возвращается к своему ПК")); });
	m_commands << uncast;
	rowsOf(cast)->addWidget(showMine);
	rowsOf(cast)->addWidget(uncast);
	left->addWidget(cast);

	// ввод текста
	auto input = panel(QStringLiteral("Ввод текста"), Icon::Keyboard);
	auto inputRow = new QHBoxLayout;
	m_text->setObjectName(QStringLiteral("workText"));
	m_text->setPlaceholderText(QStringLiteral("Текст для поля на устройстве"));
	auto sendText = roundButton(Icon::Send, "workSendText", QStringLiteral("Отправить текст"));
	inputRow->addWidget(m_text, 1);
	inputRow->addWidget(sendText);
	rowsOf(input)->addLayout(inputRow);
	auto inputHint = label(QStringLiteral("Заменит содержимое поля. По буквам — щёлкните по экрану и печатайте."), "muted");
	inputHint->setWordWrap(true);
	rowsOf(input)->addWidget(inputHint);
	left->addWidget(input);
	left->addStretch();
	m_commands << m_text << sendText;
	const auto submitText = [this]() {
		if (m_text->text().isEmpty())
		{
			return;
		}
		const auto text = m_text->text();
		m_link.command(m_ip, {{QStringLiteral("c"), QStringLiteral("text")}, {QStringLiteral("t"), text}},
					   [self = QPointer<BoardWorkspace>(this)](const QByteArray&, const QString& error) {
						   if (self.isNull())
						   {
							   return;
						   }
						   if (error.isEmpty())
						   {
							   self->m_text->clear();
						   }
						   self->showNote(error.isEmpty() ? QStringLiteral("Текст отправлен") : error, error.isEmpty());
					   });
	};
	connect(sendText, &QPushButton::clicked, this, submitText);
	connect(m_text, &QLineEdit::returnPressed, this, submitText);

	// звук и яркость
	auto sound = panel(QStringLiteral("Звук и яркость"), Icon::Volume);
	auto soundRows = rowsOf(sound);
	const auto sliderRow = [&](const QString& caption, QSlider* slider, QLabel* value, const char* name) {
		auto titleRow = new QHBoxLayout;
		titleRow->addWidget(label(caption), 1);
		titleRow->addWidget(value);
		slider->setObjectName(QLatin1String(name));
		slider->setRange(0, 100);
		slider->setSingleStep(5);
		slider->setPageStep(5);
		slider->setEnabled(false);
		soundRows->addLayout(titleRow);
		soundRows->addWidget(slider);
	};
	sliderRow(QStringLiteral("Громкость"), m_volume, m_volumeValue, "workVolume");
	sliderRow(QStringLiteral("Яркость"), m_brightness, m_brightnessValue, "workBrightness");
	m_brightnessHint->setWordWrap(true);
	m_brightnessHint->hide();
	soundRows->addWidget(m_brightnessHint);
	right->addWidget(sound);
	m_volumeTimer.setSingleShot(true);
	m_volumeTimer.setInterval(250);
	m_brightnessTimer.setSingleShot(true);
	m_brightnessTimer.setInterval(250);
	connect(m_volume, &QSlider::valueChanged, this, [this](int value) {
		m_volumeValue->setText(QStringLiteral("%1%").arg(value));
		if (m_syncing == false)
		{
			m_volumeTimer.start();
		}
	});
	connect(m_brightness, &QSlider::valueChanged, this, [this](int value) {
		m_brightnessValue->setText(QStringLiteral("%1%").arg(value));
		if (m_syncing == false)
		{
			m_brightnessTimer.start();
		}
	});
	connect(&m_volumeTimer, &QTimer::timeout, this, [this]() {
		send({{QStringLiteral("c"), QStringLiteral("vol")}, {QStringLiteral("v"), m_volume->value()}}, QString());
	});
	connect(&m_brightnessTimer, &QTimer::timeout, this, [this]() {
		send({{QStringLiteral("c"), QStringLiteral("bright")}, {QStringLiteral("v"), m_brightness->value()}}, QString());
	});

	// действия на устройстве
	auto actions = panel(QStringLiteral("Действия на устройстве"), Icon::Message);
	auto actionRows = rowsOf(actions);
	auto message = button(QStringLiteral("Сообщение на экране…"), "workMessage", Icon::Message);
	connect(message, &QPushButton::clicked, this, &BoardWorkspace::showMessageDialog);
	actionRows->addWidget(message);
	auto siteRow = new QHBoxLayout;
	m_site->setObjectName(QStringLiteral("workSite"));
	m_site->setPlaceholderText(QStringLiteral("Сайт: school.ru"));
	auto openSite = roundButton(Icon::Globe, "workOpenSite", QStringLiteral("Открыть сайт"));
	siteRow->addWidget(m_site, 1);
	siteRow->addWidget(openSite);
	actionRows->addLayout(siteRow);
	auto appRow = new QHBoxLayout;
	m_apps->setObjectName(QStringLiteral("workApps"));
	m_apps->addItem(QStringLiteral("Приложение…"), QString());
	auto launch = roundButton(Icon::Play, "workLaunch", QStringLiteral("Запустить приложение"));
	appRow->addWidget(m_apps, 1);
	appRow->addWidget(launch);
	actionRows->addLayout(appRow);
	right->addWidget(actions);
	m_commands << message << m_site << openSite << m_apps << launch;
	const auto openUrl = [this]() {
		send({{QStringLiteral("c"), QStringLiteral("open")}, {QStringLiteral("u"), m_site->text()}}, QStringLiteral("Сайт открывается"));
	};
	connect(openSite, &QPushButton::clicked, this, openUrl);
	connect(m_site, &QLineEdit::returnPressed, this, openUrl);
	connect(launch, &QPushButton::clicked, this, [this]() {
		send({{QStringLiteral("c"), QStringLiteral("launch")}, {QStringLiteral("p"), m_apps->currentData().toString()}}, QStringLiteral("Приложение запускается"));
	});

	// обслуживание
	auto service = panel(QStringLiteral("Обслуживание"), Icon::Gear);
	auto grid = new QGridLayout;
	grid->setSpacing(8);
	auto renameButton = button(QStringLiteral("Название и группа"), "workMeta", Icon::Tag);
	auto test = button(QStringLiteral("Проверить связь"), "workTest", Icon::Pulse);
	auto update = button(QStringLiteral("Обновить приложение"), "workUpdate", Icon::Download);
	update->setEnabled(false);
	update->setToolTip(QStringLiteral("Раздача APK с этого ПК будет добавлена следующим этапом."));
	auto adbOff = button(QStringLiteral("Выключить (ADB)"), "workAdbOff", Icon::Power, "danger");
	grid->addWidget(renameButton, 0, 0);
	grid->addWidget(test, 0, 1);
	grid->addWidget(update, 1, 0);
	grid->addWidget(adbOff, 1, 1);
	rowsOf(service)->addLayout(grid);
	right->addWidget(service);
	m_commands << test;
	connect(renameButton, &QPushButton::clicked, this, &BoardWorkspace::rename);
	connect(test, &QPushButton::clicked, this, &BoardWorkspace::testLink);
	connect(adbOff, &QPushButton::clicked, this, &BoardWorkspace::powerOffAdb);

	// об устройстве
	auto about = panel(QStringLiteral("Об устройстве"), Icon::Info);
	m_about->setHorizontalSpacing(14);
	m_about->setVerticalSpacing(6);
	m_about->setColumnStretch(1, 1);
	rowsOf(about)->addLayout(m_about);
	right->addWidget(about);
	right->addStretch();

	connect(back, &QPushButton::clicked, this, &BoardWorkspace::backRequested);
	connect(pencil, &QPushButton::clicked, this, &BoardWorkspace::rename);
	connect(shot, &QToolButton::clicked, this, &BoardWorkspace::saveScreenshot);
	connect(m_keyboard, &QToolButton::clicked, this, [this]() {
		m_shot->setFocus();
		showNote(QStringLiteral("Печатайте на клавиатуре ПК: буквы, Backspace, Enter, стрелки, Ctrl+V"), true);
	});
	connect(m_wide, &QToolButton::toggled, this, [this](bool on) {
		m_scroll->setVisible(on == false);
		m_wide->setText(on ? QStringLiteral("Свернуть") : QStringLiteral("Весь экран"));
	});

	connect(m_shot, &BoardShot::gesture, this, [this](double x0, double y0, double x1, double y1, int milliseconds) {
		const auto area = m_shot->pictureRect();
		const bool tap = std::abs(x1 - x0) * area.width() < 8 && std::abs(y1 - y0) * area.height() < 8;
		QVariantMap command{{QStringLiteral("c"), tap ? QStringLiteral("tap") : QStringLiteral("swipe")},
							{QStringLiteral("x"), QString::number(x0, 'f', 4)}, {QStringLiteral("y"), QString::number(y0, 'f', 4)}};
		if (tap)
		{
			if (milliseconds >= 500)
			{
				command.insert(QStringLiteral("ms"), qMin(milliseconds, 3000));
			}
		}
		else
		{
			command.insert(QStringLiteral("x2"), QString::number(x1, 'f', 4));
			command.insert(QStringLiteral("y2"), QString::number(y1, 'f', 4));
			command.insert(QStringLiteral("ms"), qBound(50, milliseconds, 3000));
		}
		send(command, QString());
	});
	connect(m_shot, &BoardShot::typed, this, [this](const QString& text) {
		send({{QStringLiteral("c"), QStringLiteral("type")}, {QStringLiteral("t"), text}}, QString());
	});
	connect(m_shot, &BoardShot::keyPressed, this, [this](const QString& key) {
		send({{QStringLiteral("c"), QStringLiteral("key")}, {QStringLiteral("k"), key}}, QString());
	});
	connect(m_shot, &BoardShot::pasteRequested, this, [this]() {
		const auto text = QGuiApplication::clipboard()->text();
		if (text.isEmpty() == false)
		{
			send({{QStringLiteral("c"), QStringLiteral("type")}, {QStringLiteral("t"), text}}, QString());
		}
	});

	m_noteTimer.setSingleShot(true);
	m_noteTimer.setInterval(5000);
	connect(&m_noteTimer, &QTimer::timeout, m_note, &QWidget::hide);
	m_loop.setInterval(120);
	connect(&m_loop, &QTimer::timeout, this, &BoardWorkspace::requestShot);
	m_stateTimer.setInterval(8000);
	connect(&m_stateTimer, &QTimer::timeout, this, &BoardWorkspace::requestState);

	setCommandsEnabled(false);
	arrange();
}


void BoardWorkspace::open(const QString& ip)
{
	m_ip = ip;
	m_state = {};
	m_busy = false;
	m_appsLoaded = false;
	m_frames.clear();
	m_rtt = -1;
	m_speed->clear();
	m_shot->setPicture({});
	m_note->hide();
	m_wide->setChecked(false);
	m_apps->clear();
	m_apps->addItem(QStringLiteral("Приложение…"), QString());
	refresh();
	requestState();
	m_loop.start();
	m_stateTimer.start();
}


void BoardWorkspace::stop()
{
	m_loop.stop();
	m_stateTimer.stop();
	m_ip.clear();
}


void BoardWorkspace::refresh()
{
	Board board;
	if (m_ip.isEmpty() || m_link.find(m_ip, board) == false)
	{
		return;
	}

	const auto state = m_link.state(board);
	m_reachable = board.isLost() == false;
	m_capture = board.flags.contains(QLatin1Char('c'));
	m_title->setText(m_link.title(board));
	auto info = QStringList{board.ip};
	if (board.android.isEmpty() == false)
	{
		info.append(QStringLiteral("Android %1").arg(board.android));
	}
	if (const auto group = m_link.group(board); group.isEmpty() == false)
	{
		info.append(group);
	}
	m_subtitle->setText(info.join(QStringLiteral(" · ")));
	m_stateBadge->setText(BoardLink::stateTitle(state.kind));
	m_stateBadge->setProperty("tone", state.kind);
	repolish(m_stateBadge);

	setCommandsEnabled(m_reachable);
	m_shot->setDim(m_reachable == false);
	m_shot->setPlaceholder(m_reachable == false ? QStringLiteral("Нет связи")
						   : state.kind != QLatin1String("online") && state.detail.isEmpty() == false ? state.detail
						   : QStringLiteral("Загрузка экрана…"));

	// об устройстве
	while (auto item = m_about->takeAt(0))
	{
		delete item->widget();
		delete item;
	}
	const QList<QPair<QString, QString>> rows{
		{QStringLiteral("Модель"), board.name}, {QStringLiteral("IP-адрес"), board.ip}, {QStringLiteral("Android"), board.android},
		{QStringLiteral("Состояние"), BoardLink::stateTitle(state.kind)}, {QStringLiteral("Приложение"), m_state.value(QStringLiteral("app")).toString()},
		{QStringLiteral("Архитектура"), m_state.value(QStringLiteral("abi")).toString()}, {QStringLiteral("Группа"), m_link.group(board)}};
	int row = 0;
	for (const auto& [name, value] : rows)
	{
		if (value.isEmpty())
		{
			continue;
		}
		auto key = label(name, "muted");
		auto text = label(value);
		text->setTextFormat(Qt::PlainText);
		text->setTextInteractionFlags(Qt::TextSelectableByMouse);
		m_about->addWidget(key, row, 0, Qt::AlignTop);
		m_about->addWidget(text, row, 1);
		++row;
	}

	if (m_reachable && m_appsLoaded == false)
	{
		m_appsLoaded = true;
		QPointer<BoardWorkspace> self(this);
		m_link.apps(m_ip, [self](const QJsonArray& apps, const QString& error) {
			if (self.isNull())
			{
				return;
			}
			if (error.isEmpty())
			{
				self->fillApps(apps);
			}
			else
			{
				self->m_appsLoaded = false;
			}
		});
	}
}


void BoardWorkspace::fillApps(const QJsonArray& apps)
{
	m_apps->clear();
	m_apps->addItem(QStringLiteral("Приложение…"), QString());
	for (const auto& value : apps)
	{
		const auto object = value.toObject();
		m_apps->addItem(object.value(QStringLiteral("label")).toString(), object.value(QStringLiteral("pkg")).toString());
	}
}


void BoardWorkspace::setCommandsEnabled(bool enabled)
{
	for (auto widget : std::as_const(m_commands))
	{
		widget->setEnabled(enabled);
	}
	m_volume->setEnabled(enabled && m_state.contains(QStringLiteral("vol")));
	const bool canBright = m_state.value(QStringLiteral("bright")).toInt(-1) >= 0 && m_state.value(QStringLiteral("canBright")).toBool(true);
	m_brightness->setEnabled(enabled && canBright);
}


void BoardWorkspace::requestState()
{
	if (m_ip.isEmpty() || m_reachable == false)
	{
		return;
	}
	QPointer<BoardWorkspace> self(this);
	m_link.state(m_ip, [self](const QJsonObject& state, const QString& error) {
		if (self.isNull() == false && error.isEmpty())
		{
			self->applyState(state);
		}
	});
}


void BoardWorkspace::applyState(const QJsonObject& state)
{
	m_state = state;
	m_syncing = true;
	if (m_volume->isSliderDown() == false && state.contains(QStringLiteral("vol")))
	{
		m_volume->setValue(state.value(QStringLiteral("vol")).toInt());
		m_volumeValue->setText(QStringLiteral("%1%").arg(m_volume->value()));
	}
	const int bright = state.value(QStringLiteral("bright")).toInt(-1);
	const bool canBright = bright >= 0 && state.value(QStringLiteral("canBright")).toBool(true);
	if (m_brightness->isSliderDown() == false && canBright)
	{
		m_brightness->setValue(bright);
		m_brightnessValue->setText(QStringLiteral("%1%").arg(bright));
	}
	m_brightnessHint->setVisible(canBright == false);
	if (canBright == false)
	{
		m_brightnessValue->setText(QStringLiteral("—"));
	}
	m_syncing = false;
	refresh();
}


void BoardWorkspace::requestShot()
{
	if (m_busy || m_ip.isEmpty() || m_reachable == false || m_capture == false || isVisible() == false)
	{
		return;
	}
	m_busy = true;
	m_roundTrip.start();
	QPointer<BoardWorkspace> self(this);
	m_link.shot(m_ip, 1280, [self](const QByteArray& body, const QString& error) {
		if (self.isNull())
		{
			return;
		}
		self->m_busy = false;
		QPixmap picture;
		if (error.isEmpty() && picture.loadFromData(body))
		{
			self->m_shot->setPicture(picture);
			self->m_rtt = int(self->m_roundTrip.elapsed());
			const auto now = QDateTime::currentMSecsSinceEpoch();
			self->m_frames.append(now);
			while (self->m_frames.isEmpty() == false && now - self->m_frames.first() > 3000)
			{
				self->m_frames.removeFirst();
			}
			self->m_speed->setText(QStringLiteral("%1 к/с · ответ %2 мс").arg(self->m_frames.size() / 3.0, 0, 'f', 1).arg(self->m_rtt));
		}
	});
}


void BoardWorkspace::send(const QVariantMap& command, const QString& done)
{
	QPointer<BoardWorkspace> self(this);
	m_link.command(m_ip, command, [self, done](const QByteArray&, const QString& error) {
		if (self.isNull())
		{
			return;
		}
		if (error.isEmpty())
		{
			if (done.isEmpty() == false)
			{
				self->showNote(done, true);
			}
		}
		else
		{
			self->showNote(error, false);
		}
	});
}


void BoardWorkspace::showNote(const QString& text, bool ok)
{
	m_note->setText(text);
	m_note->setProperty("kind", ok ? "success" : "error");
	repolish(m_note);
	m_note->show();
	m_noteTimer.start();
}


void BoardWorkspace::showMessageDialog()
{
	QString text;
	int minutes = 0;
	const auto action = BoardDialogs::message(window(), 1, text, minutes);
	if (action == BoardDialogs::MessageAction::Show)
	{
		send({{QStringLiteral("c"), QStringLiteral("msg")}, {QStringLiteral("t"), text}, {QStringLiteral("min"), minutes}}, QStringLiteral("Сообщение показано"));
	}
	else if (action == BoardDialogs::MessageAction::Clear)
	{
		send({{QStringLiteral("c"), QStringLiteral("msgclear")}}, QStringLiteral("Сообщение убрано"));
	}
}


void BoardWorkspace::rename()
{
	Board board;
	if (m_link.find(m_ip, board) == false)
	{
		return;
	}
	auto alias = m_link.alias(board);
	auto group = m_link.group(board);
	if (BoardDialogs::rename(window(), board.name, alias, group))
	{
		m_link.rename(board, alias, group);
		showNote(QStringLiteral("Сохранено"), true);
	}
}


void BoardWorkspace::testLink()
{
	showNote(QStringLiteral("Проверяю связь…"), true);
	QPointer<BoardWorkspace> self(this);
	m_link.linkTest(m_ip, [self](const BoardLink::LinkTest& result) {
		if (self.isNull())
		{
			return;
		}
		self->m_note->hide();
		BoardDialogs::linkTest(self->window(), self->m_title->text(), result);
	});
}


void BoardWorkspace::powerOffAdb()
{
	if (MapTheme::confirmDestructive(window(), QStringLiteral("Выключить (ADB): %1").arg(m_title->text()),
									 QStringLiteral("Команда reboot -p по сети. Нужны отладка по сети на устройстве (порт 5555) и adb.exe. "
													"Включить устройство снова можно только кнопкой на нём самом."), QStringLiteral("Выключить")) == false)
	{
		return;
	}

	const auto ip = m_ip;
	auto watcher = new QFutureWatcher<QString>(this);
	connect(watcher, &QFutureWatcher<QString>::finished, this, [this, watcher]() {
		const auto error = watcher->result();
		watcher->deleteLater();
		showNote(error.isEmpty() ? QStringLiteral("Устройство выключается") : error, error.isEmpty());
	});
	watcher->setFuture(QtConcurrent::run([ip]() { return BoardAdb::powerOff(ip); }));
}


void BoardWorkspace::saveScreenshot()
{
	if (m_shot->hasPicture() == false)
	{
		showNote(QStringLiteral("Картинки ещё нет"), false);
		return;
	}
	const auto base = g_screenshotDirectory.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::PicturesLocation) : g_screenshotDirectory;
	const QDir folder(QDir(base).filePath(QStringLiteral("CaspianScreen")));
	QDir().mkpath(folder.path());
	auto name = m_title->text();
	name.replace(QRegularExpression(QStringLiteral(R"([\\/:*?"<>|])")), QStringLiteral("_"));
	const auto path = folder.filePath(QStringLiteral("%1 %2.png").arg(name, QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH-mm-ss"))));
	if (m_shot->picture().save(path))
	{
		showNote(QStringLiteral("Снимок сохранён: %1").arg(QDir::toNativeSeparators(path)), true);
	}
	else
	{
		showNote(QStringLiteral("Снимок не сохранился"), false);
	}
}


void BoardWorkspace::arrange()
{
	// широкое окно — две колонки справа, узкое — одна
	const bool wide = width() >= 1400;
	m_columns->setDirection(wide ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
	m_scroll->setFixedWidth(wide ? 780 : 390);
}


void BoardWorkspace::resizeEvent(QResizeEvent* event)
{
	QWidget::resizeEvent(event);
	arrange();
}
