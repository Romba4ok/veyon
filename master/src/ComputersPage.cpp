// SPDX-License-Identifier: GPL-2.0-or-later

#include <QCheckBox>
#include <QComboBox>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSlider>
#include <QStackedWidget>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidgetAction>

#include "BoardRegistry.h"
#include "CommandBar.h"
#include "ComputerControlListModel.h"
#include "ComputerItemDelegate.h"
#include "ComputerManager.h"
#include "ComputerMonitoringModel.h"
#include "ComputerMonitoringWidget.h"
#include "ComputersPage.h"
#include "FeatureManager.h"
#include "MapData.h"
#include "MapTheme.h"
#include "VeyonConfiguration.h"
#include "VeyonMaster.h"


using MapTheme::Icon;
using MapTheme::MenuButton;


namespace
{

// высота низа карточки под действия выделенного ПК
constexpr int CardActionsHeight = 34;


// карточка компьютера: монитор, имя, статус; значки активных функций — как в прежней сетке
class CardDelegate : public ComputerItemDelegate
{
public:
	CardDelegate(MapData& data, QObject* parent) :
		ComputerItemDelegate(false, parent),
		m_data(data)
	{
	}

	QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex&) const override
	{
		return {std::max(option.decorationSize.width(), 170) + 24, option.decorationSize.height() + 118};
	}

