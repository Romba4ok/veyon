// SPDX-License-Identifier: GPL-2.0-or-later

#include <QButtonGroup>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QStackedWidget>
#include <QVBoxLayout>

#include "ComputersPage.h"
#include "MapData.h"
#include "MapTheme.h"
#include "MapWidget.h"
#include "MasterShell.h"
#include "SettingsPage.h"
#include "VeyonMaster.h"


using MapTheme::Icon;


MasterShell::MasterShell(VeyonMaster& master, ComputerMonitoringWidget* view, QWidget* content, QWidget* controls,
						 MapData* data, QWidget* parent) :
	QWidget(parent),
	m_master(master),
	m_data(data ? data : new MapData(master)),
	m_map(nullptr),
	m_computers(nullptr),
	m_settings(nullptr),
	m_pages(new QStackedWidget),
	m_navigation(new QButtonGroup(this))
{
	m_data->setParent(this);
	m_map = new MapWidget(*m_data, master.userConfig());
	m_computers = new ComputersPage(*m_data, view, content, controls);

	auto shellFont = font();
	shellFont.setFamilies({QStringLiteral("Inter"), QStringLiteral("Segoe UI")});

	auto layout = new QHBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(0);

	auto sidebar = createSidebar();
	m_settings = new SettingsPage(*m_data, *m_map, controls);
	layout->addWidget(sidebar);
	layout->addWidget(m_pages, 1);

	m_pages->addWidget(m_map);
	m_pages->addWidget(m_computers);
	m_pages->addWidget(m_settings);

	for (QWidget* widget : {static_cast<QWidget*>(m_map), static_cast<QWidget*>(m_computers), static_cast<QWidget*>(m_settings), sidebar})
	{
		widget->setFont(shellFont);
		widget->setPalette(MapTheme::palette());
		widget->setStyleSheet(MapTheme::styleSheet());
	}

	showSection(MapSection);
}



QWidget* MasterShell::createSidebar()
{
	auto sidebar = new QFrame;
	sidebar->setObjectName(QStringLiteral("sidebar"));
	sidebar->setFixedWidth(290);

	auto layout = new QVBoxLayout(sidebar);
	layout->setContentsMargins(14, 24, 14, 18);
	layout->setSpacing(6);

	auto brand = new QHBoxLayout;
	brand->setSpacing(12);
	auto logo = new QLabel;
	logo->setPixmap(MapTheme::icon(Icon::Monitor, MapTheme::Accent).pixmap(48, 48));
	brand->addWidget(logo, 0, Qt::AlignTop);
	auto names = new QVBoxLayout;
	names->setSpacing(2);
	auto appName = new QLabel(QStringLiteral("Veyon Master"));
	appName->setObjectName(QStringLiteral("appName"));
	auto college = new QLabel(QStringLiteral("Колледж Каспийского\nуниверситета"));
	college->setObjectName(QStringLiteral("college"));
	names->addWidget(appName);
	names->addWidget(college);
	brand->addLayout(names, 1);
	layout->addLayout(brand);
	layout->addSpacing(24);

	const std::tuple<Section, Icon, QString> items[] = {
		{MapSection, Icon::Monitor, QStringLiteral("Карта кабинетов")},
		{ComputersSection, Icon::Monitor, QStringLiteral("Компьютеры")},
		{SettingsSection, Icon::Gear, QStringLiteral("Настройки")}};

	for (const auto& [section, icon, title] : items)
	{
		auto item = new QPushButton(QStringLiteral("   ") + title);
		item->setAccessibleName(title);
		item->setObjectName(QStringLiteral("nav%1").arg(int(section)));
		item->setCheckable(true);
		item->setCursor(Qt::PointingHandCursor);
		item->setIconSize({24, 24});
		QIcon picture;
		picture.addPixmap(MapTheme::icon(icon, MapTheme::Text).pixmap(48, 48), QIcon::Normal, QIcon::Off);
		picture.addPixmap(MapTheme::icon(icon, MapTheme::AccentDark).pixmap(48, 48), QIcon::Normal, QIcon::On);
		item->setIcon(picture);
		m_navigation->addButton(item, int(section));
		layout->addWidget(item);
		connect(item, &QPushButton::clicked, this, [this, section = section]() { showSection(section); });
	}

	layout->addStretch();

	auto role = new QFrame;
	role->setObjectName(QStringLiteral("roleCard"));
	auto roleLayout = new QHBoxLayout(role);
	roleLayout->setContentsMargins(16, 14, 16, 14);
	roleLayout->setSpacing(12);
	auto person = new QLabel;
	person->setPixmap(MapTheme::icon(Icon::Person).pixmap(26, 26));
	roleLayout->addWidget(person);
	roleLayout->addWidget(new QLabel(m_data->isAdministrator() ? QStringLiteral("Администратор")
															   : QStringLiteral("Преподаватель")), 1);
	layout->addWidget(role);

	return sidebar;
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

	m_pages->setCurrentIndex(section);
	m_navigation->button(section)->setChecked(true);
	m_map->setActive(section == MapSection);
	if (section == ComputersSection)
	{
		m_computers->refresh();
	}
	if (section == SettingsSection)
	{
		m_settings->refresh();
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
