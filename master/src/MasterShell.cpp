// SPDX-License-Identifier: GPL-2.0-or-later

#include <QApplication>
#include <QButtonGroup>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>

#include "BoardCastDialog.h"
#include "BoardHost.h"
#include "BoardsPage.h"
#include "CommandBar.h"
#include "ComputersPage.h"
#include "MapData.h"
#include "MapTheme.h"
#include "MapWidget.h"
#include "MasterShell.h"
#include "SettingsPage.h"
#include "VeyonMaster.h"


using MapTheme::Icon;


namespace
{

// подсветка раздела переезжает к выбранному пункту
class Sidebar : public QFrame
{
public:
	explicit Sidebar(QButtonGroup* navigation) :
		m_navigation(navigation)
	{
		connect(navigation, &QButtonGroup::buttonToggled, this, [this]() { update(); });
	}

protected:
	void paintEvent(QPaintEvent* event) override
	{
		QFrame::paintEvent(event);
		const auto button = m_navigation->checkedButton();
		if (button == nullptr)
		{
			return;
		}

		const double target = button->y();
		m_y = m_y < 0 || MapTheme::motion() == false ? target : m_y + (target - m_y) * 0.28;
		if (qAbs(target - m_y) < 0.5)
		{
			m_y = target;
		}
		else
		{
			QTimer::singleShot(16, this, [this]() { update(); });
		}

		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing);
		p.setPen(MapTheme::SelectedBorder);
		p.setBrush(MapTheme::SelectedBackground);
		const QRectF highlight(button->x() + 0.5, m_y + 0.5, button->width() - 1, button->height() - 1);
		p.drawRoundedRect(highlight, 8, 8);
		p.setPen(Qt::NoPen);
		p.setBrush(MapTheme::Primary);
		p.drawRoundedRect(QRectF(highlight.left() + 1, highlight.top() + 6, 3, highlight.height() - 12), 1.5, 1.5);
	}

private:
	QButtonGroup* m_navigation;
	double m_y = -1;
};


QPixmap logoTile(int side)
{
	auto pixmap = QPixmap(QStringLiteral(":/brand/logo.png"))
		.scaled(side * 2, side * 2, Qt::KeepAspectRatio, Qt::SmoothTransformation);
	pixmap.setDevicePixelRatio(2);
	return pixmap;
}


// окно «Управление» одним ПК (плагин remoteaccess) получает ту же панель команд, что «Компьютеры»;
// плагин отдаёт свой ПК через свойство окна
class RemoteBarInstaller : public QObject
{
public:
	RemoteBarInstaller(MapData& data, QObject* parent) : QObject(parent), m_data(data) {}

	bool eventFilter(QObject* object, QEvent* event) override
	{
		if (event->type() != QEvent::Show || object->objectName() != QLatin1String("remoteAccessWindow") ||
			object->property("hasCommandBar").toBool())
		{
			return false;
		}
		const auto window = qobject_cast<QWidget*>(object);
		const auto layout = window ? qobject_cast<QVBoxLayout*>(window->layout()) : nullptr;
		const auto computer = object->property("computerControlInterface").value<ComputerControlInterface::Pointer>();
		if (layout == nullptr || computer.isNull())
		{
			return false;
		}
		object->setProperty("hasCommandBar", true);

		const auto target = [computer]() { return ComputerControlInterfaceList{computer}; };
		auto bar = new CommandBar(m_data, {
			target, target,
			[this, computer](const Feature& item) { CommandBar::runOn(m_data.master(), item, {computer}); },
			{}, {}, [](int) { return QString(); }, false});
		bar->setSingleComputer(computer, QStringLiteral("Команды для этого ПК"));
		// под панелью окна; высота учитывается и при последующем подгоне размера окна
		layout->insertWidget(1, bar);
		const auto height = bar->sizeHint().height();
		object->setProperty("extraBarHeight", height);
		if (window->isMaximized() == false && window->isFullScreen() == false)
		{
			window->resize(window->width(), window->height() + height);
		}
		auto timer = new QTimer(bar);
		connect(timer, &QTimer::timeout, bar, [bar]() { bar->refresh(); });
		timer->start(1000);
		return false;
	}

private:
	MapData& m_data;
};

}


