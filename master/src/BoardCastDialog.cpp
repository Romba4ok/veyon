// SPDX-License-Identifier: GPL-2.0-or-later

#include <QCheckBox>
#include <QUuid>
#include <QTreeWidget>
#include <QHeaderView>
#include <QGridLayout>
#include <QLineEdit>
#include <QMenu>
#include <QPixmap>
#include <QResizeEvent>
#include <QSettings>
#include <QDateTime>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include "BoardCastDialog.h"
#include "CastSourcePicker.h"
#include "BoardAdopt.h"
#include "BoardConnectDialog.h"
#include "BoardRegistry.h"
#include "BoardScreenDialog.h"
#include "BoardShot.h"
#include "MapData.h"
#include "BoardLink.h"
#include "MapTheme.h"


namespace
{

QLabel* label(const QString& text, const char* kind)
{
	auto widget = new QLabel(text);
	widget->setWordWrap(true);
	widget->setTextFormat(Qt::PlainText);
	widget->setProperty("kind", QLatin1String(kind));
	return widget;
}


QPushButton* button(const QString& text, const char* name, const char* kind)
{
	auto widget = new QPushButton(text);
	widget->setObjectName(QLatin1String(name));
	widget->setCursor(Qt::PointingHandCursor);
	widget->setAutoDefault(false);
	widget->setProperty("kind", QLatin1String(kind));
	return widget;
}


QByteArray json(const QJsonObject& object)
{
	return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

}


BoardCastDialog::BoardCastDialog(const QStringList& boards, QWidget* parent) :
	QDialog(parent)
{
	setObjectName(QStringLiteral("textInputDialog"));
	setWindowTitle(QStringLiteral("Показать мой экран"));
	setMinimumSize(520, 420);
	auto rows = new QVBoxLayout(this);
	rows->setContentsMargins(0, 0, 0, 0);
	auto panel = new BoardCastPanel(boards, false);
	rows->addWidget(panel);
	connect(panel, &BoardCastPanel::closeRequested, this, &QDialog::accept);
}


namespace
{
// настройки вида страницы «Трансляция» (кабинет, плитки) - у каждой учётной записи свои, как в «Компьютерах»
QSettings viewSettings()
{
	return QSettings(QSettings::IniFormat, QSettings::UserScope, QStringLiteral("Veyon CCU"), QStringLiteral("cast"));
}
const QString NoRoom = QStringLiteral("\x01none");
}


BoardCastPanel::BoardCastPanel(const QStringList& boards, bool page, QWidget* parent, MapData* data) :
	QWidget(parent),
	m_wanted(boards),
	m_note(label(QStringLiteral("Запускаю трансляцию…"), "muted")),
	m_controlBanner(new QFrame),
	m_controlText(label(QString(), "muted")),
	m_list(new QGridLayout),
	m_data(data),
	m_start(button(QStringLiteral("Показать"), "castStart", "primary")),
	m_stop(button(QStringLiteral("Остановить"), "castStop", "outline")),
	m_update(button(QStringLiteral("Обновить приложение"), "castUpdate", "outline"))
{
	setObjectName(QStringLiteral("castPanel"));

	auto rows = new QVBoxLayout(this);
	rows->setContentsMargins(page ? 24 : 20, page ? 20 : 18, page ? 24 : 20, page ? 16 : 18);
	rows->setSpacing(12);

	auto head = new QHBoxLayout;
	head->setSpacing(12);
	auto mark = new QLabel;
	mark->setPixmap(MapTheme::badge(MapTheme::Icon::Cast, MapTheme::PrimaryPressed, MapTheme::PrimaryLight));
	head->addWidget(mark, 0, Qt::AlignTop);
	auto titles = new QVBoxLayout;
	titles->setSpacing(2);
	titles->addWidget(label(page ? QStringLiteral("Интерактивные панели") : QStringLiteral("Показать мой экран"), page ? "title" : "heading"));
	titles->addWidget(label(QStringLiteral("На отмеченных досках откроется экран этого ПК. CaspianScreen на доске должна быть открыта."), "muted"));
	head->addLayout(titles, 1);
	rows->addLayout(head);

	m_note->setObjectName(QStringLiteral("castNote"));
	rows->addWidget(m_note);

	// доски добавляют только в Configurator (кабинет, IP, MAC, как ПК) и привязывают только по ключу Veyon (BoardAdopt): кода нет
	if (page && m_data)
	{
		m_pairBanner = new QFrame;
		m_pairBanner->setProperty("kind", QStringLiteral("card"));
		m_pairBanner->setObjectName(QStringLiteral("castPair"));
		auto pairRow = new QHBoxLayout(m_pairBanner);
		pairRow->setContentsMargins(14, 8, 14, 8);
		m_pairText = label(QString(), "muted");
		m_pairText->setWordWrap(true);
		pairRow->addWidget(m_pairText, 1);
		m_pairBanner->hide();
		rows->addWidget(m_pairBanner);
	}

	// кто-то управляет этим ПК с доски: видно сразу, и можно прекратить
	m_controlBanner->setProperty("kind", QStringLiteral("card"));
	m_controlBanner->setObjectName(QStringLiteral("castControl"));
	auto bannerRow = new QHBoxLayout(m_controlBanner);
	bannerRow->setContentsMargins(14, 8, 14, 8);
	bannerRow->addWidget(m_controlText, 1);
	auto stopControl = button(QStringLiteral("Прекратить"), "castControlStop", "outline");
	bannerRow->addWidget(stopControl, 0, Qt::AlignVCenter);
	connect(stopControl, &QPushButton::clicked, this, [this]() { command(QStringLiteral("/api/host/control/stop"), json({})); });
	m_controlBanner->hide();
	rows->addWidget(m_controlBanner);

	// как в «Компьютерах»: кабинет, поиск и вид (плитки с экранами досок или список)
	if (page)
	{
		auto filters = new QHBoxLayout;
		filters->setSpacing(8);
		m_room = viewSettings().value(QStringLiteral("room")).toString();
		{
			m_rooms = new QTreeWidget;
			m_rooms->setObjectName(QStringLiteral("castRooms"));
			m_rooms->setHeaderHidden(true);
			m_rooms->setColumnCount(1);
			m_rooms->setFixedWidth(250);
			m_rooms->setIndentation(18);
			m_rooms->setFrameShape(QFrame::NoFrame);
			m_rooms->setFocusPolicy(Qt::NoFocus);
			m_rooms->setToolTip(QStringLiteral("Щелчок по кабинету показывает его доски, отметки - те же, что на плитках"));
			// выбор кабинета (или доски - тогда её кабинета)
			connect(m_rooms, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item) {
				const auto room = item->data(0, Qt::UserRole + 1).toString();
				if (room != m_room)
				{
					m_room = room;
					viewSettings().setValue(QStringLiteral("room"), m_room);
					relayout();
				}
			});
			// отметка в дереве = отметка на плитке (у кабинета - все его доски)
			connect(m_rooms, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* item) {
				if (m_treeSync)
				{
					return;
				}
				const auto id = item->data(0, Qt::UserRole).toString();
				if (id.isEmpty() || m_rows.contains(id) == false)
				{
					return;
				}
				const auto check = m_rows[id].check;
				if (check->isEnabled() == false && item->checkState(0) == Qt::Checked)
				{
					refreshTree();
					return;
				}
				const QSignalBlocker blocker(check);
				check->setChecked(item->checkState(0) == Qt::Checked);
				updateButtons();
			});
		}
		m_search = new QLineEdit;
		m_search->setObjectName(QStringLiteral("castSearch"));
		m_search->setPlaceholderText(QStringLiteral("Найти доску"));
		m_search->setClearButtonEnabled(true);
		m_search->addAction(MapTheme::icon(MapTheme::Icon::Search), QLineEdit::LeadingPosition);
		m_tilesButton = button(QStringLiteral("Экраны досок"), "castTiles", "outline");
		m_tilesButton->setCheckable(true);
		m_tilesButton->setToolTip(QStringLiteral("Плитки с картинкой экрана каждой доски или короткий список"));
		filters->addWidget(m_search, 1);
		filters->addWidget(m_tilesButton);
		rows->addLayout(filters);
		auto settings = viewSettings();
		m_tiles = settings.value(QStringLiteral("tiles"), true).toBool();
		m_tilesButton->setChecked(m_tiles);
		connect(m_search, &QLineEdit::textChanged, this, &BoardCastPanel::relayout);
		connect(m_tilesButton, &QPushButton::toggled, this, [this](bool on) {
			m_tiles = on;
			viewSettings().setValue(QStringLiteral("tiles"), on);
			m_columns = 0;
			relayout();
		});
	}
	else
	{
		m_tiles = false; // окно «Показать мой экран»: короткий список
	}

	auto content = new QWidget;
	auto contentRows = new QVBoxLayout(content);
	contentRows->setContentsMargins(0, 0, 0, 0);
	m_list->setSpacing(10);
	contentRows->addLayout(m_list);
	contentRows->addStretch();
	m_scroll = new QScrollArea;
	m_scroll->setFrameShape(QFrame::NoFrame);
	m_scroll->setWidgetResizable(true);
	m_scroll->setWidget(content);
	if (m_rooms)
	{
		// как в «Компьютерах»: слева кабинеты с досками, справа плитки
		auto split = new QHBoxLayout;
		split->setSpacing(16);
		split->addWidget(m_rooms);
		split->addWidget(m_scroll, 1);
		rows->addLayout(split, 1);
	}
	else
	{
		rows->addWidget(m_scroll, 1);
	}

	m_shotTimer.setInterval(1500);
	connect(&m_shotTimer, &QTimer::timeout, this, &BoardCastPanel::nextThumbnail);

	auto actions = new QHBoxLayout;
	if (page)
	{
		// общая панель сверху, как в «Компьютерах»: отметка всех, счётчик и команды для отмеченных досок
		auto bar = new QFrame;
		bar->setObjectName(QStringLiteral("castBar"));
		bar->setProperty("kind", QStringLiteral("card"));
		auto barRow = new QHBoxLayout(bar);
		barRow->setContentsMargins(16, 8, 16, 8);
		barRow->setSpacing(8);
		m_selectAll = new MapTheme::CheckBox;
		m_selectAll->setObjectName(QStringLiteral("castSelectAll"));
		m_counter = new QLabel;
		m_counter->setObjectName(QStringLiteral("castCounter"));
		m_counter->setMinimumWidth(150);
		auto divider = new QFrame;
		divider->setProperty("kind", QStringLiteral("divider"));
		barRow->addWidget(m_selectAll);
		barRow->addWidget(m_counter);
		barRow->addWidget(divider);
		connect(m_selectAll, &QCheckBox::clicked, this, [this]() {
			// как в «Компьютерах»: выбрать все показанные, а если выбраны все - снять
			QList<QCheckBox*> shown;
			bool all = true;
			for (const auto& row : std::as_const(m_rows))
			{
				if (row.widget && matches(row) && row.check->isEnabled())
				{
					shown << row.check;
					all = all && row.check->isChecked();
				}
			}
			for (auto check : std::as_const(shown))
			{
				const QSignalBlocker blocker(check);
				check->setChecked(all == false);
			}
			updateButtons();
		});
		const auto tool = [](QPushButton* target, MapTheme::Icon icon, const QString& tip) {
			target->setIconSize({20, 20});
			target->setToolTip(tip);
			MapTheme::setPicture(target, icon);
		};
		// «Демонстрация» только на доски: выбрать экран или окно; ученическим ПК не показывается
		m_start->setText(QStringLiteral("Демонстрация"));
		m_stop->setText(QStringLiteral("Остановить демонстрацию"));
		tool(m_start, MapTheme::Icon::Cast, QStringLiteral("Выбрать экран или окно и показать на досках: на отмеченных, без отметок — на всех в кабинете. Ученикам не показывается"));
		tool(m_stop, MapTheme::Icon::Close, QStringLiteral("Остановить показ на отмеченных досках, без отметок — на всех"));
		tool(m_update, MapTheme::Icon::Download, QString());
		auto wake = button(QStringLiteral("Включить"), "castWake", "outline");
		tool(wake, MapTheme::Icon::Power, QStringLiteral("Включить отмеченные доски по сети (Wake-on-LAN, если это разрешено в настройках доски)"));
		m_reboot = button(QStringLiteral("Перезагрузить"), "castReboot", "outline");
		tool(m_reboot, MapTheme::Icon::Refresh, QStringLiteral("Перезагрузить отмеченные доски"));
		m_power = button(QStringLiteral("Выключить"), "castPower", "danger");
		tool(m_power, MapTheme::Icon::Power, QStringLiteral("Выключить отмеченные доски, не подходя к ним"));
		m_wake = wake;
		barRow->addWidget(m_start);
		barRow->addWidget(m_stop);
		barRow->addWidget(wake);
		barRow->addWidget(m_reboot);
		barRow->addWidget(m_power);
		barRow->addWidget(m_update);
		barRow->addStretch();
		rows->insertWidget(1, bar); // сразу под заголовком
		connect(wake, &QPushButton::clicked, this, [this]() {
			for (const auto& id : checked())
			{
				command(QStringLiteral("/api/board/wake"), json({{QStringLiteral("dev_id"), id}}));
			}
		});
		connect(m_reboot, &QPushButton::clicked, this, [this]() {
			const auto boards = checked();
			if (boards.isEmpty() ||
				MapTheme::confirmDestructive(this, QStringLiteral("Перезагрузить отмеченные доски (%1)?").arg(boards.size()),
											 QStringLiteral("Доски перезапустятся, показ на них прервётся."),
											 QStringLiteral("Перезагрузить")) == false)
			{
				return;
			}
			for (const auto& id : boards)
			{
				command(QStringLiteral("/api/board/cmd"), json({{QStringLiteral("dev_id"), id}, {QStringLiteral("cmd"), QJsonObject{{QStringLiteral("c"), QStringLiteral("reboot")}}}}));
			}
		});
		connect(m_power, &QPushButton::clicked, this, [this]() {
			const auto boards = checked();
			if (boards.isEmpty() ||
				MapTheme::confirmDestructive(this, QStringLiteral("Выключить отмеченные доски (%1)?").arg(boards.size()),
											 QStringLiteral("Доски выключатся полностью. Включить их снова можно только кнопкой на доске или пультом."),
											 QStringLiteral("Выключить")) == false)
			{
				return;
			}
			for (const auto& id : boards)
			{
				command(QStringLiteral("/api/board/cmd"), json({{QStringLiteral("dev_id"), id}, {QStringLiteral("cmd"), QJsonObject{{QStringLiteral("c"), QStringLiteral("poweroff")}}}}));
			}
		});
	}
	if (page == false)
	{
		actions->addWidget(m_stop);
		actions->addWidget(m_update);
		actions->addStretch();
		auto close = button(QStringLiteral("Закрыть"), "castClose", "cancel");
		actions->addWidget(close);
		connect(close, &QPushButton::clicked, this, &BoardCastPanel::closeRequested);
		actions->addWidget(m_start);
		rows->addLayout(actions);
	}

	connect(m_start, &QPushButton::clicked, this, [this]() { start(checked().isEmpty() ? shown() : checked()); });
	connect(m_update, &QPushButton::clicked, this, [this]() { updateApp(checked()); });
	connect(m_stop, &QPushButton::clicked, this, [this]() {
		// отмеченные с идущим показом, без отметок — все
		QStringList targets;
		for (const auto& id : checked())
		{
			if (m_active.contains(id))
			{
				targets << id;
			}
		}
		if (targets.isEmpty())
		{
			command(QStringLiteral("/api/cast/stop"), json({}));
		}
		for (const auto& id : std::as_const(targets))
		{
			command(QStringLiteral("/api/cast/stop"), json({{QStringLiteral("dev_id"), id}}));
		}
	});

	m_timer.setInterval(1500);
	connect(&m_timer, &QTimer::timeout, this, &BoardCastPanel::refresh);
	connect(&m_host, &BoardHost::changed, this, [this]() {
		if (m_host.problem().isEmpty() == false)
		{
			m_note->setText(m_host.problem());
			m_note->show();
		}
		else if (m_host.state().ready && isVisible() && m_timer.isActive() == false)
		{
			m_timer.start();
			refresh();
		}
	});
	updateButtons();
}


