// SPDX-License-Identifier: GPL-2.0-or-later

#include <QApplication>
#include <QCheckBox>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include "CommandBar.h"
#include "FeatureManager.h"
#include "MapData.h"
#include "MapTheme.h"
#include "StartFeature.h"
#include "VeyonMaster.h"


using MapTheme::Icon;
using MapTheme::MenuButton;


namespace
{

bool isOn(const ComputerControlInterfaceList& computers, Feature::Uid feature)
{
	const auto& related = VeyonCore::featureManager().relatedFeatures(feature);
	return std::any_of(computers.begin(), computers.end(), [&](const ComputerControlInterface::Pointer& computer) {
		return computer->activeFeatures().contains(feature) ||
			std::any_of(related.begin(), related.end(), [&computer](const Feature& item) {
				return computer->activeFeatures().contains(item.uid());
			});
	});
}


// действия карточки, снимок и «Мониторинг» не входят в списки: первые не дублируются, последняя — в «Инструментах»
struct CommandGroup
{
	QString title;
	const char* name;
	Icon icon;
	QList<QStringList> sections;	// пусто — всё, что не названо в других группах
};


const QList<CommandGroup>& commandGroups()
{
	static const QList<CommandGroup> groups{
		{QStringLiteral("Урок"), "groupLesson", Icon::Monitor,
		 {{QStringLiteral("Demo"), QStringLiteral("ScreenLock"), QStringLiteral("TextMessage")}, {QStringLiteral("LabExam")}}},
		{QStringLiteral("Файлы"), "groupFiles", Icon::Folder,
		 {{QStringLiteral("FileBrowser")}, {QStringLiteral("DistributeFiles")}, {QStringLiteral("FileCollect")}}},
		{QStringLiteral("Программы"), "groupPrograms", Icon::Window,
		 {{QStringLiteral("StartApp"), QStringLiteral("OpenWebsite")}, {QStringLiteral("LabInstall")}}},
		{QStringLiteral("Питание"), "groupPower", Icon::Power,
		 {{QStringLiteral("PowerOn"), QStringLiteral("Reboot")}, {QStringLiteral("PowerDown")}}},
		{QStringLiteral("Сеанс"), "groupSession", Icon::Person,
		 {{QStringLiteral("UserLogin")}, {QStringLiteral("UserLogoff")}}},
		{QStringLiteral("Инструменты"), "groupTools", Icon::Briefcase, {}}};
	return groups;
}


// у неназванных (в том числе своих пресетов) — значок родителя, чтобы в меню не было цветных картинок
QIcon featureIcon(const Feature& item, Icon fallback = Icon::Briefcase)
{
	static const QHash<QString, Icon> icons{
		{QStringLiteral("Demo"), Icon::Monitor}, {QStringLiteral("ScreenLock"), Icon::Lock},
		{QStringLiteral("TextMessage"), Icon::Message}, {QStringLiteral("LabExam"), Icon::Shield},
		{QStringLiteral("DistributeFiles"), Icon::External}, {QStringLiteral("FileCollect"), Icon::Folder},
		{QStringLiteral("FileBrowser"), Icon::Folder},
		{QStringLiteral("StartApp"), Icon::Play}, {QStringLiteral("OpenWebsite"), Icon::Globe},
		{QStringLiteral("LabInstall"), Icon::Download}, {QStringLiteral("LabUpdate"), Icon::Refresh},
		{QStringLiteral("PowerOn"), Icon::Power}, {QStringLiteral("Reboot"), Icon::Rotate},
		{QStringLiteral("PowerDown"), Icon::Power}, {QStringLiteral("UserLogin"), Icon::Person},
		{QStringLiteral("UserLogoff"), Icon::Back}, {QStringLiteral("LabRecord"), Icon::Camera},
		{QStringLiteral("MonitoringMode"), Icon::Eye}, {QStringLiteral("RemoteSettings"), Icon::Gear},
		{QStringLiteral("RoomCleanup"), Icon::Refresh},
		{QStringLiteral("LabBlock"), Icon::Lock},
		{QStringLiteral("FullScreenDemo"), Icon::Fullscreen}, {QStringLiteral("WindowDemo"), Icon::Window},
		{QStringLiteral("ShareUserScreenFullScreen"), Icon::Fullscreen},
		{QStringLiteral("ShareUserScreenWindow"), Icon::Window},
		{QStringLiteral("PowerDownNow"), Icon::Power}, {QStringLiteral("InstallUpdatesAndPowerDown"), Icon::Download},
		{QStringLiteral("PowerDownConfirmed"), Icon::Info}, {QStringLiteral("PowerDownDelayed"), Icon::Rotate},
		{QStringLiteral("InputDevicesLock"), Icon::Keyboard}};

	if (item.name() == QLatin1String("PowerOn"))
		return QIcon(MapTheme::badge(Icon::Power, MapTheme::SuccessText, MapTheme::SuccessLight));
	if (item.name() == QLatin1String("Reboot"))
		return QIcon(MapTheme::badge(Icon::Refresh, MapTheme::InfoText, MapTheme::InfoLight));
	if (item.name() == QLatin1String("PowerDown") || item.name() == QLatin1String("UserLogoff"))
		return QIcon(MapTheme::badge(icons.value(item.name()), MapTheme::Error, MapTheme::ErrorLight));
	if (item.name() == QLatin1String("UserLogin") || item.name() == QLatin1String("LabRecord"))
		return QIcon(MapTheme::badge(icons.value(item.name()), MapTheme::PrimaryPressed, MapTheme::SelectedBackground));

	const auto dangerous = item.name().startsWith(QLatin1String("PowerDown")) || item.name() == QLatin1String("Reboot") ||
						   item.name() == QLatin1String("InstallUpdatesAndPowerDown") || item.name() == QLatin1String("UserLogoff");
	return MapTheme::menuIcon(icons.value(item.name(), fallback), dangerous ? MapTheme::Error : MapTheme::TextSecondary);
}

}



