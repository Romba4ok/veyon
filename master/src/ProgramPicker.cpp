// SPDX-License-Identifier: GPL-2.0-or-later

#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QScrollBar>
#include <QTimer>
#include <QVBoxLayout>

#include "MapTheme.h"
#include "PluginManager.h"
#include "ProgramPicker.h"
#include "VeyonCore.h"


namespace
{

// одна и та же программа, в кавычках она или нет
QString key(QString value)
{
	value = value.trimmed();
	if (value.size() > 1 && value.startsWith(QLatin1Char('"')) && value.endsWith(QLatin1Char('"')))
	{
		value = value.mid(1, value.size() - 2);
	}
	return value.toLower();
}


int indexOf(const QStringList& values, const QString& value)
{
	for (int i = 0; i < values.size(); ++i)
	{
		if (key(values[i]) == key(value))
		{
			return i;
		}
	}
	return -1;
}


QIcon checkIcon(bool checked)
{
	if (checked)
	{
		return MapTheme::badge(MapTheme::Icon::Check, MapTheme::Surface, MapTheme::ActionFill);
	}
	QPixmap box(88, 88);
	box.setDevicePixelRatio(2);
	box.fill(Qt::transparent);
	QPainter painter(&box);
	painter.setRenderHint(QPainter::Antialiasing);
	painter.setPen(QPen(MapTheme::Offline, 2.5));
	painter.drawRoundedRect(QRectF(2, 2, 40, 40), 9, 9);
	return box;
}

}


ProgramPicker::ProgramPicker(const ComputerControlInterfaceList& computers, QWidget* parent) :
	QWidget(parent),
	m_search(new QLineEdit),
	m_list(new QListWidget),
	m_status(new QLabel),
	m_timeout(new QTimer(this))
{
	setObjectName(QStringLiteral("programPicker"));
	auto layout = new QVBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(6);
	m_search->setObjectName(QStringLiteral("programSearch"));
	m_search->setPlaceholderText(QStringLiteral("Найти программу на компьютерах"));
	m_search->setClearButtonEnabled(true);
	m_list->setObjectName(QStringLiteral("programList"));
	m_list->setFixedHeight(104);
	m_status->setObjectName(QStringLiteral("programStatus"));
	m_status->setProperty("kind", QStringLiteral("muted"));
	m_status->setWordWrap(true);
	layout->addWidget(m_search);
	layout->addWidget(m_list);
	layout->addWidget(m_status);

	connect(m_search, &QLineEdit::textChanged, this, [this]() { refresh(); });
	connect(m_list, &QListWidget::itemClicked, this, [this](const QListWidgetItem* item) { activate(item); });

	for (const auto& computer : computers)
	{
		if (computer->state() == ComputerControlInterface::State::Connected)
		{
			m_expected.insert(computer->computer().hostName());
		}
	}

	QObject* provider = nullptr;
	for (auto object : VeyonCore::pluginManager().pluginObjects())
	{
		if (object->inherits("LabPlugin"))
		{
			provider = object;
		}
	}
	m_timeout->setSingleShot(true);
	connect(m_timeout, &QTimer::timeout, this, [this]() { refresh(); });
	if (provider && m_expected.isEmpty() == false)
	{
		connect(provider, SIGNAL(programsListed(QString, QStringList)), this, SLOT(receive(QString, QStringList)));
		m_timeout->start(20000);
		QMetaObject::invokeMethod(provider, "listPrograms", Q_ARG(ComputerControlInterfaceList, computers));
	}
	else
	{
		m_expected.clear();
	}
	// спросить некого — пустые поиск и список только занимают место
	m_search->setVisible(m_expected.isEmpty() == false);
	m_list->setVisible(m_expected.isEmpty() == false);
	refresh();
}



void ProgramPicker::receive(const QString& host, const QStringList& programs)
{
	if (m_expected.contains(host) == false)
	{
		return;
	}
	m_answered.insert(host);
	for (const auto& line : programs)
	{
		const auto name = line.section(QLatin1Char('\t'), 0, 0);
		const auto path = line.section(QLatin1Char('\t'), 1);
		if (name.isEmpty() || path.isEmpty())
		{
			continue;
		}
		auto& program = m_programs[name];
		program.path = path;
		program.hosts.insert(host);
	}
	refresh();
}