void BoardCastPanel::showEvent(QShowEvent* event)
{
	QWidget::showEvent(event);
	// программу трансляции запускаем, только когда список понадобился
	if (m_started == false || m_host.problem().isEmpty() == false)
	{
		m_started = true;
		m_host.begin(false);
	}
	else if (m_host.state().ready)
	{
		m_timer.start();
		refresh();
	}
	m_shotTimer.start();
}


void BoardCastPanel::hideEvent(QHideEvent* event)
{
	m_timer.stop();
	m_shotTimer.stop();
	QWidget::hideEvent(event);
}


void BoardCastPanel::refresh()
{
	if (m_refreshing)
	{
		return;
	}
	m_refreshing = true;
	m_host.call(QStringLiteral("/api/cast"), {}, [this](const QJsonObject& cast, const QString& error) {
		m_refreshing = false;
		if (error.isEmpty() == false || cast.value(QStringLiteral("available")).toBool() == false)
		{
			m_note->setText(QStringLiteral("Программа трансляции не отвечает: %1").arg(error));
			m_note->show();
			return;
		}
		apply(cast);
	});
}


void BoardCastPanel::apply(const QJsonObject& cast)
{
	const auto devices = cast.value(QStringLiteral("devices")).toArray();
	const auto results = cast.value(QStringLiteral("results")).toObject();
	QHash<QString, QString> states;
	m_active.clear();
	for (const auto& value : cast.value(QStringLiteral("active")).toArray())
	{
		const auto active = value.toObject();
		const auto id = active.value(QStringLiteral("dev_id")).toString();
		m_active.insert(id);
		states.insert(id, active.value(QStringLiteral("state")).toString());
	}

	const auto update = cast.value(QStringLiteral("update")).toObject();
	m_updateVersion = update.value(QStringLiteral("version")).toString();
	m_updateBuild = update.value(QStringLiteral("build")).toInt();
	const auto now = QDateTime::currentSecsSinceEpoch();
	for (auto it = m_updateNotes.begin(); it != m_updateNotes.end();)
	{
		it = now - it->first > 120 ? m_updateNotes.erase(it) : std::next(it);
	}

	const auto controlling = cast.value(QStringLiteral("controlling")).toObject();
	m_controlBanner->setVisible(controlling.isEmpty() == false);
	m_controlText->setText(QStringLiteral("Доска «%1» управляет этим ПК: касание экрана и кнопки на доске работают как мышь и клавиатура.")
							   .arg(controlling.value(QStringLiteral("name")).toString()));

	QSet<QString> present;
	QSet<QUuid> paired;	// записи Configurator, у которых есть привязанная доска
	QStringList starting;
	if (m_data && (m_locations.isEmpty() || QDateTime::currentMSecsSinceEpoch() - m_locationsAt > 30000))
	{
		m_locations = m_data->locations(); // каталог Veyon меняется редко: перечитываем раз в 30 с
		m_locationsAt = QDateTime::currentMSecsSinceEpoch();
	}
	for (const auto& value : devices)
	{
		const auto device = value.toObject();
		const auto id = device.value(QStringLiteral("dev_id")).toString();
		present.insert(id);
		auto& row = m_rows[id];
		if (row.widget == nullptr)
		{
			row.widget = new QFrame(m_scroll->widget()); // сразу внутри списка: без родителя показ сделал бы её отдельным окном
			row.widget->hide();
			row.widget->setProperty("kind", QStringLiteral("card"));
			auto outer = new QVBoxLayout(row.widget);
			outer->setContentsMargins(14, 10, 14, 10);
			outer->setSpacing(8);
			// плитка: экран доски сверху, как миниатюра ПК в «Компьютерах»
			row.thumb = new BoardShot;
			row.thumb->setCompact();
			row.thumb->setPlaceholder(QStringLiteral("Экран доски…"));
			outer->addWidget(row.thumb);
			auto layout = new QHBoxLayout;
			layout->setSpacing(8);
			auto column = new QVBoxLayout;
			column->setSpacing(2);
			row.check = new QCheckBox;
			row.check->setCursor(Qt::PointingHandCursor);
			row.check->setChecked(m_wanted.contains(id));
			row.state = label(QString(), "muted");
			row.room = label(QString(), "muted");
			column->addWidget(row.check);
			column->addWidget(row.state);
			column->addWidget(row.room);
			layout->addLayout(column, 1);
			outer->addLayout(layout);
			auto buttons = new QHBoxLayout;
			buttons->setSpacing(6);
			// управление ПК с доски включено всегда (права выдаёт caspian-host.exe), галочки нет
			// экран доски на этом ПК: смотреть и управлять мышью (BoardScreenDialog)
			auto screen = button(QStringLiteral("Экран доски"), "castScreen", "outline");
			const auto checkBox = row.check;
			connect(screen, &QPushButton::clicked, this, [this, id, checkBox]() {
				auto dialog = new BoardScreenDialog(id, checkBox->text(), window());
				dialog->setAttribute(Qt::WA_DeleteOnClose);
				dialog->show();
			});
			auto room = button(QStringLiteral("Кабинет"), "castRoomSet", "outline");
			room->setToolTip(QStringLiteral("В каком кабинете стоит доска: по нему доски разбиты на странице и показаны на карте"));
			room->setVisible(m_data != nullptr);
			row.roomButton = room;
			connect(room, &QPushButton::clicked, this, [this, id, room]() { chooseRoom(id, room); });
			// «Отвязать» здесь нет: доски заводят и убирают в Configurator («Android-устройства»)
			buttons->addWidget(screen);
			buttons->addWidget(room);
			buttons->addStretch();
			outer->addLayout(buttons);
			// двойной щелчок по экрану доски - то же, что «Экран доски»
			connect(row.thumb, &BoardShot::activated, screen, &QPushButton::click);
			row.thumb->setToolTip(QStringLiteral("Двойной щелчок - открыть экран доски"));
			connect(row.check, &QCheckBox::toggled, this, &BoardCastPanel::updateButtons);
			m_columns = 0;
		}
		row.name = device.value(QStringLiteral("name")).toString();
		row.roomName = device.value(QStringLiteral("room")).toString();
		// доска заведена в Configurator (кабинет, IP, MAC - как у ПК): кабинет берётся оттуда, кнопка не нужна
		bool configured = false;
		if (m_data)
		{
			const auto ip = device.value(QStringLiteral("ip")).toString();
			const auto mac = BoardRegistry::normalMac(device.value(QStringLiteral("mac")).toString());
			for (const auto& location : m_locations)
			{
				for (const auto& entry : location.boards)
				{
					if ((mac.isEmpty() == false && BoardRegistry::normalMac(entry.macAddress()) == mac) ||
						(ip.isEmpty() == false && entry.hostName() == ip))
					{
						row.roomName = location.name;
						configured = true;
						paired.insert(entry.networkObjectUid());
					}
				}
			}
		}
		row.roomButton->setVisible(m_data != nullptr && configured == false);
		row.roomButton->setToolTip(QStringLiteral("В каком кабинете стоит доска. Удобнее завести её в Configurator в нужном кабинете, "
												  "с IP и MAC, как ПК: тогда кабинет и включение по сети берутся оттуда"));
		row.room->setText(row.roomName.isEmpty() ? QStringLiteral("Кабинет не выбран") : row.roomName);
		row.room->setVisible(m_data != nullptr);
		row.check->setText(device.value(QStringLiteral("name")).toString());
		row.perms.clear();
		for (const auto& perm : device.value(QStringLiteral("perms")).toArray())
		{
			row.perms << perm.toString();
		}

		const bool selectable = device.value(QStringLiteral("selectable")).toBool();
		row.selectable = selectable;
		row.live = states.value(id) == QLatin1String("live");
		if (row.live && row.thumb)
		{
			row.thumb->setPicture({});
			row.thumb->setPlaceholder(QStringLiteral("Показывает экран этого ПК"));
		}
		row.check->setEnabled(selectable);
		const auto result = results.value(id).toObject();
		QString text;
		if (states.value(id) == QLatin1String("live"))
		{
			text = QStringLiteral("● Идёт показ");
		}
		else if (states.contains(id))
		{
			text = QStringLiteral("Подключается…");
		}
		else if (result.isEmpty() == false && result.value(QStringLiteral("ok")).toBool() == false)
		{
			text = result.value(QStringLiteral("error")).toString();
		}
		else if (selectable == false)
		{
			text = device.value(QStringLiteral("reason")).toString();
		}
		else if (m_updateNotes.contains(id))
		{
			text = m_updateNotes.value(id).second;
		}
		else
		{
			text = device.value(QStringLiteral("ip")).toString();
			// версия приложения на доске известна после первой команды (показ, обновление)
			const auto app = device.value(QStringLiteral("app")).toObject();
			if (app.isEmpty() == false)
			{
				text += QStringLiteral(" · приложение %1").arg(app.value(QStringLiteral("vn")).toString());
				if (m_updateBuild > 0 && app.value(QStringLiteral("v")).toInteger() % 1000 < m_updateBuild)
				{
					text += QStringLiteral(" (на ПК есть %1)").arg(m_updateVersion);
				}
			}
		}
		row.state->setText(text);
		if (selectable && m_wanted.contains(id))
		{
			starting << id;
		}
	}

	for (auto it = m_rows.begin(); it != m_rows.end();)
	{
		if (present.contains(it.key()))
		{
			++it;
			continue;
		}
		it->widget->deleteLater();
		it = m_rows.erase(it);
	}
	relayout();

	QStringList unknown;
	for (const auto& id : std::as_const(m_wanted))
	{
		if (present.contains(id) == false)
		{
			unknown << id;
		}
	}
	// заведённые в Configurator, но не привязанные: привязываем по ключу Veyon сами (BoardAdopt), причину неудачи показываем
	QStringList unpaired;
	for (const auto& location : std::as_const(m_locations))
	{
		for (const auto& entry : location.boards)
		{
			if (paired.contains(entry.networkObjectUid()))
			{
				continue;
			}
			const auto ip = entry.hostName(), mac = entry.macAddress();
			BoardAdopt::tryAdopt(m_host, ip, mac, [this](bool ok) {
				if (ok)
				{
					refresh();
				}
			});
			const auto why = BoardAdopt::lastError(ip, mac);
			unpaired << QStringLiteral("«%1» (%2)%3").arg(entry.displayName(), location.name,
														 why.isEmpty() ? QStringLiteral(" - привязываю по ключу…") : QStringLiteral(": ") + why);
		}
	}
	if (m_pairBanner)
	{
		m_pairBanner->setVisible(unpaired.isEmpty() == false);
		m_pairText->setText(QStringLiteral("Заведены в Configurator, но ещё не привязаны к этому ПК:\n%1\n"
										   "Привязка идёт сама по ключу Veyon, если на доске загружен открытый ключ (CaspianScreen → «Ключ администратора»).").arg(unpaired.join(QLatin1Char('\n'))));
	}

	if (m_rows.isEmpty())
	{
		m_note->setText(unpaired.isEmpty() ? QStringLiteral("Досок нет. Заведите доску в Veyon Configurator, как ПК: в нужном кабинете, "
															"с MAC и IP (имя «Доска …»), загрузите на доску ключ администратора и перезапустите Master: доска привяжется сама.")
										   : QStringLiteral("Привязанных досок пока нет."));
		m_note->show();
	}
	else if (unknown.isEmpty() == false)
	{
		m_note->setText(QStringLiteral("Выбранное устройство ещё не привязано к этому ПК для показа: заведите его в Configurator и загрузите на доску ключ администратора."));
		m_note->show();
	}
	else
	{
		m_note->hide();
	}

	if (m_wanted.isEmpty() == false)
	{
		m_wanted.clear();	// сами начинаем только один раз, при открытии окна
		if (starting.isEmpty() == false)
		{
			start(starting);
		}
	}
	updateButtons();
}