// строка, переносящая то, что не поместилось, на следующую
class FlowRow : public QWidget
{
public:
	void add(QWidget* item)
	{
		item->setParent(this);
		m_items.append(item);
	}

	QSize sizeHint() const override
	{
		return minimumSizeHint();
	}

	QSize minimumSizeHint() const override
	{
		int widest = 0;
		for (auto item : m_items)
		{
			widest = std::max(widest, item->sizeHint().width());
		}
		return {widest, minimumHeight()};
	}

	void reflow()
	{
		constexpr int Spacing = 8;
		int total = 0;
		for (auto item : m_items)
		{
			if (!item->isHidden())
			{
				total += item->sizeHint().width() + Spacing;
			}
		}
		const bool separateSelection = total - Spacing > width();
		QList<QList<QWidget*>> lines{{}};
		int x = 0;
		for (auto item : m_items)
		{
			if (item->isHidden())
			{
				continue;
			}
			const auto itemWidth = item->sizeHint().width();
			const bool afterSelection = separateSelection && lines.size() == 1 &&
										lines.first().size() == 1 && lines.first().first() == m_items.first();
			if (x > 0 && (afterSelection || x + itemWidth > width()))
			{
				lines.append(QList<QWidget*>{});
				x = 0;
			}
			lines.last().append(item);
			x += itemWidth + Spacing;
		}

		int y = 0;
		for (const auto& line : std::as_const(lines))
		{
			int height = 0;
			for (auto item : line)
			{
				height = std::max(height, item->sizeHint().height());
			}
			x = 0;
			for (auto item : line)
			{
				const auto size = item->sizeHint();
				item->setGeometry(x, y + (height - size.height()) / 2, size.width(), size.height());
				x += size.width() + Spacing;
			}
			y += height + Spacing;
		}
		setFixedHeight(std::max(0, y - Spacing));
	}

protected:
	void resizeEvent(QResizeEvent*) override
	{
		reflow();
	}