MasterShell::MasterShell(VeyonMaster& master, ComputerMonitoringWidget* view, QWidget* content, QWidget* controls,
						 MapData* data, QWidget* parent) :
	QWidget(parent),
	m_master(master),
	m_data(data ? data : new MapData(master)),
	m_map(nullptr),
	m_computers(nullptr),
	m_settings(nullptr),
	m_boards(nullptr),
	m_pages(new QStackedWidget),
	m_navigation(new QButtonGroup(this))
{
	m_data->setParent(this);
	qApp->installEventFilter(new RemoteBarInstaller(*m_data, this));
	m_pages->setObjectName(QStringLiteral("pages"));
	m_map = new MapWidget(*m_data, master.userConfig());
	m_computers = new ComputersPage(*m_data, view, content, controls);

	auto shellFont = font();
	shellFont.setFamilies({QStringLiteral("Inter"), QStringLiteral("Segoe UI")});

	auto layout = new QHBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(0);

	auto sidebar = createSidebar();
	m_sidebar = sidebar;
	m_settings = new SettingsPage(*m_data, *m_map, controls);
	// версия только для показа: вместо управления устройствами — список досок для трансляции
	if (BoardHost::castOnly())
	{
		m_android = new BoardCastPanel({}, true, nullptr, m_data); // доски по кабинетам, как «Компьютеры»
	}
	else
	{
		m_android = m_boards = new BoardsPage;
	}
	layout->addWidget(sidebar);
	auto viewport = new QScrollArea;
	viewport->setFrameShape(QFrame::NoFrame);
	viewport->setWidgetResizable(true);
	viewport->setWidget(m_pages);
	viewport->setFocusPolicy(Qt::NoFocus);
	layout->addWidget(viewport, 1);

	m_pages->addWidget(m_map);
	m_pages->addWidget(m_computers);
	m_pages->addWidget(m_settings);
	m_pages->addWidget(m_android);

	for (QWidget* widget : {static_cast<QWidget*>(m_map), static_cast<QWidget*>(m_computers), static_cast<QWidget*>(m_settings),
						   m_android, sidebar})
	{
		widget->setFont(shellFont);
		widget->setPalette(MapTheme::palette());
		widget->setStyleSheet(MapTheme::styleSheet());
	}

	// кабинет и редакторы тоже появляются плавно
	connect(m_map, &QStackedWidget::currentChanged, this, [this]() { MapTheme::reveal(m_map->currentWidget()); });

	showSection(MapSection);
}



QWidget* MasterShell::createSidebar()
{
	auto sidebar = new Sidebar(m_navigation);
	sidebar->setObjectName(QStringLiteral("sidebar"));
	sidebar->setFixedWidth(256);

	auto layout = new QVBoxLayout(sidebar);
	layout->setContentsMargins(14, 24, 14, 18);
	layout->setSpacing(6);

	auto brand = new QHBoxLayout;
	brand->setSpacing(8);
	auto logo = new QLabel;
	logo->setPixmap(logoTile(46));
	brand->addWidget(logo, 0, Qt::AlignTop);
	auto names = new QVBoxLayout;
	names->setSpacing(2);
	auto appName = new QLabel(QStringLiteral("Veyon CCU"));
	appName->setObjectName(QStringLiteral("appName"));
	auto college = new QLabel(QStringLiteral("Колледж Каспийского университета"));
	college->setObjectName(QStringLiteral("college"));
	college->setWordWrap(true);
	names->addWidget(appName);
	names->addWidget(college);
	brand->addLayout(names, 1);
	layout->addLayout(brand);
	layout->addSpacing(24);

	const std::tuple<Section, Icon, QString> items[] = {
		{MapSection, Icon::Monitor, QStringLiteral("Карта кабинетов")},
		{ComputersSection, Icon::Monitor, QStringLiteral("Компьютеры")},
		{BoardsSection, BoardHost::castOnly() ? Icon::Cast : Icon::Grid,
		 BoardHost::castOnly() ? QStringLiteral("Интерактивные панели") : QStringLiteral("Android-устройства")},
		{SettingsSection, Icon::Gear, QStringLiteral("Настройки")}};

	for (const auto& [section, icon, title] : items)
	{
		auto item = new QPushButton(QStringLiteral("   ") + title);
		item->setAccessibleName(title);
		item->setObjectName(QStringLiteral("nav%1").arg(int(section)));
		item->setCheckable(true);
		item->setCursor(Qt::PointingHandCursor);
		item->setIconSize({22, 22});
		QIcon picture;
		picture.addPixmap(MapTheme::icon(icon).pixmap(48, 48), QIcon::Normal, QIcon::Off);
		picture.addPixmap(MapTheme::icon(icon, MapTheme::PrimaryText).pixmap(48, 48), QIcon::Normal, QIcon::On);
		item->setIcon(picture);
		m_navigation->addButton(item, int(section));
		layout->addWidget(item);
		connect(item, &QPushButton::clicked, this, [this, section = section]() { showSection(section); });
	}

	layout->addStretch();

	auto role = new QFrame;
	role->setObjectName(QStringLiteral("roleCard"));
	role->setToolTip(m_data->isWindowsAdministrator() ? QStringLiteral("Администратор") : QStringLiteral("Преподаватель"));
	auto roleLayout = new QHBoxLayout(role);
	roleLayout->setContentsMargins(16, 14, 16, 14);
	roleLayout->setSpacing(12);
	auto person = new QLabel;
	person->setPixmap(MapTheme::icon(Icon::Person).pixmap(26, 26));
	roleLayout->addWidget(person);
	roleLayout->addWidget(new QLabel(m_data->isWindowsAdministrator() ? QStringLiteral("Администратор")
																	: QStringLiteral("Преподаватель")), 1);
	layout->addWidget(role);

	return sidebar;
}