	void paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override
	{
		const auto controlInterface = index.data(ComputerControlListModel::ControlInterfaceRole).value<ComputerControlInterface::Pointer>();
		if (controlInterface.isNull())
		{
			return;
		}

		const auto uid = controlInterface->computer().networkObjectUid();
		const auto state = m_data.state(uid);
		const auto online = state == ComputerControlInterface::State::Connected;
		const auto selected = option.state.testFlag(QStyle::State_Selected);
		const auto card = QRectF(option.rect).adjusted(4, 5, -4, -5);

		p->save();
		p->setRenderHint(QPainter::Antialiasing);
		p->setRenderHint(QPainter::SmoothPixmapTransform);

		// под курсором карточка приподнимается; выбранная стоит на месте, чтобы не разъехаться с кнопками
		const auto view = qobject_cast<const QAbstractItemView*>(option.widget);
		const auto lift = MapTheme::ease(m_lift[uid], option.state.testFlag(QStyle::State_MouseOver) && selected == false,
										 view ? view->viewport() : nullptr);
		const auto body = card.translated(0, -2 * lift);
		MapTheme::paintShadow(*p, body, 10, 0.7 + lift * 0.5);
		p->setPen(QPen(selected ? MapTheme::Primary : lift > 0 ? MapTheme::BorderStrong : MapTheme::Border, selected ? 1.5 : 1));
		p->setBrush(selected ? MapTheme::SelectedBackground : MapTheme::Surface);
		p->drawRoundedRect(body, 10, 10);

		const auto area = body.adjusted(9, 9, -9, -100);
		const auto image = online ? m_data.screenImage(uid, index.data(Qt::DecorationRole).value<QImage>()) : QImage{};
		const auto size = QSizeF(image.isNull() ? QSizeF(16, 9) : QSizeF(image.size())).scaled(area.size(), Qt::KeepAspectRatio);
		const QRectF screen(area.center() - QPointF(size.width() / 2, size.height() / 2), size);

		QPainterPath clip;
		clip.addRoundedRect(screen, 11, 11);
		p->fillPath(clip, MapTheme::Neutral);
		if (image.isNull() == false)
		{
			p->save();
			p->setClipPath(clip);
			p->drawImage(screen, image);
			p->restore();
		}
		else
		{
			const auto side = std::min(screen.height() * 0.5, 48.0);
			MapTheme::paintIcon(*p, online ? Icon::Monitor : Icon::MonitorOff,
								{screen.center().x() - side / 2, screen.center().y() - side / 2, side, side}, MapTheme::Offline);
		}
		p->setPen(MapTheme::Border);
		p->setBrush(Qt::NoBrush);
		p->drawPath(clip);

		const auto top = body.bottom() - 94;
		p->setFont(MapTheme::headingFont(option.font, 16));
		p->setPen(MapTheme::TextPrimary);
		const QRectF title(body.left() + 14, top, body.width() - 28, 24);
		// «Имя - ПК», не вмещающееся в карточку, обрезалось посередине: тогда важнее имя компьютера
		auto caption = index.data(Qt::DisplayRole).toString();
		if (p->fontMetrics().horizontalAdvance(caption) > title.width())
		{
			caption = controlInterface->computerName();
		}
		p->drawText(title, Qt::AlignLeft | Qt::AlignVCenter,
					p->fontMetrics().elidedText(caption, Qt::ElideRight, int(title.width())));

		auto font = option.font;
		font.setPixelSize(13);
		font.setWeight(QFont::DemiBold);
		p->setFont(font);
		auto status = MapData::stateText(state);
		const auto user = controlInterface->userFullName().isEmpty() ? controlInterface->userLoginName()
																	 : controlInterface->userFullName();
		if (selected && user.isEmpty() == false)
		{
			status += QStringLiteral(" · ") + user;
		}
		status = p->fontMetrics().elidedText(status, Qt::ElideRight, int(body.width() - 52));
		const QRectF pill(body.left() + 12, top + 27, p->fontMetrics().horizontalAdvance(status) + 28, 24);
		p->setPen(Qt::NoPen);
		const auto colors = MapTheme::status(MapData::stateKind(state));
		// на выбранной карточке пилюля белая, иначе сливается с подсветкой
		p->setBrush(selected && online == false ? MapTheme::Surface : colors.back);
		p->drawRoundedRect(pill, 12, 12);
		p->setBrush(colors.dot);
		p->drawEllipse(QPointF(pill.left() + 11, pill.center().y()), 3.5, 3.5);
		p->setPen(colors.text);
		p->drawText(pill.adjusted(19, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, status);

		if (selected)
		{
			const QRectF box(body.right() - 34, body.top() + 12, 24, 24);
			p->setPen(Qt::NoPen);
			p->setBrush(MapTheme::PrimaryPressed);
			p->drawEllipse(box);
			p->setPen(QPen(MapTheme::Surface, 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
			p->drawPolyline(QPolygonF{box.topLeft() + QPointF(6, 12), box.topLeft() + QPointF(10, 16),
									  box.topLeft() + QPointF(18, 8)});
		}

		p->restore();
		drawFeatureIcons(p, screen.topLeft().toPoint(), controlInterface);
	}

private:
	MapData& m_data;
	mutable QHash<QUuid, double> m_lift;
};


QLabel* label(const QString& text, const char* kind = nullptr)
{
	auto widget = new QLabel(text);
	if (kind)
	{
		widget->setProperty("kind", QLatin1String(kind));
	}
	return widget;
}


QPushButton* button(const QString& text, const char* name, Icon icon, const char* kind = nullptr)
{
	auto widget = new QPushButton(text);
	widget->setObjectName(QLatin1String(name));
	widget->setCursor(Qt::PointingHandCursor);
	widget->setIconSize({20, 20});
	widget->setAutoDefault(false);
	if (kind)
	{
		widget->setProperty("kind", QLatin1String(kind));
	}
	MapTheme::setPicture(widget, icon);
	return widget;
}


QFrame* card(QLayout* layout)
{
	auto frame = new QFrame;
	frame->setProperty("kind", QStringLiteral("card"));
	frame->setLayout(layout);
	return frame;
}


}



ComputersPage::ComputersPage(MapData& data, ComputerMonitoringWidget* view, QWidget* content, QWidget* controls,
							 QWidget* parent) :
	QWidget(parent),
	m_data(data),
	m_view(view),
	m_controls(controls),
	m_content(content)
{
	setObjectName(QStringLiteral("computersPage"));
	// пришёл список привязанных досок: записи каталога с их IP или MAC пропадают из сетки ПК
	connect(&BoardRegistry::instance(), &BoardRegistry::changed, this, [this]() { m_view->dataModel()->invalidate(); });
	setAttribute(Qt::WA_StyledBackground);

	m_view->setItemDelegate(new CardDelegate(data, this));
	m_view->setSpacing(6);
	m_view->setMouseTracking(true);
	m_view->viewport()->setAttribute(Qt::WA_Hover);
	m_view->setStyleSheet(QStringLiteral("QListView { background: %1; border: 1px solid %2; border-radius: 12px; padding: 6px; }")
						  .arg(MapTheme::Surface.name(), MapTheme::Border.name()));

	auto rows = new QVBoxLayout(this);
	rows->setContentsMargins(24, 24, 24, 16);
	rows->setSpacing(8);

	rows->addWidget(label(QStringLiteral("Компьютеры"), "title"));
	rows->addSpacing(8);
	m_filterRow = createFilterRow();
	m_bar = new CommandBar(m_data, {
		[this]() { return m_view->selectedComputerControlInterfaces(); },
		[this]() { return m_data.master().filteredComputerControlInterfaces(); },
		[this](const Feature& item) { run(item); },
		[this]() {
			m_view->clearSelection();
			refreshActions();
		},
		[this]() {
			m_view->selectAll();
			refreshActions();
		},
		[this](int shown) {
			return m_data.master().computerControlListModel().rowCount() == 0 ? QStringLiteral("ПК не выбраны") :
				   shown == 0 ? QStringLiteral("Ничего не найдено") : QStringLiteral("Все показанные: %1 ПК").arg(shown);
		},
		true});
	rows->addWidget(m_filterRow);
	rows->addWidget(m_bar);

	m_stack = new QStackedWidget;
	m_empty = createEmptyState();
	m_noResults = createNoResults();
	m_stack->addWidget(m_empty);
	m_stack->addWidget(m_noResults);
	m_stack->addWidget(m_content);
	rows->addWidget(m_stack, 1);
	m_bottom = createBottomBar();
	rows->addWidget(m_bottom);
	createCardActions();

	// скрытая панель инструментов не принимает сочетания клавиш — повторяем их здесь
	const auto features = m_data.master().allFeatures();
	for (const auto& item : features)
	{
		if (item.shortcut().isEmpty() == false)
		{
			auto shortcut = new QShortcut(item.shortcut(), this);
			connect(shortcut, &QShortcut::activated, this, [this, item]() { run(item); });
		}
	}

	const auto update = [this]() { refreshActions(); };
	connect(m_view->selectionModel(), &QItemSelectionModel::selectionChanged, this, update);
	// сброс модели снимает выделение без сигнала selectionChanged
	connect(m_view->model(), &QAbstractItemModel::modelReset, this, update, Qt::QueuedConnection);
	connect(m_view->model(), &QAbstractItemModel::rowsInserted, this, update, Qt::QueuedConnection);
	connect(m_view->model(), &QAbstractItemModel::rowsRemoved, this, update, Qt::QueuedConnection);

	connect(&m_timer, &QTimer::timeout, this, [this]() {
		if (isVisible())
		{
			refresh();
		}
	});
	m_timer.start(1000);

	refresh();
}



template<class T>
T* ComputersPage::control(const char* name) const
{
	auto widget = m_controls->findChild<T*>(QLatin1String(name));
	Q_ASSERT(widget);
	return widget;
}



Feature ComputersPage::feature(const char* name) const
{
	// features() не содержит функций, запрещённых в настройках Veyon
	for (const auto& item : m_data.master().features())
	{
		if (item.name() == QLatin1String(name))
		{
			return item;
		}
	}
	return Feature{};
}



void ComputersPage::run(const Feature& item)
{
	if (item.isValid() == false)
	{
		return;
	}

	if (m_view->selectedComputerControlInterfaces().isEmpty())
	{
		// как кнопка прежней панели инструментов: все показанные, с учётом общего режима
		m_data.master().runFeature(item);
		if (item.testFlag(Feature::Flag::Mode))
		{
			m_data.master().reloadSubFeatures();
		}
	}
	else
	{
		// как контекстное меню сетки: только выделенные
		m_view->runFeature(item);
	}

	refreshActions();
}



QWidget* ComputersPage::createFilterRow()
{
	auto widget = new QWidget;
	auto row = new QHBoxLayout(widget);
	row->setContentsMargins(0, 0, 0, 0);
	row->setSpacing(8);

	m_roomBox = new MapTheme::ComboBox;
	m_roomBox->setObjectName(QStringLiteral("computersRoom"));
	m_roomBox->setMinimumWidth(200);
	m_roomBox->setPlaceholderText(QStringLiteral("Выберите кабинет"));

	m_search = new QLineEdit;
	m_search->setObjectName(QStringLiteral("computersSearch"));
	m_search->setPlaceholderText(QStringLiteral("Найти ПК"));
	m_search->setToolTip(QStringLiteral("Поиск по имени ПК или пользователя"));
	m_search->setClearButtonEnabled(true);
	m_search->addAction(MapTheme::icon(Icon::Search), QLineEdit::LeadingPosition);

	m_filterButton = new MenuButton(QStringLiteral("Фильтры"));
	m_filterButton->setObjectName(QStringLiteral("computersFilters"));
	m_filterButton->setCursor(Qt::PointingHandCursor);
	m_filterButton->setIconSize({20, 20});
	MapTheme::setPicture(m_filterButton, Icon::Filter);
	auto filterMenu = new QMenu(m_filterButton);
	filterMenu->setObjectName(QStringLiteral("filtersMenu"));
	m_filterButton->setMenu(filterMenu);

	auto size = new MenuButton;
	size->setObjectName(QStringLiteral("thumbnailSize"));
	size->setAccessibleName(QStringLiteral("Размер миниатюр"));
	size->setToolTip(size->accessibleName());
	size->setCursor(Qt::PointingHandCursor);
	size->setIconSize({20, 20});
	MapTheme::setPicture(size, Icon::Grid);
	auto sizeMenu = new QMenu(size);
	sizeMenu->setObjectName(QStringLiteral("sizeMenu"));
	fillSizeMenu(sizeMenu);
	size->setMenu(sizeMenu);

	row->addWidget(m_roomBox);
	row->addWidget(m_search, 1);
	row->addWidget(m_filterButton);
	row->addWidget(size);

	connect(m_roomBox, &QComboBox::activated, this, [this](int index) {
		const auto location = m_roomBox->itemData(index).toUuid();
		if (location.isNull())
		{
			// прежняя панель «Места и компьютеры»: выбор отдельных ПК и нескольких кабинетов
			control<QToolButton>("computerSelectPanelButton")->toggle();
		}
		else
		{
			m_data.selectLocation(location);
		}
		m_roomItems.clear();
		refresh();
	});

	connect(m_search, &QLineEdit::textChanged, control<QLineEdit>("filterLineEdit"), &QLineEdit::setText);

	// первые два фильтра — те же кнопки, что переключаются в «Настройках»
	const auto add = [this, filterMenu](const QString& text, const char* name, Icon icon) {
		auto action = filterMenu->addAction(MapTheme::menuIcon(icon), text);
		action->setObjectName(QLatin1String(name));
		action->setCheckable(true);
		m_filters.append(action);
		return action;
	};
	auto powered = add(QStringLiteral("Только включённые ПК"), "filterPoweredOn", Icon::MonitorCheck);
	auto users = add(QStringLiteral("Только ПК с вошедшими пользователями"), "filterWithUsers", Icon::MonitorUser);
	filterMenu->addSeparator();
	auto offline = add(QStringLiteral("Только не в сети"), "filterOffline", Icon::MonitorSlash);
	filterMenu->addSeparator();
	filterMenu->addAction(MapTheme::menuIcon(Icon::Refresh), QStringLiteral("Сбросить фильтры"), this, [this]() {
		for (auto action : std::as_const(m_filters))
		{
			action->setChecked(false);
		}
	})->setObjectName(QStringLiteral("filterReset"));

	const auto showCount = [this]() {
		const auto count = std::count_if(m_filters.constBegin(), m_filters.constEnd(),
										 [](const QAction* action) { return action->isChecked(); });
		m_filterButton->setText(QStringLiteral("  Фильтры%1      ").arg(count ? QStringLiteral(" · %1").arg(count) : QString()));
	};

	const std::pair<QAction*, const char*> mirrored[] = {{powered, "filterPoweredOnComputersButton"},
														 {users, "filterComputersWithLoggedOnUsersButton"}};
	for (const auto& [action, name] : mirrored)
	{
		auto target = control<QToolButton>(name);
		action->setChecked(target->isChecked());
		connect(action, &QAction::toggled, target, &QAbstractButton::setChecked);
		connect(target, &QAbstractButton::toggled, action, &QAction::setChecked);
		connect(action, &QAction::toggled, this, [offline, showCount](bool on) {
			if (on)
			{
				offline->setChecked(false);
			}
			showCount();
		});
	}
	connect(offline, &QAction::toggled, this, [this, powered, users, showCount](bool on) {
		if (on)
		{
			powered->setChecked(false);
			users->setChecked(false);
		}
		m_view->dataModel()->setFilterNotConnected(on);
		showCount();
	});
	m_search->setText(control<QLineEdit>("filterLineEdit")->text());
	showCount();

	return widget;
}



void ComputersPage::resetFilters()
{
	m_search->clear();
	for (auto action : std::as_const(m_filters))
	{
		action->setChecked(false);
	}
	refresh();
}



void ComputersPage::fillSizeMenu(QMenu* menu)
{
	auto original = control<QSlider>("gridSizeSlider");

	auto slider = new QSlider(Qt::Horizontal);
	slider->setObjectName(QStringLiteral("sizeSlider"));
	slider->setAccessibleName(QStringLiteral("Размер миниатюр"));
	slider->setRange(MinimumCardSize, MaximumCardSize);
	slider->setSingleStep(10);
	slider->setMinimumWidth(260);
	slider->setValue(original->value());
	auto sliderAction = new QWidgetAction(menu);
	sliderAction->setDefaultWidget(slider);
	menu->addAction(sliderAction);
	connect(slider, &QSlider::valueChanged, original, &QSlider::setValue);
	connect(original, &QSlider::valueChanged, slider, [slider](int value) {
		const QSignalBlocker blocker(slider);
		slider->setValue(value);
	});

	const auto mirror = [this, menu](const QString& text, const char* name, Icon icon) {
		auto target = control<QToolButton>(name);
		auto action = menu->addAction(MapTheme::menuIcon(icon), text);
		action->setCheckable(true);
		action->setChecked(target->isChecked());
		connect(action, &QAction::toggled, target, &QAbstractButton::setChecked);
		connect(target, &QAbstractButton::toggled, action, &QAction::setChecked);
	};
	mirror(QStringLiteral("Подбирать автоматически"), "autoAdjustComputerIconSizeButton", Icon::AutoSize);
	auto automatic = control<QToolButton>("autoAdjustComputerIconSizeButton");
	slider->setDisabled(automatic->isChecked());
	connect(automatic, &QAbstractButton::toggled, slider, &QWidget::setDisabled);
	mirror(QStringLiteral("Своя расстановка карточек"), "useCustomComputerPositionsButton", Icon::Grid);
	menu->addAction(MapTheme::menuIcon(Icon::Align), QStringLiteral("Выровнять по сетке"), this, [this]() {
		control<QToolButton>("alignComputersButton")->click();
	});
	// «Загрузить» и «Сохранить расстановку» из прежнего меню
	if (auto positions = control<QToolButton>("useCustomComputerPositionsButton")->menu())
	{
		menu->addSeparator();
		const auto actions = positions->actions();
		for (int i = 0; i < actions.size(); ++i)
		{
			actions[i]->setIcon(MapTheme::menuIcon(i == 0 ? Icon::Folder : Icon::Download));
		}
		menu->addActions(actions);
	}
}



// пустое состояние: значок в круге, заголовок, пояснение и одна кнопка
static QFrame* messagePage(const char* name, Icon icon, const QString& title, const QString& text, QPushButton* action)
{
	auto page = new QFrame;
	page->setObjectName(QLatin1String(name));
	auto layout = new QVBoxLayout(page);
	layout->setSpacing(16);

	QPixmap picture(112, 112);
	picture.fill(Qt::transparent);
	{
		QPainter painter(&picture);
		painter.setRenderHint(QPainter::Antialiasing);
		painter.setPen(Qt::NoPen);
		painter.setBrush(MapTheme::PrimaryLight);
		painter.drawRoundedRect(picture.rect(), 34, 34);
		MapTheme::paintIcon(painter, icon, {28, 28, 56, 56}, MapTheme::PrimaryText);
	}
	auto image = new QLabel;
	image->setPixmap(picture);

	action->setProperty("kind", QStringLiteral("primary"));
	action->setCursor(Qt::PointingHandCursor);
	action->setMinimumWidth(240);

	layout->addStretch();
	layout->addWidget(image, 0, Qt::AlignHCenter);
	layout->addWidget(label(title, "heading"), 0, Qt::AlignHCenter);
	layout->addWidget(label(text, "muted"), 0, Qt::AlignHCenter);
	layout->addSpacing(8);
	layout->addWidget(action, 0, Qt::AlignHCenter);
	layout->addStretch();
	return page;
}



QWidget* ComputersPage::createEmptyState()
{
	auto choose = new QPushButton(QStringLiteral("Выбрать кабинет"));
	choose->setObjectName(QStringLiteral("chooseRoom"));
	auto menu = new QMenu(choose);
	menu->setObjectName(QStringLiteral("roomMenu"));

	// список кабинетов скрыт вместе со строкой фильтров, поэтому кнопка показывает свой
	connect(choose, &QPushButton::clicked, this, [this, choose, menu]() {
		menu->clear();
		const auto locations = m_data.locations();
		for (const auto& location : locations)
		{
			menu->addAction(location.name, this, [this, uid = location.uid]() {
				m_data.selectLocation(uid);
				m_roomItems.clear();
				refresh();
			});
		}
		if (locations.isEmpty())
		{
			menu->addAction(QStringLiteral("Кабинеты ещё не настроены"))->setEnabled(false);
		}
		menu->addSeparator();
		menu->addAction(QStringLiteral("Выбрать ПК вручную…"), this, [this]() {
			control<QToolButton>("computerSelectPanelButton")->toggle();
			m_roomItems.clear();
			refresh();
		});
		menu->popup(choose->mapToGlobal(QPoint(0, choose->height() + 4)));
	});

	return messagePage("emptyState", Icon::Monitor, QStringLiteral("Выберите кабинет"),
					   QStringLiteral("Здесь появятся экраны компьютеров."), choose);
}



QWidget* ComputersPage::createNoResults()
{
	auto reset = new QPushButton(QStringLiteral("Сбросить поиск и фильтры"));
	reset->setObjectName(QStringLiteral("resetFilters"));
	connect(reset, &QPushButton::clicked, this, &ComputersPage::resetFilters);

	return messagePage("noResults", Icon::Search, QStringLiteral("Ничего не найдено"),
					   QStringLiteral("Под поиск и фильтры не подходит ни один компьютер."), reset);
}



void ComputersPage::createCardActions()
{
	m_cardActions = new QWidget(m_view->viewport());
	m_cardActions->setObjectName(QStringLiteral("cardActions"));
	// компактные: по высоте укладываются в низ карточки
	m_cardActions->setStyleSheet(QStringLiteral("QPushButton { font-size: 13px; padding: 5px 2px; min-height: 20px; border-radius: 8px; }"
												"QPushButton:focus { padding: 4px 1px; }"));
	auto row = new QHBoxLayout(m_cardActions);
	row->setContentsMargins(0, 0, 0, 0);
	row->setSpacing(4);

	m_viewButton = button(QStringLiteral("Просмотр"), "viewScreen", Icon::Monitor, "primary");
	m_controlButton = button(QStringLiteral("Управление"), "control", Icon::Cursor);
	for (auto item : {m_viewButton, m_controlButton})
	{
		item->setIconSize({18, 18});
		row->addWidget(item);
	}
	m_viewButton->setAccessibleName(QStringLiteral("Просмотр экрана"));
	m_controlButton->setAccessibleName(QStringLiteral("Управление"));
	m_viewButton->setToolTip(m_viewButton->accessibleName());
	m_controlButton->setToolTip(m_controlButton->accessibleName());
	m_cardActions->hide();

	connect(m_viewButton, &QPushButton::clicked, this, [this]() { run(feature("RemoteView")); });
	connect(m_controlButton, &QPushButton::clicked, this, [this]() { run(feature("RemoteControl")); });

	// карточки переезжают при прокрутке, смене размера и обновлении модели — всё это заканчивается перерисовкой
	m_view->viewport()->installEventFilter(this);
}



bool ComputersPage::eventFilter(QObject* object, QEvent* event)
{
	if (object == m_view->viewport() && event->type() == QEvent::Paint)
	{
		QMetaObject::invokeMethod(this, &ComputersPage::placeCardActions, Qt::QueuedConnection);
	}
	return QWidget::eventFilter(object, event);
}



void ComputersPage::placeCardActions()
{
	const auto selected = m_view->selectionModel()->selectedIndexes();
	if (selected.size() != 1)
	{
		m_cardActions->hide();
		return;
	}

	const auto card = m_view->visualRect(selected.first());
	const QRect area(card.left() + 9, card.bottom() - CardActionsHeight - 10, card.width() - 18, CardActionsHeight);

	// на узкой карточке остаются одни подписи, значки не помещаются
	const auto wide = area.width() >= 230;
	m_viewButton->setIcon(wide ? MapTheme::icon(Icon::Monitor, MapTheme::TextPrimary) : QIcon());
	m_controlButton->setIcon(wide ? MapTheme::icon(Icon::Cursor) : QIcon());
	m_viewButton->setText(wide ? QStringLiteral("  Просмотр") : QStringLiteral("Просмотр"));
	m_controlButton->setText(wide ? QStringLiteral("  Управление") : QStringLiteral("Управление"));

	m_cardActions->setGeometry(area);
	m_cardActions->show();
}



QWidget* ComputersPage::createBottomBar()
{
	auto row = new QHBoxLayout;
	row->setContentsMargins(16, 8, 16, 8);
	row->setSpacing(8);

	// без выделения — со всех показанных, как прочие команды
	m_screenshotButton = button(QStringLiteral("Сделать снимок"), "screenshot", Icon::Camera);
	m_screenshotButton->setToolTip(QStringLiteral("Снимок выделенных ПК, а без выделения — всех показанных"));
	connect(m_screenshotButton, &QPushButton::clicked, this, [this]() { run(feature("Screenshot")); });
	row->addWidget(m_screenshotButton);

	const std::tuple<QString, const char*, const char*, Icon> panels[] = {
		{QStringLiteral("Снимки экрана"), "screenshotsPanel", "screenshotManagementPanelButton", Icon::Image},
		{QStringLiteral("Слайд-шоу"), "slideshowPanel", "slideshowPanelButton", Icon::Play},
		{QStringLiteral("Акцент"), "spotlightPanel", "spotlightPanelButton", Icon::Eye}};

	for (const auto& [text, name, target, icon] : panels)
	{
		auto original = control<QToolButton>(target);
		auto item = button(text, name, icon);
		item->setCheckable(true);
		item->setChecked(original->isChecked());
		row->addWidget(item);
		connect(item, &QPushButton::toggled, original, &QAbstractButton::setChecked);
		connect(original, &QAbstractButton::toggled, item, &QPushButton::setChecked);
		connect(original, &QAbstractButton::toggled, this, [this]() { refresh(); });
	}
	row->addStretch();

	return card(row);
}



void ComputersPage::refreshRooms()
{
	const auto locations = m_data.locations();

	QSet<QUuid> checked;
	const auto computers = m_data.master().computerManager().selectedComputers(QModelIndex());
	for (const auto& computer : computers)
	{
		checked.insert(computer.networkObjectUid());
	}

	QUuid current;
	QStringList items;
	for (const auto& location : locations)
	{
		QSet<QUuid> members;
		for (const auto& computer : location.computers)
		{
			members.insert(computer.networkObjectUid());
		}
		if (members.isEmpty() == false && members == checked)
		{
			current = location.uid;
		}
		items.append(location.uid.toString() + location.name);
	}
	const auto panelOpen = control<QToolButton>("computerSelectPanelButton")->isChecked();
	items.append(current.toString() + QString::number(checked.size()) + QString::number(panelOpen));

	// список не перестраивается без изменений, иначе закрывался бы открытый выпадающий список
	if (items == m_roomItems)
	{
		return;
	}
	m_roomItems = items;

	const QSignalBlocker blocker(m_roomBox);
	m_roomBox->clear();
	for (const auto& item : locations)
	{
		m_roomBox->addItem(MapTheme::icon(Icon::Monitor, MapTheme::Primary), item.name, item.uid);
	}
	m_roomBox->insertSeparator(m_roomBox->count());
	m_roomBox->addItem(MapTheme::menuIcon(Icon::Gear), panelOpen ? QStringLiteral("Скрыть список ПК") : QStringLiteral("Выбрать ПК вручную…"), QUuid());
	if (current.isNull() == false)
	{
		m_roomBox->setCurrentIndex(m_roomBox->findData(current));
		m_roomBox->setPlaceholderText(QStringLiteral("Выберите кабинет"));
	}
	else
	{
		m_roomBox->setPlaceholderText(checked.isEmpty() ? QStringLiteral("Выберите кабинет")
														: QStringLiteral("Выбранные ПК (%1)").arg(checked.size()));
		m_roomBox->setCurrentIndex(-1);
	}
}



void ComputersPage::refresh()
{
	refreshRooms();
	refreshActions();
	m_view->viewport()->update();
}



void ComputersPage::refreshActions()
{
	const auto hasComputers = m_data.master().computerControlListModel().rowCount() > 0;
	const auto panelOpen = control<QToolButton>("computerSelectPanelButton")->isChecked() ||
						   control<QToolButton>("screenshotManagementPanelButton")->isChecked();
	const auto selected = m_view->selectedComputerControlInterfaces();
	const auto shown = m_data.master().filteredComputerControlInterfaces();

	const auto noRoom = hasComputers == false && panelOpen == false;
	m_stack->setCurrentWidget(panelOpen || (hasComputers && shown.isEmpty() == false) ? m_content
							  : noRoom ? m_empty : m_noResults);
	// без кабинета на странице только заголовок и приглашение выбрать
	m_filterRow->setVisible(noRoom == false);
	m_bar->setVisible(noRoom == false);
	m_bottom->setVisible(noRoom == false);
	m_filterButton->setEnabled(hasComputers);
	const auto& target = selected.isEmpty() ? shown : selected;
	const auto online = CommandBar::connectedCount(m_data, target);

	m_bar->refresh();

	const auto singleConnected = selected.size() == 1 && online == 1;
	m_viewButton->setVisible(feature("RemoteView").isValid());
	m_controlButton->setVisible(feature("RemoteControl").isValid());
	m_screenshotButton->setVisible(feature("Screenshot").isValid());
	m_viewButton->setEnabled(singleConnected);
	m_controlButton->setEnabled(singleConnected);
	placeCardActions();
	m_screenshotButton->setEnabled(online > 0);
}