	bool event(QEvent* event) override
	{
		if (event->type() == QEvent::LayoutRequest)
		{
			reflow();
		}
		return QWidget::event(event);
	}

private:
	QList<QWidget*> m_items;
};



CommandBar::CommandBar(MapData& data, const Source& source) :
	m_data(data),
	m_source(source)
{
	setObjectName(QStringLiteral("commandBar"));
	setProperty("kind", QStringLiteral("card"));

	auto selection = new QWidget;
	auto row = new QHBoxLayout(selection);
	row->setContentsMargins(0, 0, 0, 0);
	row->setSpacing(8);

	// отмечен, пока есть выделение; щелчок снимает его. Выбирает всё только ссылка рядом
	m_selection = new MapTheme::CheckBox;
	// одна отметка и выделяет все показанные ПК, и снимает выделение; чёрточка — выделена часть
	m_selection->setObjectName(QStringLiteral("selectAll"));
	m_counter = new QLabel;
	m_counter->setObjectName(QStringLiteral("counter"));
	m_counter->setMinimumWidth(170);
	auto divider = new QFrame;
	divider->setProperty("kind", QStringLiteral("divider"));
	row->addWidget(m_selection);
	row->addWidget(m_counter);
	row->addWidget(divider);

	m_commands = new FlowRow;
	m_commands->add(selection);

	const auto& groups = commandGroups();
	for (int index = 0; index < groups.size(); ++index)
	{
		const auto& group = groups[index];
		auto item = new MenuButton(group.title + QStringLiteral("      "));
		item->setObjectName(QLatin1String(group.name));
		item->setAccessibleName(group.title);
		item->setCursor(Qt::PointingHandCursor);
		item->setIconSize({20, 20});
		MapTheme::setPicture(item, group.icon);
		auto menu = new QMenu(item);
		menu->setObjectName(QLatin1String(group.name) + QStringLiteral("Menu"));
		menu->setToolTipsVisible(true);
		connect(menu, &QMenu::aboutToShow, this, [this, menu, index]() { fillGroup(menu, index); });
		item->setMenu(menu);
		m_commands->add(item);
		m_groups.append(item);
	}

	m_block = new QPushButton(QStringLiteral("  Блокировка"));
	m_block->setObjectName(QStringLiteral("lessonBlock"));
	m_block->setCursor(Qt::PointingHandCursor);
	m_block->setAutoDefault(false);
	m_block->setIconSize({20, 20});
	m_block->setToolTip(QStringLiteral("Закрыть на уроке сайты и программы"));
	MapTheme::setPicture(m_block, Icon::Lock);
	m_commands->add(m_block);
	connect(m_block, &QPushButton::clicked, this, [this]() {
		const auto selected = m_source.selected();
		const auto computers = m_single ? ComputerControlInterfaceList{m_single} : selected.isEmpty() ? m_source.shown() : selected;
		VeyonCore::featureManager().startFeature(m_data.master(), feature(QStringLiteral("LabBlock")), computers);
	});

	m_cleanup = new QPushButton(QStringLiteral("  Навести порядок"));
	m_cleanup->setObjectName(QStringLiteral("roomCleanup"));
	m_cleanup->setCursor(Qt::PointingHandCursor);
	m_cleanup->setAutoDefault(false);
	m_cleanup->setIconSize({20, 20});
	m_cleanup->setToolTip(QStringLiteral("После пары: закрыть программы, выйти из аккаунтов, вернуть обои"));
	MapTheme::setPicture(m_cleanup, Icon::Refresh);
	m_commands->add(m_cleanup);
	// как остальные команды панели: выделенные, а без выделения — все показанные; окно перечисляет их
	connect(m_cleanup, &QPushButton::clicked, this, [this]() {
		const auto selected = m_source.selected();
		const auto computers = m_single ? ComputerControlInterfaceList{m_single} : selected.isEmpty() ? m_source.shown() : selected;
		VeyonCore::featureManager().startFeature(m_data.master(), feature(QStringLiteral("RoomCleanup")), computers);
	});

	m_panel = new QPushButton(QStringLiteral("  Панель управления"));
	m_panel->setObjectName(QStringLiteral("controlPanel"));
	m_panel->setCursor(Qt::PointingHandCursor);
	m_panel->setAutoDefault(false);
	m_panel->setIconSize({20, 20});
	m_panel->setToolTip(QStringLiteral("Настройки Windows на выбранных компьютерах"));
	MapTheme::setPicture(m_panel, Icon::Gear);
	m_commands->add(m_panel);
	// только выделенные: показанные без выбора панель не берёт, а спрашивает сама
	connect(m_panel, &QPushButton::clicked, this, [this]() {
		const auto computers = m_single ? ComputerControlInterfaceList{m_single} : m_source.selected();
		VeyonCore::featureManager().startFeature(m_data.master(), feature(QStringLiteral("RemoteSettings")), computers);
	});

	// администратору (и преподавателю с его правами): только на выделенных, без выделения спрашиваем
	const auto addAdminCommand = [this](QPushButton*& target, const QString& caption, const char* name, const QString& tip, Icon icon,
										const QString& featureName) {
		target = new QPushButton(QStringLiteral("  ") + caption);
		target->setObjectName(QString::fromLatin1(name));
		target->setCursor(Qt::PointingHandCursor);
		target->setAutoDefault(false);
		target->setIconSize({20, 20});
		target->setToolTip(tip);
		MapTheme::setPicture(target, icon);
		m_commands->add(target);
		connect(target, &QPushButton::clicked, this, [this, featureName, caption]() {
			const auto computers = m_single ? ComputerControlInterfaceList{m_single} : m_source.selected();
			if (computers.isEmpty())
			{
				QMessageBox::information(this, caption, QStringLiteral("Сначала отметьте компьютеры."));
				return;
			}
			VeyonCore::featureManager().startFeature(m_data.master(), feature(featureName), computers);
		});
	};
	addAdminCommand(m_update, QStringLiteral("Обновить Veyon"), "updateVeyon",
					QStringLiteral("Обновить Veyon на выбранных компьютерах"), Icon::Refresh, QStringLiteral("LabUpdate"));
	addAdminCommand(m_console, QStringLiteral("Командная строка"), "openConsole",
					QStringLiteral("Командная строка на выбранных компьютерах"), Icon::Window, QStringLiteral("LabConsole"));

	connect(m_selection, &QCheckBox::clicked, this, [this]() {
		if (m_source.selectAll && m_source.selected().size() < m_source.shown().size())
		{
			m_source.selectAll();
		}
		else
		{
			m_source.clearSelection();
		}
		// щелчок сам переключил отметку — вернуть её к тому, что выделено на самом деле
		refresh();
	});

	auto layout = new QVBoxLayout(this);
	layout->setContentsMargins(16, 8, 16, 8);
	layout->addWidget(m_commands);
}