void BoardCastPanel::resizeEvent(QResizeEvent* event)
{
	QWidget::resizeEvent(event);
	relayout();
}


QStringList BoardCastPanel::roomNames() const
{
	QStringList names;
	if (m_data)
	{
		for (const auto& location : m_data->locations())
		{
			names << location.name;
		}
	}
	for (const auto& row : m_rows)
	{
		if (row.roomName.isEmpty() == false && names.contains(row.roomName) == false)
		{
			names << row.roomName; // кабинет, которого уже нет в Veyon, всё равно виден
		}
	}
	return names;
}


bool BoardCastPanel::matches(const Row& row) const
{
	if (m_search && m_search->text().trimmed().isEmpty() == false &&
		row.name.contains(m_search->text().trimmed(), Qt::CaseInsensitive) == false &&
		row.roomName.contains(m_search->text().trimmed(), Qt::CaseInsensitive) == false)
	{
		return false;
	}
	const auto room = m_rooms ? m_room : QString();
	if (room.isEmpty())
	{
		return true;
	}
	return room == NoRoom ? row.roomName.isEmpty() : row.roomName == room;
}


// Доски по кабинетам: при «Все кабинеты» - с заголовком каждого кабинета; плитки по ширине окна
void BoardCastPanel::relayout()
{
	refreshTree();

	const int width = m_scroll ? m_scroll->viewport()->width() : this->width();
	const int columns = m_tiles ? qMax(1, width / 330) : 1;
	m_columns = columns;

	while (m_list->count() > 0)
	{
		delete m_list->takeAt(0);
	}
	qDeleteAll(m_headers);
	m_headers.clear();

	QList<QString> ids = m_rows.keys();
	std::sort(ids.begin(), ids.end(), [this](const QString& a, const QString& b) {
		const auto& ra = m_rows[a];
		const auto& rb = m_rows[b];
		// по кабинетам, доски без кабинета - в конце
		if (ra.roomName != rb.roomName)
		{
			return ra.roomName.isEmpty() != rb.roomName.isEmpty() ? rb.roomName.isEmpty() : ra.roomName.localeAwareCompare(rb.roomName) < 0;
		}
		return ra.name.localeAwareCompare(rb.name) < 0;
	});
	const bool groups = m_rooms && m_room.isEmpty();
	int line = 0, column = 0;
	QString group = QStringLiteral("\x02");
	for (const auto& id : ids)
	{
		auto& row = m_rows[id];
		row.thumb->setVisible(m_tiles);
		if (matches(row) == false)
		{
			row.widget->hide();
			continue;
		}
		row.widget->show();
		if (groups && row.roomName != group)
		{
			group = row.roomName;
			if (column > 0)
			{
				++line;
				column = 0;
			}
			auto header = label(group.isEmpty() ? QStringLiteral("Без кабинета") : group, "heading");
			m_headers << header;
			m_list->addWidget(header, line++, 0, 1, columns);
		}
		m_list->addWidget(row.widget, line, column);
		if (++column >= columns)
		{
			column = 0;
			++line;
		}
	}
	for (int c = 0; c < 8; ++c)
	{
		m_list->setColumnStretch(c, c < columns ? 1 : 0);
	}
	updateButtons(); // счётчик и «выбрать все» зависят от показанных
}