void ProgramPicker::setCheckable(const std::function<QStringList(const QString&)>& parse)
{
	m_parse = parse;
	m_search->setPlaceholderText(QStringLiteral("Найти программу или вписать свою"));
	m_search->installEventFilter(this);
	m_list->installEventFilter(this);
	m_list->setFixedHeight(300);
	m_list->setIconSize({18, 18});
	m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	m_list->setTextElideMode(Qt::ElideRight);
	// вписать своё можно и тогда, когда спрашивать некого
	m_search->setVisible(true);
	m_list->setVisible(true);
	refresh();
}



void ProgramPicker::offer(const QStringList& values)
{
	for (const auto& value : values)
	{
		if (indexOf(m_pinned, value) < 0)
		{
			m_pinned.append(value);
		}
	}
	refresh();
}



void ProgramPicker::setChosen(const QStringList& values)
{
	m_chosen.clear();
	int at = 0;
	for (const auto& value : values)
	{
		if (value.trimmed().isEmpty() || indexOf(m_chosen, value) >= 0)
		{
			continue;
		}
		m_chosen.append(value.trimmed());
		const auto old = indexOf(m_pinned, value);
		if (old >= 0)
		{
			m_pinned.removeAt(old);
		}
		m_pinned.insert(at++, value.trimmed());
	}
	refresh();
	if (changed)
	{
		changed();
	}
}



void ProgramPicker::forget()
{
	m_pinned = m_chosen;
	refresh();
}



bool ProgramPicker::commit()
{
	const auto typed = m_search->text().trimmed();
	const auto addable = m_list->count() > 0 && m_list->item(0)->data(Qt::UserRole + 2).toBool();
	// набранное фильтрует список: если найдено и это не похоже на адрес или путь, это был поиск
	if (typed.isEmpty() || !m_parse || addable == false ||
		(m_list->count() > 1 && typed.contains(QLatin1Char('.')) == false && typed.contains(QLatin1Char('\\')) == false))
	{
		return true;
	}
	const auto values = m_parse(typed);
	if (values.isEmpty())
	{
		return false;
	}
	for (const auto& value : values)
	{
		if (indexOf(m_chosen, value) < 0)
		{
			m_chosen.append(value);
		}
		if (indexOf(m_pinned, value) < 0)
		{
			m_pinned.append(value);
		}
	}
	m_search->clear();
	refresh();
	if (changed)
	{
		changed();
	}
	return true;
}



void ProgramPicker::activate(const QListWidgetItem* item)
{
	if (item == nullptr || (item->flags() & Qt::ItemIsEnabled) == 0)
	{
		return;
	}
	const auto value = item->data(Qt::UserRole).toString();
	if (!m_parse)
	{
		if (picked)
		{
			picked(item->data(Qt::UserRole + 1).toString(), value);
		}
		return;
	}
	if (item->data(Qt::UserRole + 2).toBool())
	{
		commit();
		return;
	}
	const auto at = indexOf(m_chosen, value);
	if (at >= 0)
	{
		m_chosen.removeAt(at);
	}
	else
	{
		m_chosen.append(value);
	}
	const auto row = m_list->currentRow();
	refresh();
	m_list->setCurrentRow(row);
	if (changed)
	{
		changed();
	}
}



// Enter выбирает строку, а не нажимает кнопку действия окна
bool ProgramPicker::eventFilter(QObject* watched, QEvent* event)
{
	if (event->type() == QEvent::KeyPress)
	{
		const auto code = static_cast<QKeyEvent*>(event)->key();
		if (code == Qt::Key_Return || code == Qt::Key_Enter)
		{
			if (watched == m_list)
			{
				activate(m_list->currentItem());
				return true;
			}
			if (watched == m_search && m_search->text().trimmed().isEmpty() == false)
			{
				activate(m_list->item(0));
				return true;
			}
		}
	}
	return QWidget::eventFilter(watched, event);
}