void CommandBar::addButton(QPushButton* button)
{
	m_commands->add(button);
}



void CommandBar::setSingleComputer(const ComputerControlInterface::Pointer& computer, const QString& caption)
{
	m_single = computer;
	m_singleCaption = caption;
	m_selection->hide();
	refresh();
}



void CommandBar::refresh()
{
	const auto selected = m_source.selected();
	const auto shown = m_source.shown();
	const auto& target = selected.isEmpty() ? shown : selected;
	const auto online = m_single ? int(m_single->state() == ComputerControlInterface::State::Connected)
								 : connectedCount(m_data, target);

	const auto all = shown.isEmpty() == false && selected.size() >= shown.size();
	{
		const QSignalBlocker blocker(m_selection);
		m_selection->setCheckState(selected.isEmpty() ? Qt::Unchecked : all ? Qt::Checked : Qt::PartiallyChecked);
	}
	const auto canSelect = m_source.selectAll && shown.isEmpty() == false;
	m_selection->setEnabled(canSelect || selected.isEmpty() == false);
	m_selection->setAccessibleName(all || canSelect == false ? QStringLiteral("Снять выделение") :
															   QStringLiteral("Выбрать все показанные ПК"));
	m_selection->setToolTip(m_selection->accessibleName());

	const auto n = int(selected.size());
	m_counter->setText(m_single ? m_singleCaption : n == 0 ? m_source.idleText(int(shown.size())) :
					   n % 10 == 1 && n % 100 != 11 ? QStringLiteral("Выбран %1 ПК").arg(n) :
													  QStringLiteral("Выбрано %1 ПК").arg(n));

	m_panel->setVisible(feature(QStringLiteral("RemoteSettings")).isValid());
	m_update->setVisible(m_data.isAdministrator() && feature(QStringLiteral("LabUpdate")).isValid());
	m_console->setVisible(m_data.isAdministrator() && feature(QStringLiteral("LabConsole")).isValid());
	m_update->setEnabled(online > 0);
	m_console->setEnabled(online > 0);
	m_block->setVisible(feature(QStringLiteral("LabBlock")).isValid());
	// когда в сети никого нет, отправлять некому
	m_block->setEnabled(online > 0);
	m_block->setToolTip(online > 0 ? QStringLiteral("Закрыть на уроке сайты и программы")
								   : QStringLiteral("Нет компьютеров в сети"));
	m_cleanup->setVisible(feature(QStringLiteral("RoomCleanup")).isValid());
	m_cleanup->setEnabled(online > 0);
	m_cleanup->setToolTip(online > 0 ? QStringLiteral("После пары: закрыть программы, выйти из аккаунтов, вернуть обои")
									 : QStringLiteral("Нет компьютеров в сети"));

	for (int index = 0; index < m_groups.size(); ++index)
	{
		const auto sections = groupSections(index);
		bool available = false;
		QStringList running;
		for (const auto& section : sections)
		{
			for (const auto& item : section)
			{
				available = available || isAvailable(item, online);
				if (item.displayNameActive().isEmpty() == false && isActive(item))
				{
					running.append(activeTitle(item));
				}
			}
		}

		auto group = m_groups[index];
		group->setVisible(sections.isEmpty() == false);
		group->setEnabled(available && target.isEmpty() == false);
		// точка: в группе идёт режим, внутри есть команда его завершить
		const auto title = commandGroups()[index].title + (running.isEmpty() ? QString() : QStringLiteral(" ●"));
		// пробелы: отступ от значка и место под стрелку
		const auto caption = QStringLiteral("  ") + title + QStringLiteral("      ");
		if (group->text() != caption)
		{
			group->setText(caption);
		}
		group->setToolTip(running.join(QStringLiteral(", ")));
	}
	m_commands->reflow();
}