void BoardCastPanel::refreshTree()
{
	if (m_rooms == nullptr)
	{
		return;
	}
	// кабинеты и их доски (по имени); пустые кабинеты тоже видны - туда доску можно завести в Configurator
	const auto names = roomNames();
	QList<QString> ids = m_rows.keys();
	std::sort(ids.begin(), ids.end(), [this](const QString& a, const QString& b) { return m_rows[a].name.localeAwareCompare(m_rows[b].name) < 0; });
	bool noRoom = false;
	QString key = names.join(QLatin1Char('|')) + QLatin1Char('#');
	for (const auto& id : std::as_const(ids))
	{
		key += id + QLatin1Char(',') + m_rows[id].roomName + QLatin1Char(',') + m_rows[id].name + QLatin1Char(';');
		noRoom = noRoom || m_rows[id].roomName.isEmpty();
	}
	if (m_room.isEmpty() == false && m_room != NoRoom && names.contains(m_room) == false)
	{
		m_room.clear(); // кабинет убрали из Veyon
	}

	m_treeSync = true;
	if (key != m_treeKey)
	{
		m_treeKey = key;
		m_rooms->clear();
		const auto add = [&](const QString& text, const QString& room, bool boards) {
			auto item = new QTreeWidgetItem(m_rooms);
			item->setData(0, Qt::UserRole + 1, room);
			item->setIcon(0, MapTheme::icon(room.isEmpty() ? MapTheme::Icon::Rooms : MapTheme::Icon::Monitor, MapTheme::Primary));
			item->setText(0, text);
			if (boards == false)
			{
				return item;
			}
			for (const auto& id : std::as_const(ids))
			{
				const auto& row = m_rows[id];
				if (room == NoRoom ? row.roomName.isEmpty() == false : row.roomName != room)
				{
					continue;
				}
				auto child = new QTreeWidgetItem(item);
				child->setData(0, Qt::UserRole, id);
				child->setData(0, Qt::UserRole + 1, room);
				child->setText(0, row.name);
				child->setFlags(child->flags() | Qt::ItemIsUserCheckable);
				child->setCheckState(0, Qt::Unchecked);
			}
			if (item->childCount() > 0)
			{
				item->setFlags(item->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsAutoTristate);
				item->setText(0, QStringLiteral("%1 (%2)").arg(text).arg(item->childCount()));
			}
			item->setExpanded(true);
			return item;
		};
		add(QStringLiteral("Все кабинеты"), QString(), false);
		for (const auto& name : names)
		{
			add(name, name, true);
		}
		if (noRoom)
		{
			add(QStringLiteral("Без кабинета"), NoRoom, true);
		}
	}
	// отметки и состояние - с плиток
	for (int i = 0; i < m_rooms->topLevelItemCount(); ++i)
	{
		auto item = m_rooms->topLevelItem(i);
		item->setSelected(item->data(0, Qt::UserRole + 1).toString() == m_room);
		for (int c = 0; c < item->childCount(); ++c)
		{
			auto child = item->child(c);
			const auto& row = m_rows[child->data(0, Qt::UserRole).toString()];
			child->setCheckState(0, row.check->isChecked() ? Qt::Checked : Qt::Unchecked);
			child->setDisabled(row.check->isEnabled() == false);
			child->setIcon(0, MapTheme::icon(row.selectable ? MapTheme::Icon::Monitor : MapTheme::Icon::MonitorOff,
											 row.live ? MapTheme::Primary : row.selectable ? MapTheme::Success : MapTheme::Offline));
			child->setToolTip(0, row.state->text());
		}
	}
	m_treeSync = false;
}