void MasterShell::resizeEvent(QResizeEvent* event)
{
	QWidget::resizeEvent(event);
	if (m_sidebar)
	{
		const auto compact = event->size().width() < 1180;
		const auto width = compact ? 74 : event->size().width() <= 1360 ? 224 : 256;
		if (m_sidebar->width() != width)
		{
			m_sidebar->setFixedWidth(width);
			m_sidebar->findChild<QLabel*>(QStringLiteral("appName"))->setVisible(!compact);
			m_sidebar->findChild<QLabel*>(QStringLiteral("college"))->setVisible(!compact);
			for (auto button : m_navigation->buttons())
			{
				button->setText(compact ? QString() : QStringLiteral("   ") + button->accessibleName());
				button->setToolTip(button->accessibleName());
			}
			auto role = m_sidebar->findChild<QFrame*>(QStringLiteral("roleCard"));
			for (auto label : role->findChildren<QLabel*>())
				if (!label->text().isEmpty()) label->setVisible(!compact);
			role->layout()->setContentsMargins(compact ? 8 : 16, 14, compact ? 8 : 16, 14);
		}
	}
}


void MasterShell::showSection(Section section)
{
	if (section != MapSection && m_map->leaveEditor() == false)
	{
		m_navigation->button(MapSection)->setChecked(true);
		return;
	}

	// повторное нажатие «Карта кабинетов» возвращает к этажу
	if (section == MapSection && m_pages->currentIndex() == MapSection)
	{
		m_map->showOverview();
	}

	const auto changed = m_pages->currentIndex() != section;
	m_pages->setCurrentIndex(section);
	if (changed)
	{
		MapTheme::reveal(m_pages->currentWidget());
	}
	m_navigation->button(section)->setChecked(true);
	// щелчок по неактивному разделу не переносит фокус, и рамка оставалась на прежнем пункте
	for (auto button : m_navigation->buttons())
	{
		if (button != m_navigation->button(section) && button->hasFocus())
		{
			button->clearFocus();
		}
	}
	m_map->setActive(section == MapSection);
	if (section == ComputersSection)
	{
		m_computers->refresh();
	}
	if (section == SettingsSection)
	{
		m_settings->refresh();
	}
	if (section == BoardsSection && m_boards)
	{
		m_boards->refresh();
	}
}



bool MasterShell::isMapShown() const
{
	return m_pages->currentIndex() == MapSection;
}



ComputerControlInterfaceList MasterShell::mapSelection() const
{
	return m_map->selectedInterfaces();
}



ComputerControlInterfaceList MasterShell::keptComputers() const
{
	return m_data->kept();
}



bool MasterShell::canClose()
{
	return m_map->leaveEditor();
}