QString CommandBar::activeTitle(const Feature& feature)
{
	// в переводе Veyon «Stop demo» стало «Оставить демонстрацию», а translations/ правится через Transifex
	return feature.name() == QStringLiteral("Demo") ? QStringLiteral("Остановить демонстрацию") : feature.displayNameActive();
}



QIcon CommandBar::iconForFeature(const Feature& feature)
{
	return featureIcon(feature);
}

int CommandBar::connectedCount(const MapData& data, const ComputerControlInterfaceList& computers)
{
	int count = 0;
	for (const auto& computer : computers)
	{
		count += data.state(computer->computer().networkObjectUid()) == ComputerControlInterface::State::Connected ? 1 : 0;
	}
	return count;
}



void CommandBar::runOn(VeyonMaster& master, const Feature& item, const ComputerControlInterfaceList& computers)
{
	if (item.isValid() == false || computers.isEmpty())
	{
		return;
	}

	const auto mode = item.testFlag(Feature::Flag::Mode);
	const auto alreadyActive = mode && isOn(computers, item.uid());
	if (mode)
	{
		const auto features = master.features();
		for (const auto& other : features)
		{
			if (other.testFlag(Feature::Flag::Mode) && (alreadyActive || other != item))
			{
				VeyonCore::featureManager().stopFeature(master, other, computers);
				const auto subFeatures = master.subFeatures(other.uid());
				for (const auto& sub : subFeatures)
				{
					VeyonCore::featureManager().stopFeature(master, sub, computers);
				}
			}
		}
	}

	if (alreadyActive == false)
	{
		startFeature(master, item, computers);
	}
}