// Миниатюры экранов досок: по одной за раз, каждая не чаще раза в 5 с, только видимые плитки
void BoardCastPanel::nextThumbnail()
{
	if (m_tiles == false || m_shotBusy || m_host.state().ready == false || isVisible() == false)
	{
		return;
	}
	const auto now = QDateTime::currentMSecsSinceEpoch();
	QString pick;
	qint64 oldest = now;
	for (auto it = m_rows.cbegin(); it != m_rows.cend(); ++it)
	{
		if (it->widget->isVisible() && it->selectable && it->live == false && now - it->shotAt > 5000 && it->shotAt < oldest)
		{
			oldest = it->shotAt;
			pick = it.key();
		}
	}
	if (pick.isEmpty())
	{
		return;
	}
	m_shotBusy = true;
	m_rows[pick].shotAt = now;
	const auto body = json({{QStringLiteral("dev_id"), pick}, {QStringLiteral("w"), 480}});
	m_host.callRaw(QStringLiteral("/api/board/shot"), body, [this, pick](const QByteArray& jpeg, const QString& error) {
		m_shotBusy = false;
		if (m_rows.contains(pick) == false)
		{
			return;
		}
		auto& row = m_rows[pick];
		QPixmap picture;
		if (error.isEmpty() && picture.loadFromData(jpeg, "JPEG"))
		{
			row.thumb->setPicture(picture);
			row.thumb->setDim(false);
		}
		else if (row.thumb->hasPicture())
		{
			row.thumb->setDim(true);
		}
		else
		{
			// экран не виден: на доске выключена служба управления или доска не в сети
			row.thumb->setPlaceholder(error.contains(QStringLiteral("Спец. возможности")) ? QStringLiteral("Экран не виден: на доске не включено управление с ПК")
																				   : QStringLiteral("Экран доски не виден"));
		}
	}, 8000);
}


