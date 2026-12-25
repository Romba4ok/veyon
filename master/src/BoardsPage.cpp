// SPDX-License-Identifier: GPL-2.0-or-later

#include <QCheckBox>
#include <QEvent>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSharedPointer>
#include <QStackedWidget>
#include <QStyle>
#include <QVBoxLayout>

#include "BoardCastDialog.h"
#include "BoardConnectDialog.h"
#include "BoardDialogs.h"
#include "BoardShot.h"
#include "BoardWorkspace.h"
#include "BoardsPage.h"
#include "MapTheme.h"

using Icon = MapTheme::Icon;


namespace
{

QLabel* label(const QString& text, const char* kind = nullptr)
{
	auto widget = new QLabel(text);
	if (kind)
	{
		widget->setProperty("kind", QLatin1String(kind));
	}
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

void repolish(QWidget* widget)
{
	widget->style()->unpolish(widget);
	widget->style()->polish(widget);
}

// «1 устройство», «3 устройства», «5 устройств»
QString devices(int count)
{
	const int last = count % 10, tens = count % 100;
	const auto word = last == 1 && tens != 11 ? QStringLiteral("устройство")
					  : last >= 2 && last <= 4 && (tens < 10 || tens >= 20) ? QStringLiteral("устройства")
					  : QStringLiteral("устройств");
	return QStringLiteral("%1 %2").arg(count).arg(word);
}

bool isProblem(const BoardLink::State& state, const Board& board)
{
	return board.isLost() == false && state.kind != QLatin1String("online");
}

}


// ---------- карточка ----------

BoardCard::BoardCard(BoardLink& link, const QString& ip, QWidget* parent) :
	QFrame(parent),
	m_link(link),
	m_ip(ip),
	m_shot(new BoardShot),
	m_select(new MapTheme::CheckBox),
	m_state(label(QString(), "pill")),
	m_group(label(QString(), "pill")),
	m_android(label(QString(), "muted")),
	m_title(label(QString(), "heading")),
	m_address(label(QString(), "muted"))
{
	setProperty("kind", QStringLiteral("card"));
	setObjectName(QStringLiteral("boardCard"));

	auto rows = new QVBoxLayout(this);
	rows->setContentsMargins(10, 10, 10, 12);
	rows->setSpacing(8);

	m_shot->setCompact();
	m_shot->setObjectName(QStringLiteral("boardShot"));
	m_select->setObjectName(QStringLiteral("boardSelect"));
	m_select->setToolTip(QStringLiteral("Выбрать для групповых действий"));
	m_select->setParent(m_shot);
	m_select->move(10, 8);
	rows->addWidget(m_shot);

	auto badges = new QHBoxLayout;
	badges->setSpacing(6);
	m_state->setObjectName(QStringLiteral("boardState"));
	m_group->setObjectName(QStringLiteral("boardGroupPill"));
	m_group->setProperty("tone", QStringLiteral("group"));
	m_android->setObjectName(QStringLiteral("boardAndroid"));
	badges->addWidget(m_state);
	badges->addWidget(m_group);
	badges->addStretch();
	badges->addWidget(m_android);
	rows->addLayout(badges);

	m_title->setObjectName(QStringLiteral("boardTitle"));
	m_title->setTextFormat(Qt::PlainText);
	rows->addWidget(m_title);

	auto footer = new QHBoxLayout;
	m_address->setObjectName(QStringLiteral("boardAddress"));
	footer->addWidget(m_address, 1);
	auto open = new QPushButton;
	open->setObjectName(QStringLiteral("boardOpen"));
	open->setProperty("kind", QStringLiteral("round"));
	open->setCursor(Qt::PointingHandCursor);
	open->setAutoDefault(false);
	open->setToolTip(QStringLiteral("Открыть устройство"));
	open->setAccessibleName(open->toolTip());
	open->setIconSize({16, 16});
	open->setIcon(MapTheme::icon(Icon::ChevronRight, MapTheme::TextPrimary));
	footer->addWidget(open);
	rows->addLayout(footer);

	connect(open, &QPushButton::clicked, this, [this]() { emit openRequested(m_ip); });
	connect(m_select, &QCheckBox::toggled, this, [this](bool on) {
		setProperty("selected", on);
		repolish(this);
		emit selectionChanged(m_ip, on);
	});
}


void BoardCard::refresh(const Board& board)
{
	const auto state = m_link.state(board);
	m_title->setText(m_link.title(board));
	m_address->setText(QStringLiteral("IP: %1").arg(board.ip));
	m_state->setText(BoardLink::stateTitle(state.kind));
	m_state->setProperty("tone", state.kind);
	repolish(m_state);
	const auto group = m_link.group(board);
	m_group->setText(group);
	m_group->setVisible(group.isEmpty() == false);
	m_android->setText(board.android.isEmpty() ? QString() : QStringLiteral("Android %1").arg(board.android));

	m_capture = board.flags.contains(QLatin1Char('c'));
	m_reachable = board.isLost() == false;
	m_shot->setDim(m_reachable == false);
	// причина — на тёмной плитке, как в прежней программе
	m_shot->setPlaceholder(m_reachable == false ? QStringLiteral("Нет связи")
						   : state.kind != QLatin1String("online") && state.detail.isEmpty() == false ? state.detail
						   : (m_capture && board.error.isEmpty()) ? QStringLiteral("Загрузка картинки…")
						   : QStringLiteral("Нет картинки"));
}


bool BoardCard::wantsShot() const
{
	return m_busy == false && m_capture && m_reachable;
}


bool BoardCard::isSelected() const
{
	return m_select->isChecked();
}


void BoardCard::setSelected(bool selected)
{
	m_select->setChecked(selected);
}


void BoardCard::requestShot()
{
	m_busy = true;
	QPointer<BoardCard> self(this);
	m_link.shot(m_ip, 640, [self](const QByteArray& body, const QString& error) {
		if (self.isNull())
		{
			return;
		}
		self->m_busy = false;
		QPixmap picture;
		if (error.isEmpty() && picture.loadFromData(body))
		{
			self->m_shot->setPicture(picture);
		}
	});
}


// ---------- страница ----------

QString BoardsPage::noGroup()
{
	return QStringLiteral("\x01");
}


BoardsPage::BoardsPage(QWidget* parent) :
	QWidget(parent),
	m_pages(new QStackedWidget),
	m_workspace(new BoardWorkspace(m_link)),
	m_search(new QLineEdit),
	m_notice(label(QString(), "success")),
	m_listTitle(label(QString(), "subheading")),
	m_chips(new QHBoxLayout),
	m_bar(new QFrame),
	m_barCount(label(QString(), "subheading")),
	m_stack(new QStackedWidget),
	m_emptyText(label(QString(), "muted")),
	m_scroll(new QScrollArea),
	m_grid(new QWidget),
	m_gridLayout(new QGridLayout)
{
	setObjectName(QStringLiteral("boardsPage"));
	setAttribute(Qt::WA_StyledBackground);

	auto outer = new QVBoxLayout(this);
	outer->setContentsMargins(0, 0, 0, 0);
	outer->addWidget(m_pages);

	auto listPage = new QWidget;
	m_pages->addWidget(listPage);
	m_pages->addWidget(m_workspace);

	auto rows = new QVBoxLayout(listPage);
	rows->setContentsMargins(24, 20, 24, 16);
	rows->setSpacing(12);

	// поиск
	m_search->setObjectName(QStringLiteral("boardsSearch"));
	m_search->setPlaceholderText(QStringLiteral("Найти устройство"));
	m_search->setToolTip(QStringLiteral("Поиск по названию, группе и адресу"));
	m_search->setClearButtonEnabled(true);
	m_search->addAction(MapTheme::icon(Icon::Search), QLineEdit::LeadingPosition);
	rows->addWidget(m_search);

	// заголовок и «Подключить устройство»
	auto head = new QHBoxLayout;
	auto titles = new QVBoxLayout;
	titles->setSpacing(2);
	titles->addWidget(label(QStringLiteral("Устройства"), "title"));
	titles->addWidget(label(QStringLiteral("Управляйте Android-устройствами легко и удобно"), "muted"));
	head->addLayout(titles, 1);
	auto castButton = button(QStringLiteral("Показать мой экран"), "boardsCast", "outline");
	castButton->setIconSize({20, 20});
	MapTheme::setPicture(castButton, Icon::Cast);
	head->addWidget(castButton, 0, Qt::AlignTop);
	connect(castButton, &QPushButton::clicked, this, [this]() { castScreen(); });
	auto connectButton = button(QStringLiteral("Подключить устройство"), "boardsConnect", "primary");
	connectButton->setIconSize({20, 20});
	MapTheme::setPicture(connectButton, Icon::Plus);
	head->addWidget(connectButton, 0, Qt::AlignTop);
	rows->addLayout(head);
	connect(connectButton, &QPushButton::clicked, this, [this]() { connectDevice(); });

	m_notice->setObjectName(QStringLiteral("boardsNotice"));
	m_notice->setWordWrap(true);
	m_notice->hide();
	rows->addWidget(m_notice);
	m_noticeTimer.setSingleShot(true);
	m_noticeTimer.setInterval(8000);
	connect(&m_noticeTimer, &QTimer::timeout, m_notice, &QWidget::hide);

	// четыре счётчика
	auto stats = new QHBoxLayout;
	stats->setSpacing(12);
	const struct { const char* name; const char* text; Icon icon; QColor ink, fill; } cards[] = {
		{"boardsStatTotal", "Всего устройств", Icon::Device, MapTheme::PrimaryPressed, MapTheme::PrimaryLight},
		{"boardsStatOnline", "Онлайн", Icon::Wifi, MapTheme::SuccessText, MapTheme::SuccessLight},
		{"boardsStatOffline", "Офлайн", Icon::MonitorOff, MapTheme::TextSecondary, MapTheme::Neutral},
		{"boardsStatProblem", "Проблемы", Icon::Warning, MapTheme::WarningText, MapTheme::WarningLight}};
	for (int i = 0; i < 4; ++i)
	{
		auto frame = new QFrame;
		frame->setProperty("kind", QStringLiteral("card"));
		auto row = new QHBoxLayout(frame);
		row->setContentsMargins(14, 12, 14, 12);
		row->setSpacing(12);
		auto mark = new QLabel;
		mark->setPixmap(MapTheme::badge(cards[i].icon, cards[i].ink, cards[i].fill));
		row->addWidget(mark);
		auto column = new QVBoxLayout;
		column->setSpacing(0);
		m_stats[i] = label(QStringLiteral("0"), "stat");
		m_stats[i]->setObjectName(QLatin1String(cards[i].name));
		column->addWidget(m_stats[i]);
		column->addWidget(label(QString::fromUtf8(cards[i].text), "muted"));
		row->addLayout(column, 1);
		stats->addWidget(frame, 1);
	}
	rows->addLayout(stats);

	// «Устройства N из M» и группы
	auto filter = new QHBoxLayout;
	filter->setSpacing(8);
	m_listTitle->setObjectName(QStringLiteral("boardsCount"));
	filter->addWidget(m_listTitle);
	filter->addSpacing(8);
	m_chips->setSpacing(6);
	filter->addLayout(m_chips);
	filter->addStretch();
	rows->addLayout(filter);

	// панель групповых действий: видна, пока выбрано хоть одно устройство
	m_bar->setObjectName(QStringLiteral("boardGroupBar"));
	auto bar = new QVBoxLayout(m_bar);
	bar->setContentsMargins(14, 10, 14, 10);
	bar->setSpacing(8);
	auto selection = new QHBoxLayout;
	selection->setSpacing(10);
	m_barCount->setObjectName(QStringLiteral("boardsSelected"));
	auto all = button(QStringLiteral("Выбрать все"), "boardsSelectAll", "link");
	auto none = button(QStringLiteral("Снять выбор"), "boardsSelectNone", "link");
	selection->addWidget(m_barCount);
	selection->addWidget(all);
	selection->addWidget(none);
	selection->addStretch();
	bar->addLayout(selection);
	auto actions = new QHBoxLayout;
	actions->setSpacing(8);
	const struct { const char* name; const char* text; Icon icon; const char* kind; const char* hint; } group[] = {
		{"groupWake", "Разбудить", Icon::Sun, "outline", nullptr},
		{"groupSleep", "Погасить", Icon::Moon, "outline", nullptr},
		{"groupCast", "Показать мой экран", Icon::Cast, "outline", nullptr},
		{"groupUncast", "Вернуть ПК", Icon::Undo, "outline", nullptr},
		{"groupMessage", "Сообщение", Icon::Message, "outline", nullptr},
		{"groupUpdate", "Обновить приложение", Icon::Download, "outline", "Раздача APK с этого ПК будет добавлена следующим этапом."},
		{"groupReboot", "Перезагрузить", Icon::Refresh, "primary", nullptr},
		{"groupPowerOff", "Выключить", Icon::Power, "danger", nullptr}};
	for (const auto& item : group)
	{
		auto action = button(QString::fromUtf8(item.text), item.name, item.kind);
		action->setIconSize({16, 16});
		MapTheme::setPicture(action, item.icon);
		if (item.hint)
		{
			action->setEnabled(false);
			action->setToolTip(QString::fromUtf8(item.hint));
		}
		else
		{
			m_barActions.append(action);
		}
		actions->addWidget(action);
	}
	actions->addStretch();
	bar->addLayout(actions);
	m_bar->hide();
	rows->addWidget(m_bar);

	const auto action = [this](const char* name) { return m_bar->findChild<QPushButton*>(QLatin1String(name)); };
	connect(all, &QPushButton::clicked, this, [this]() {
		for (const auto& ip : std::as_const(m_order))
		{
			m_cards.value(ip)->setSelected(true);
		}
	});
	connect(none, &QPushButton::clicked, this, [this]() {
		for (auto card : std::as_const(m_cards))
		{
			card->setSelected(false);
		}
	});
	connect(action("groupWake"), &QPushButton::clicked, this, [this]() {
		runGroup(QStringLiteral("Разбудить"), {{QStringLiteral("c"), QStringLiteral("wake")}});
	});
	connect(action("groupSleep"), &QPushButton::clicked, this, [this]() {
		runGroup(QStringLiteral("Погасить"), {{QStringLiteral("c"), QStringLiteral("sleep")}});
	});
	connect(action("groupCast"), &QPushButton::clicked, this, [this]() {
		QStringList boards;
		for (const auto& ip : selected())
		{
			Board board;
			if (m_link.find(ip, board))
			{
				boards << board.id;
			}
		}
		castScreen(boards);
	});
	connect(action("groupUncast"), &QPushButton::clicked, this, [this]() {
		runGroup(QStringLiteral("Вернуть ПК"), {{QStringLiteral("c"), QStringLiteral("uncast")}});
	});
	connect(action("groupMessage"), &QPushButton::clicked, this, &BoardsPage::groupMessage);
	connect(action("groupReboot"), &QPushButton::clicked, this, [this]() {
		groupConfirm(QStringLiteral("Перезагрузить"), QStringLiteral("Устройства пропадут из сети примерно на минуту и вернутся сами."),
					 {{QStringLiteral("c"), QStringLiteral("reboot")}}, QStringLiteral("Перезагрузить"));
	});
	connect(action("groupPowerOff"), &QPushButton::clicked, this, [this]() {
		groupConfirm(QStringLiteral("Выключить"), QStringLiteral("Включить их снова можно только кнопкой на самих устройствах."),
					 {{QStringLiteral("c"), QStringLiteral("poweroff")}}, QStringLiteral("Выключить"));
	});

	// пустое состояние
	auto empty = new QWidget;
	auto emptyRows = new QVBoxLayout(empty);
	emptyRows->addStretch();
	auto emptyTitle = label(QStringLiteral("Устройства не найдены"), "heading");
	emptyTitle->setAlignment(Qt::AlignCenter);
	m_emptyText->setAlignment(Qt::AlignCenter);
	m_emptyText->setWordWrap(true);
	m_emptyText->setObjectName(QStringLiteral("boardsEmpty"));
	emptyRows->addWidget(emptyTitle);
	emptyRows->addWidget(m_emptyText);
	emptyRows->addStretch();

	m_gridLayout->setContentsMargins(0, 0, 0, 0);
	m_gridLayout->setSpacing(14);
	auto gridRows = new QVBoxLayout(m_grid);
	gridRows->setContentsMargins(0, 0, 0, 0);
	gridRows->addLayout(m_gridLayout);
	gridRows->addStretch();
	m_scroll->setFrameShape(QFrame::NoFrame);
	m_scroll->setWidgetResizable(true);
	m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	m_scroll->setWidget(m_grid);
	m_scroll->setObjectName(QStringLiteral("boardsScroll"));
	// число колонок зависит от ширины видимой области, а не всей страницы
	m_scroll->viewport()->installEventFilter(this);

	m_stack->addWidget(empty);
	m_stack->addWidget(m_scroll);
	rows->addWidget(m_stack, 1);

	connect(&m_link, &BoardLink::changed, this, [this]() {
		rebuild();
		m_workspace->refresh();
	});
	connect(m_search, &QLineEdit::textChanged, this, &BoardsPage::rebuild);
	connect(m_workspace, &BoardWorkspace::backRequested, this, &BoardsPage::showList);
	connect(m_workspace, &BoardWorkspace::castRequested, this, [this](const QString& board) { castScreen({board}); });

	m_shots.setInterval(3000);
	connect(&m_shots, &QTimer::timeout, this, [this]() {
		if (isVisible() == false || m_pages->currentIndex() != 0)
		{
			return;
		}
		for (auto card : std::as_const(m_cards))
		{
			if (card->wantsShot())
			{
				card->requestShot();
			}
		}
	});
	m_shots.start();

	rebuild();
}


QStringList BoardsPage::selected() const
{
	QStringList result;
	for (const auto& ip : std::as_const(m_order))
	{
		if (m_selected.contains(ip))
		{
			result.append(ip);
		}
	}
	return result;
}


void BoardsPage::castScreen(const QStringList& boards)
{
	MapTheme::Scrim scrim(window());
	BoardCastDialog dialog(boards, window());
	dialog.exec();
}


void BoardsPage::refresh()
{
	rebuild();
	if (m_pages->currentIndex() != 0)
	{
		return;
	}
	for (auto card : std::as_const(m_cards))
	{
		if (card->wantsShot())
		{
			card->requestShot();
		}
	}
}


void BoardsPage::setNotice(const QString& text)
{
	m_notice->setText(text);
	m_notice->show();
	m_noticeTimer.start();
}


void BoardsPage::openWorkspace(const QString& ip)
{
	m_workspace->open(ip);
	m_pages->setCurrentIndex(1);
}


void BoardsPage::showList()
{
	m_workspace->stop();
	m_pages->setCurrentIndex(0);
	refresh();
}


void BoardsPage::rebuildChips(const QList<Board>& boards)
{
	QStringList groups;
	bool ungrouped = false;
	for (const auto& board : boards)
	{
		const auto group = m_link.group(board);
		if (group.isEmpty())
		{
			ungrouped = true;
		}
		else if (groups.contains(group) == false)
		{
			groups.append(group);
		}
	}
	groups.sort(Qt::CaseInsensitive);
	// выбранной группы больше нет — показываем всё
	if (m_group.isEmpty() == false && (m_group == noGroup() ? ungrouped == false : groups.contains(m_group) == false))
	{
		m_group.clear();
	}

	while (auto item = m_chips->takeAt(0))
	{
		delete item->widget();
		delete item;
	}
	// группы не заданы ни у одного устройства — чипы не нужны
	if (groups.isEmpty())
	{
		return;
	}
	const auto add = [this](const QString& text, const QString& value) {
		auto chip = button(text, "boardChip", "chip");
		chip->setCheckable(true);
		chip->setChecked(m_group == value);
		chip->setProperty("group", value);
		connect(chip, &QPushButton::clicked, this, [this, value]() {
			m_group = value;
			rebuild();
		});
		m_chips->addWidget(chip);
	};
	add(QStringLiteral("Все"), QString());
	for (const auto& group : std::as_const(groups))
	{
		add(group, group);
	}
	if (ungrouped)
	{
		add(QStringLiteral("Без группы"), noGroup());
	}
}


void BoardsPage::rebuild()
{
	const auto boards = m_link.boards();
	const auto query = m_search->text().trimmed();
	rebuildChips(boards);

	QStringList order;
	QSet<QString> present;
	int online = 0, offline = 0, problems = 0;
	for (const auto& board : boards)
	{
		present.insert(board.ip);
		if (board.isLost())
		{
			++offline;
		}
		else if (isProblem(m_link.state(board), board))
		{
			++problems;
		}
		else
		{
			++online;
		}

		const auto group = m_link.group(board);
		const auto haystack = m_link.title(board) + QLatin1Char(' ') + group + QLatin1Char(' ') + board.ip;
		const bool inGroup = m_group.isEmpty() || (m_group == noGroup() ? group.isEmpty() : group == m_group);
		if (inGroup && (query.isEmpty() || haystack.contains(query, Qt::CaseInsensitive)))
		{
			order.append(board.ip);
		}
	}

	// исчезнувшие из списка карточки убираем, новые создаём
	for (auto it = m_cards.begin(); it != m_cards.end();)
	{
		if (present.contains(it.key()) == false)
		{
			m_selected.remove(it.key());
			it.value()->deleteLater();
			it = m_cards.erase(it);
		}
		else
		{
			++it;
		}
	}
	for (const auto& board : boards)
	{
		if (m_cards.contains(board.ip) == false)
		{
			auto card = new BoardCard(m_link, board.ip, m_grid);
			connect(card, &BoardCard::openRequested, this, &BoardsPage::openWorkspace);
			connect(card, &BoardCard::selectionChanged, this, [this](const QString& ip, bool on) {
				if (on)
				{
					m_selected.insert(ip);
				}
				else
				{
					m_selected.remove(ip);
				}
				updateSelection();
			});
			m_cards.insert(board.ip, card);
		}
		m_cards[board.ip]->refresh(board);
	}

	if (order != m_order)
	{
		m_order = order;
		m_columns = 0;
	}
	layoutCards();
	updateSelection();

	m_stats[0]->setText(QString::number(boards.size()));
	m_stats[1]->setText(QString::number(online));
	m_stats[2]->setText(QString::number(offline));
	m_stats[3]->setText(QString::number(problems));
	m_listTitle->setText(boards.isEmpty() ? QString() : QStringLiteral("Устройства %1 из %2").arg(order.size()).arg(boards.size()));

	if (boards.isEmpty())
	{
		m_emptyText->setText(m_link.isListening()
							 ? QStringLiteral("Устройства с CaspianScreen в этой сети появляются здесь сами через несколько секунд после включения.")
							 : m_link.listenError());
	}
	else if (order.isEmpty())
	{
		m_emptyText->setText(QStringLiteral("Ничего не найдено. Измените запрос поиска."));
	}
	m_stack->setCurrentIndex(order.isEmpty() ? 0 : 1);
}


void BoardsPage::updateSelection()
{
	const auto count = selected().size();
	m_bar->setVisible(count > 0);
	m_barCount->setText(QStringLiteral("Выбрано: %1").arg(count));
}


void BoardsPage::layoutCards()
{
	const int width = qMax(m_scroll->viewport()->width(), MinimumCard);
	const int columns = qMax(1, (width + m_gridLayout->spacing()) / (MinimumCard + m_gridLayout->spacing()));
	if (columns == m_columns && m_gridLayout->count() == m_order.size())
	{
		return;
	}
	const int previous = m_columns;
	m_columns = columns;

	while (m_gridLayout->count() > 0)
	{
		m_gridLayout->takeAt(0);
	}
	for (auto card : std::as_const(m_cards))
	{
		const bool shown = m_order.contains(card->ip());
		card->setVisible(shown);
		// скрытая карточка не должна оставаться выбранной: действие ушло бы на то, чего не видно
		if (shown == false)
		{
			card->setSelected(false);
		}
	}
	for (int i = 0; i < m_order.size(); ++i)
	{
		m_gridLayout->addWidget(m_cards.value(m_order[i]), i / columns, i % columns, Qt::AlignTop);
	}
	// колонки, которых больше нет, не должны забирать ширину
	for (int c = 0; c < qMax(columns, previous); ++c)
	{
		m_gridLayout->setColumnStretch(c, c < columns ? 1 : 0);
	}
}


void BoardsPage::resizeEvent(QResizeEvent* event)
{
	QWidget::resizeEvent(event);
	layoutCards();
}


bool BoardsPage::eventFilter(QObject* object, QEvent* event)
{
	if (object == m_scroll->viewport() && event->type() == QEvent::Resize)
	{
		layoutCards();
	}
	return QWidget::eventFilter(object, event);
}


void BoardsPage::runGroup(const QString& action, const QVariantMap& command)
{
	const auto ips = selected();
	if (ips.isEmpty() || m_running)
	{
		return;
	}
	m_running = true;

	struct Run
	{
		int pending = 0, ok = 0;
		QStringList failures;
	};
	auto run = QSharedPointer<Run>::create();
	run->pending = ips.size();
	const int total = ips.size();
	QPointer<BoardsPage> self(this);
	for (const auto& ip : ips)
	{
		Board board;
		const auto name = m_link.find(ip, board) ? m_link.title(board) : ip;
		m_link.command(ip, command, [self, run, action, name, total](const QByteArray&, const QString& error) {
			if (error.isEmpty())
			{
				++run->ok;
			}
			else
			{
				run->failures.append(QStringLiteral("%1: %2").arg(name, error));
			}
			if (--run->pending > 0 || self.isNull())
			{
				return;
			}
			self->m_running = false;
			if (run->failures.isEmpty())
			{
				self->setNotice(QStringLiteral("%1: выполнено на %2").arg(action, devices(total)));
				return;
			}
			self->setNotice(QStringLiteral("%1: %2 из %3").arg(action).arg(run->ok).arg(total));
			run->failures.sort();
			BoardDialogs::failures(self->window(), action, run->ok, total, run->failures);
		});
	}
}


void BoardsPage::groupMessage()
{
	const auto count = selected().size();
	if (count == 0)
	{
		return;
	}
	QString text;
	int minutes = 0;
	switch (BoardDialogs::message(window(), count, text, minutes))
	{
	case BoardDialogs::MessageAction::Show:
		runGroup(QStringLiteral("Сообщение"), {{QStringLiteral("c"), QStringLiteral("msg")}, {QStringLiteral("t"), text}, {QStringLiteral("min"), minutes}});
		break;
	case BoardDialogs::MessageAction::Clear:
		runGroup(QStringLiteral("Убрать сообщение"), {{QStringLiteral("c"), QStringLiteral("msgclear")}});
		break;
	case BoardDialogs::MessageAction::Cancel:
		break;
	}
}


void BoardsPage::groupConfirm(const QString& action, const QString& text, const QVariantMap& command, const QString& confirm)
{
	const auto count = selected().size();
	if (count == 0)
	{
		return;
	}
	if (MapTheme::confirmDestructive(window(), QStringLiteral("%1: %2").arg(action, devices(count)), text, confirm))
	{
		runGroup(action, command);
	}
}


void BoardsPage::connectDevice(const QString& ip)
{
	MapTheme::Scrim scrim(window());
	BoardConnectDialog dialog(m_link, ip, window());
	if (dialog.exec() == QDialog::Accepted)
	{
		setNotice(dialog.message());
		// картинка нужна сразу, а не через 3 секунды
		refresh();
	}
}