Feature CommandBar::feature(const QString& name) const
{
	// features() не содержит функций, запрещённых в настройках Veyon
	for (const auto& item : m_data.master().features())
	{
		if (item.name() == name)
		{
			return item;
		}
	}
	return Feature{};
}



bool CommandBar::isActive(const Feature& item) const
{
	// показ видеопотоком (caspian-host) ученики не сообщают как «Демонстрацию»: о нём знает demo.dll на этом ПК
	if (item.name() == QLatin1String("Demo") && qApp->property("labCastActive").toBool())
	{
		return true;
	}
	const auto selected = m_source.selected();
	if (selected.isEmpty() == false || m_source.followsMasterMode == false)
	{
		return isOn(selected.isEmpty() ? m_source.shown() : selected, item.uid());
	}

	const auto mode = m_data.master().currentMode();
	if (mode == item.uid())
	{
		return true;
	}
	const auto subFeatures = m_data.master().subFeatures(item.uid());
	return std::any_of(subFeatures.begin(), subFeatures.end(), [&mode](const Feature& sub) { return sub.uid() == mode; });
}



ComputerControlInterfaceList CommandBar::targets() const
{
	const auto selected = m_source.selected();
	return selected.isEmpty() ? m_source.shown() : selected;
}



bool CommandBar::isModeActive() const
{
	const auto computers = targets();
	const auto features = m_data.master().features();
	return std::any_of(features.begin(), features.end(), [this, &computers](const Feature& item) {
		return item.testFlag(Feature::Flag::Mode) && item.name() != QStringLiteral("MonitoringMode") &&
			(isActive(item) || isOn(computers, item.uid()));
	});
}



QList<FeatureList> CommandBar::groupSections(int group) const
{
	QList<FeatureList> sections;
	const auto& names = commandGroups()[group].sections;

	if (names.isEmpty())
	{
		// сюда попадает всё, что не названо выше, чтобы функции новых дополнений не пропадали
		QStringList named{QStringLiteral("RemoteView"), QStringLiteral("RemoteControl"), QStringLiteral("Screenshot"),
						  // у панели управления и уборки свои кнопки
						  QStringLiteral("RemoteSettings"), QStringLiteral("RoomCleanup"), QStringLiteral("LabBlock"),
						  // обновление и командная строка — в «Настройках», только у администратора
						  QStringLiteral("LabUpdate"), QStringLiteral("LabConsole")};
		for (const auto& other : commandGroups())
		{
			for (const auto& section : other.sections)
			{
				named += section;
			}
		}

		FeatureList rest;
		FeatureList monitoring;
		for (const auto& item : m_data.master().features())
		{
			if (item.testFlag(Feature::Flag::Meta) || named.contains(item.name()))
			{
				continue;
			}
			if (item.name() != QStringLiteral("MonitoringMode"))
			{
				rest.append(item);
			}
			else if (isModeActive())
			{
				monitoring.append(item);
			}
		}
		sections = {rest, monitoring};
	}
	else
	{
		for (const auto& section : names)
		{
			FeatureList items;
			for (const auto& name : section)
			{
				const auto item = feature(name);
				if (item.isValid())
				{
					items.append(item);
				}
			}
			sections.append(items);
		}
	}

	sections.removeIf([](const FeatureList& items) { return items.isEmpty(); });
	return sections;
}