void BoardCastPanel::chooseRoom(const QString& id, QWidget* anchor)
{
	QMenu menu(this);
	const auto current = m_rows.value(id).roomName;
	const auto add = [&](const QString& text, const QString& room) {
		auto action = menu.addAction(text);
		action->setCheckable(true);
		action->setChecked(room == current);
		action->setData(room);
	};
	for (const auto& name : roomNames())
	{
		add(name, name);
	}
	menu.addSeparator();
	add(QStringLiteral("Без кабинета"), QString());
	if (auto chosen = menu.exec(anchor->mapToGlobal(QPoint(0, anchor->height()))))
	{
		command(QStringLiteral("/api/host/rename"), json({{QStringLiteral("dev_id"), id}, {QStringLiteral("name"), m_rows.value(id).name},
													  {QStringLiteral("room"), chosen->data().toString()}}));
	}
}


QStringList BoardCastPanel::shown() const
{
	// доски кабинета, которые видны сейчас (поиск и выбранный кабинет учтены) и к которым можно отправить показ
	QStringList result;
	for (auto it = m_rows.cbegin(); it != m_rows.cend(); ++it)
	{
		if (it->widget && matches(*it) && it->check->isEnabled())
		{
			result << it.key();
		}
	}
	return result;
}


QStringList BoardCastPanel::checked() const
{
	QStringList result;
	for (auto it = m_rows.cbegin(); it != m_rows.cend(); ++it)
	{
		if (it->check->isChecked())
		{
			result << it.key();
		}
	}
	return result;
}