QString ProgramPicker::title(const QString& value) const
{
	const auto wanted = key(value);
	for (auto it = m_programs.constBegin(); it != m_programs.constEnd(); ++it)
	{
		if (it->path.toLower() == wanted)
		{
			return it.key();
		}
	}
	// путь, которого нет в списке, — по имени файла; сайт и команда с ключами — как есть
	const auto plain = value.startsWith(QLatin1Char('"')) && value.endsWith(QLatin1Char('"')) ? value.mid(1, value.size() - 2)
																						   : value;
	if (plain.contains(QLatin1Char('\\')) && plain.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive))
	{
		return plain.section(QLatin1Char('\\'), -1);
	}
	return value;
}



void ProgramPicker::refreshChecks(const QString& needle)
{
	auto exact = false;
	const auto add = [this, &needle, &exact](const QString& value, const QString& name, const QString& note) {
		exact = exact || name.compare(needle, Qt::CaseInsensitive) == 0 || key(value) == key(needle);
		// поиск только по названию: в пути есть «System32», «Program Files» и прочее, что ищется у всех
		if (needle.isEmpty() == false && name.contains(needle, Qt::CaseInsensitive) == false)
		{
			return;
		}
		auto item = new QListWidgetItem(checkIcon(indexOf(m_chosen, value) >= 0), name + note, m_list);
		item->setData(Qt::UserRole, value);
		item->setData(Qt::UserRole + 1, name);
		item->setToolTip(value);
		item->setSizeHint({0, 34});
	};
	const auto note = [this](const Program& program) {
		return program.hosts.size() < m_answered.size()
				   ? QStringLiteral("  ·  на %1 из %2 ПК").arg(program.hosts.size()).arg(m_answered.size())
				   : QString();
	};

	for (const auto& value : std::as_const(m_pinned))
	{
		QString extra;
		for (const auto& program : std::as_const(m_programs))
		{
			if (program.path.toLower() == key(value))
			{
				extra = note(program);
			}
		}
		add(value, title(value), extra);
	}
	for (auto it = m_programs.constBegin(); it != m_programs.constEnd(); ++it)
	{
		const auto value = quotePaths ? QLatin1Char('"') + it->path + QLatin1Char('"') : it->path;
		if (indexOf(m_pinned, value) < 0)
		{
			add(value, it.key(), note(*it));
		}
	}
	if (needle.isEmpty() == false && exact == false)
	{
		auto item = new QListWidgetItem(checkIcon(false), QStringLiteral("Добавить «%1»").arg(needle));
		item->setData(Qt::UserRole + 2, true);
		item->setSizeHint({0, 34});
		m_list->insertItem(0, item);
	}
	if (m_list->count() == 0)
	{
		auto item = new QListWidgetItem(QStringLiteral("Пока пусто"), m_list);
		item->setFlags(Qt::NoItemFlags);
	}
}



void ProgramPicker::refresh()
{
	const auto needle = m_search->text().trimmed();
	const auto scrolled = m_list->verticalScrollBar()->value();
	m_list->clear();
	if (m_parse)
	{
		refreshChecks(needle);
	}
	for (auto it = m_programs.constBegin(); !m_parse && it != m_programs.constEnd(); ++it)
	{
		if (needle.isEmpty() == false && it.key().contains(needle, Qt::CaseInsensitive) == false)
		{
			continue;
		}
		const auto some = it->hosts.size() < m_answered.size();
		auto item = new QListWidgetItem(some ? QStringLiteral("%1 — на %2 из %3 ПК").arg(it.key()).arg(it->hosts.size()).arg(m_answered.size())
											 : it.key(),
										m_list);
		item->setData(Qt::UserRole, it->path);
		item->setData(Qt::UserRole + 1, it.key());
		item->setToolTip(it->path);
	}

	m_list->doItemsLayout();
	m_list->verticalScrollBar()->setValue(scrolled);

	const auto left = m_expected.size() - m_answered.size();
	m_status->setText(m_expected.isEmpty() ? QStringLiteral("Компьютеры не в сети: список программ не получить, введите вручную.")
					  : left == 0		   ? (m_parse ? QStringLiteral("Отметьте нужные программы.")
											   : QStringLiteral("Нажмите на программу, чтобы добавить её."))
					  : m_timeout->isActive()
						  ? QStringLiteral("Собираю список программ… осталось компьютеров: %1").arg(left)
						  : QStringLiteral("Не ответили компьютеры: %1 (там нужна новая версия Veyon).").arg(left));
}