bool CommandBar::isAvailable(const Feature& item, int online) const
{
	// без соединения работают включение и панель управления (она умеет отложить до появления ПК)
	static const QStringList needsConnection{
		QStringLiteral("Demo"), QStringLiteral("ScreenLock"), QStringLiteral("TextMessage"),
		QStringLiteral("DistributeFiles"), QStringLiteral("FileCollect"), QStringLiteral("StartApp"),
		QStringLiteral("FileBrowser"),
		QStringLiteral("OpenWebsite"), QStringLiteral("Reboot"), QStringLiteral("PowerDown"),
		QStringLiteral("UserLogin"), QStringLiteral("UserLogoff"),
		// установке программ тоже: WinRM на ученическом ПК открывает команда по Veyon
		QStringLiteral("LabExam"), QStringLiteral("LabRecord"), QStringLiteral("LabInstall")};

	return online > 0 || needsConnection.contains(item.name()) == false ||
		(item.displayNameActive().isEmpty() == false && isActive(item));
}



void CommandBar::fillGroup(QMenu* menu, int group)
{
	menu->clear();

	const auto online = connectedCount(m_data, targets());
	const auto sections = groupSections(group);
	for (const auto& section : sections)
	{
		if (menu->isEmpty() == false)
		{
			menu->addSeparator();
		}
		for (const auto& item : section)
		{
			addFeature(menu, item)->setEnabled(isAvailable(item, online));
		}
	}
}



void CommandBar::addSubFeatures(QMenu* menu, const Feature& parentFeature)
{
	const auto subFeatures = m_data.master().subFeatures(parentFeature.uid());
	const auto parentIcon = parentFeature.name() == QStringLiteral("Demo") ? Icon::Monitor :
							parentFeature.name() == QStringLiteral("OpenWebsite") ? Icon::Globe :
							parentFeature.name() == QStringLiteral("StartApp") ? Icon::Play : Icon::ChevronRight;
	for (const auto& sub : subFeatures)
	{
		auto action = menu->addAction(featureIcon(sub, parentIcon), sub.displayName(), this, [this, sub]() { m_source.run(sub); });
		action->setToolTip(sub.description());
		action->setObjectName(sub.name());
		if (sub.testFlag(Feature::Flag::Option))
		{
			action->setCheckable(true);
			action->setChecked(sub.testFlag(Feature::Flag::Checked));
		}
	}
}



QAction* CommandBar::addFeature(QMenu* menu, const Feature& item)
{
	const auto active = item.displayNameActive().isEmpty() == false && isActive(item);

	// «Демонстрация» без подпунктов: окно выбора (экран, окно или экран ученика; на весь экран или в окне) открывает
	// сама demo.dll, повторное нажатие останавливает. Мимо общего режима Master: отмена выбора не оставляет его «включённым»
	if (item.name() == QLatin1String("Demo"))
	{
		auto action = menu->addAction(featureIcon(item), active ? activeTitle(item) : QStringLiteral("Демонстрация…"), this, [this, item]() {
			const auto computers = targets();
			VeyonCore::featureManager().startFeature(m_data.master(), item, computers);
			// FeatureManager назначил «Демонстрацию» режимом этих ПК; ученики при видеопотоке её не сообщают, и Master
			// «восстанавливал» бы режим повторным запуском - а повтор здесь означает «остановить». Показом ведает demo.dll
			for (const auto& computer : computers)
			{
				if (computer->designatedModeFeature() == item.uid())
				{
					computer->setDesignatedModeFeature(Feature::Uid());
				}
			}
			refresh();
		});
		action->setToolTip(active ? QStringLiteral("Закончить показ на всех ПК")
								  : QStringLiteral("Показать ученикам свой экран, одно окно или экран ученика"));
		action->setObjectName(item.name());
		return action;
	}

	if (active == false && m_data.master().subFeatures(item.uid()).isEmpty() == false)
	{
		auto sub = menu->addMenu(featureIcon(item), item.displayName());
		sub->menuAction()->setObjectName(item.name());
		sub->setToolTipsVisible(true);
		addSubFeatures(sub, item);
		return sub->menuAction();
	}

	auto action = menu->addAction(featureIcon(item), active ? activeTitle(item) : item.displayName(),
								  this, [this, item]() { m_source.run(item); });
	action->setToolTip(item.description());
	action->setObjectName(item.name());
	return action;
}