void BoardCastPanel::start(const QStringList& boards)
{
	if (boards.isEmpty())
	{
		return;
	}
	// что показывать: весь экран или одно окно; выбор общий для досок и ученических ПК
	if (CastSourcePicker::pick(window()) == false)
	{
		return;
	}
	for (const auto& id : boards)
	{
		if (m_rows.contains(id))
		{
			m_rows.value(id).state->setText(QStringLiteral("Включаю показ…"));
		}
	}
	command(QStringLiteral("/api/cast/start"), json({{QStringLiteral("dev_ids"), QJsonArray::fromStringList(boards)}}));
}


void BoardCastPanel::updateApp(const QStringList& boards)
{
	if (boards.isEmpty())
	{
		return;
	}
	for (const auto& id : boards)
	{
		if (m_rows.contains(id))
		{
			m_rows.value(id).state->setText(QStringLiteral("Отправляю обновление…"));
		}
	}
	m_busy = true;
	updateButtons();
	m_host.call(QStringLiteral("/api/cast/update"), json({{QStringLiteral("dev_ids"), QJsonArray::fromStringList(boards)}}),
				[this](const QJsonObject& reply, const QString& error) {
		m_busy = false;
		if (error.isEmpty() == false)
		{
			m_note->setText(error);
			m_note->show();
		}
		const auto now = QDateTime::currentSecsSinceEpoch();
		for (const auto& value : reply.value(QStringLiteral("results")).toArray())
		{
			const auto r = value.toObject();
			const auto text = r.value(QStringLiteral("ok")).toBool() ? r.value(QStringLiteral("note")).toString() : r.value(QStringLiteral("error")).toString();
			m_updateNotes.insert(r.value(QStringLiteral("dev_id")).toString(), {now, text});
		}
		updateButtons();
		refresh();
	}, 30000);
}


void BoardCastPanel::command(const QString& path, const QByteArray& body)
{
	m_busy = true;
	updateButtons();
	// доска может не отвечать: команда ждёт дольше обычного опроса
	m_host.call(path, body, [this](const QJsonObject&, const QString& error) {
		m_busy = false;
		if (error.isEmpty() == false)
		{
			m_note->setText(error);
			m_note->show();
		}
		updateButtons();
		refresh();
	}, 30000);
}


void BoardCastPanel::updateButtons()
{
	m_start->setEnabled(m_busy == false && (checked().isEmpty() == false || shown().isEmpty() == false));
	m_stop->setEnabled(m_busy == false && m_active.isEmpty() == false);
	m_update->setVisible(m_updateBuild > 0);
	const auto selected = checked();
	for (auto target : {m_power, m_reboot, m_wake})
	{
		if (target)
		{
			target->setEnabled(m_busy == false && selected.isEmpty() == false);
		}
	}
	if (m_selectAll)
	{
		int shown = 0;
		for (const auto& row : std::as_const(m_rows))
		{
			shown += row.widget && matches(row) && row.check->isEnabled() ? 1 : 0;
		}
		const int n = int(selected.size());
		{
			const QSignalBlocker blocker(m_selectAll);
			m_selectAll->setCheckState(n == 0 ? Qt::Unchecked : n >= shown ? Qt::Checked : Qt::PartiallyChecked);
		}
		m_selectAll->setEnabled(shown > 0 || n > 0);
		m_selectAll->setToolTip(n > 0 && n >= shown ? QStringLiteral("Снять выделение") : QStringLiteral("Выбрать все показанные доски"));
		const auto word = n % 10 == 1 && n % 100 != 11 ? QStringLiteral("доска") :
						  n % 10 >= 2 && n % 10 <= 4 && (n % 100 < 12 || n % 100 > 14) ? QStringLiteral("доски") : QStringLiteral("досок");
		m_counter->setText(n == 0 ? QStringLiteral("Отметьте доски") : QStringLiteral("Выбрано: %1 %2").arg(n).arg(word));
	}
	m_update->setEnabled(m_busy == false && checked().isEmpty() == false);
	m_update->setToolTip(QStringLiteral("Поставить на отмеченные доски CaspianScreen %1 с этого ПК, без флешки").arg(m_updateVersion));
	if (m_treeSync == false)
	{
		refreshTree(); // отметки в дереве кабинетов слева
	}
}
