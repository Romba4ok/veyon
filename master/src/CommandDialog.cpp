// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>

#include <QHBoxLayout>
#include <QJsonArray>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QRegularExpression>
#include <QTextEdit>
#include <QVBoxLayout>

#include "CommandDialog.h"
#include "Computer.h"
#include "Configuration/Object.h"
#include "VeyonMasterInterface.h"


using MapTheme::Icon;


namespace
{

const auto HistoryGroup = QStringLiteral("CommandDialogs");


QFrame* separator()
{
	auto line = new QFrame;
	line->setProperty("kind", QStringLiteral("separator"));
	return line;
}


QPushButton* link(const QString& text, const QString& name)
{
	auto button = new QPushButton(text);
	button->setObjectName(name);
	button->setProperty("kind", QStringLiteral("link"));
	button->setCursor(Qt::PointingHandCursor);
	button->setAutoDefault(false);
	return button;
}

}



bool CommandHistory::looksSecret(const QString& value)
{
	// shortcut: список признаков, а не разбор команд; дополнить, если пароли окажутся в другой записи
	static const QRegularExpression secret(
		QStringLiteral("(pass(word|wd)?|pwd|token|secret|api[-_]?key|пароль)\\s*[=:]"
					   "|(^|\\s)[-/]{1,2}(password|pass|pwd|token)\\b"
					   "|-u\\s+\\S+\\s+-p\\s"
					   "|://[^/\\s]*@"
					   "|\\bnet\\s+use\\b|\\brunas\\b"),
		QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
	return secret.match(value).hasMatch();
}



QStringList CommandHistory::read(Configuration::Object& config, const QString& key)
{
	QStringList values;
	const auto stored = config.value(key, HistoryGroup, QVariant()).toJsonArray();
	for (const auto& item : stored)
	{
		if (item.toString().isEmpty() == false)
		{
			values.append(item.toString());
		}
	}
	return values.mid(0, Limit);
}



void CommandHistory::add(Configuration::Object& config, const QString& key, const QString& value)
{
	if (value.trimmed().isEmpty() || looksSecret(value))
	{
		return;
	}

	auto values = read(config, key);
	values.removeAll(value);
	values.prepend(value);
	config.setValue(key, QJsonArray::fromStringList(values.mid(0, Limit)), HistoryGroup);
	config.flushStore();
}



void CommandHistory::clear(Configuration::Object& config, const QString& key)
{
	config.setValue(key, QJsonArray(), HistoryGroup);
	config.flushStore();
}



CommandList::CommandList(const char* name)
{
	setObjectName(QLatin1String(name));
	setIconSize({22, 22});
	setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	setTextElideMode(Qt::ElideMiddle);
	setFixedHeight(172);
	connect(this, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) { pick(item); });
}



void CommandList::addEntry(Icon icon, const QString& title, const QString& subtitle, const QString& value,
						   const QString& id)
{
	auto item = new QListWidgetItem(MapTheme::icon(icon), title + QLatin1Char('\n') + subtitle, this);
	item->setData(Qt::UserRole, value);
	item->setData(Qt::UserRole + 1, id);
	item->setToolTip(value);
	item->setSizeHint({0, 48});
}



void CommandList::showPlaceholder()
{
	if (count() == 0)
	{
		addItem(QStringLiteral("Пока пусто"));
		item(0)->setFlags(Qt::NoItemFlags);
		item(0)->setSizeHint({0, 32});
	}
	if (visibleRows > 0)
	{
		// записи после последней строки прокручиваются; 10 px — поля и рамка списка
		setFixedHeight(item(0)->sizeHint().height() * std::min(count(), visibleRows) + 10);
	}
}



void CommandList::pick(const QListWidgetItem* item)
{
	if (item && (item->flags() & Qt::ItemIsEnabled) && picked)
	{
		picked(item->data(Qt::UserRole).toString());
	}
}



void CommandList::keyPressEvent(QKeyEvent* event)
{
	// иначе Enter дошёл бы до кнопки действия и запустил команду
	if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
	{
		pick(currentItem());
		event->accept();
		return;
	}
	if (event->key() == Qt::Key_Delete && removed && currentItem())
	{
		const auto id = currentItem()->data(Qt::UserRole + 1).toString();
		if (id.isEmpty() == false)
		{
			removed(id);
			event->accept();
			return;
		}
	}
	QListWidget::keyPressEvent(event);
}



CommandDialog::CommandDialog(Icon icon, const QString& title, const QString& action,
							 VeyonMasterInterface& master, const ComputerControlInterfaceList& computers) :
	QDialog(master.mainWindow()),
	m_master(master),
	m_computers(computers),
	m_body(new QVBoxLayout),
	m_targetError(new QLabel),
	m_action(new QPushButton(action)),
	m_cancel(new QPushButton(QStringLiteral("Отмена")))
{
	setWindowTitle(title);
	setObjectName(QStringLiteral("commandDialog"));
	setWindowModality(Qt::WindowModal);
	setMinimumWidth(620);

	auto font = this->font();
	font.setFamilies({QStringLiteral("Inter"), QStringLiteral("Segoe UI")});
	setFont(font);
	setPalette(MapTheme::palette());
	setStyleSheet(MapTheme::styleSheet());

	auto layout = new QVBoxLayout(this);
	m_layout = layout;
	layout->setContentsMargins(24, 24, 24, 24);
	layout->setSpacing(8);

	auto header = new QHBoxLayout;
	header->setSpacing(8);
	auto picture = new QLabel;
	picture->setPixmap(MapTheme::icon(icon).pixmap(24, 24));
	auto heading = new QLabel(title);
	m_heading = heading;
	heading->setProperty("kind", QStringLiteral("heading"));
	header->addWidget(picture);
	header->addWidget(heading, 1);
	layout->addLayout(header);

	auto target = new QHBoxLayout;
	auto targetLabel = new QLabel(targetText(computers, master.selectedComputerControlInterfaces().isEmpty()));
	targetLabel->setObjectName(QStringLiteral("target"));
	targetLabel->setTextFormat(Qt::PlainText);
	targetLabel->setProperty("kind", QStringLiteral("muted"));
	targetLabel->setWordWrap(true);
	target->addWidget(targetLabel, 1);
	layout->addLayout(target);

	if (computers.size() > 1)
	{
		auto show = link(QStringLiteral("Показать список"), QStringLiteral("showTargets"));
		show->setCheckable(true);
		target->addWidget(show, 0, Qt::AlignTop);

		auto names = new QListWidget;
		names->setObjectName(QStringLiteral("targets"));
		names->setSelectionMode(QAbstractItemView::NoSelection);
		for (const auto& computer : computers)
		{
			const auto online = computer->state() == ComputerControlInterface::State::Connected;
			names->addItem(computer->computerName() + (online ? QString() : QStringLiteral(" — не в сети")));
		}
		names->setMaximumHeight(110);
		names->hide();
		layout->addWidget(names);
		connect(show, &QPushButton::toggled, names, &QWidget::setVisible);
	}

	layout->addWidget(separator());
	m_body->setSpacing(8);
	layout->addLayout(m_body, 1);

	m_targetError->setObjectName(QStringLiteral("targetError"));
	m_targetError->setProperty("kind", QStringLiteral("error"));
	m_targetError->setWordWrap(true);
	m_targetError->hide();
	layout->addWidget(m_targetError);
	layout->addWidget(separator());

	auto footer = new QHBoxLayout;
	m_footer = footer;
	footer->setSpacing(8);
	footer->addStretch();
	m_cancel->setObjectName(QStringLiteral("cancelCommand"));
	m_cancel->setAutoDefault(false);
	m_action->setObjectName(QStringLiteral("runCommand"));
	m_action->setProperty("kind", QStringLiteral("primary"));
	m_action->setDefault(true);
	for (auto button : {m_cancel, m_action})
	{
		button->setMinimumWidth(150);
		button->setCursor(Qt::PointingHandCursor);
		footer->addWidget(button);
	}
	layout->addLayout(footer);

	connect(m_cancel, &QPushButton::clicked, this, &CommandDialog::reject);
	connect(m_action, &QPushButton::clicked, this, &CommandDialog::accept);
}



void CommandDialog::setSubtitle(const QString& text)
{
	auto label = new QLabel(text);
	label->setObjectName(QStringLiteral("subtitle"));
	label->setWordWrap(true);
	m_layout->insertWidget(1, label);
}



void CommandDialog::setHeading(const QString& text)
{
	m_heading->setText(text);
	setWindowTitle(text);
}



void CommandDialog::addFooterButton(QPushButton* button)
{
	button->setAutoDefault(false);
	button->setCursor(Qt::PointingHandCursor);
	m_footer->insertWidget(m_footer->indexOf(m_cancel), button);
}



QLabel* CommandDialog::summary()
{
	if (m_summary == nullptr)
	{
		m_summary = new QLabel;
		m_summary->setObjectName(QStringLiteral("summary"));
		m_summary->setProperty("kind", QStringLiteral("muted"));
		m_summary->setWordWrap(true);
		delete m_footer->takeAt(0);	// пустой отступ перед кнопками
		m_footer->insertWidget(0, m_summary, 1);
	}
	return m_summary;
}



QString CommandDialog::targetText(const ComputerControlInterfaceList& computers, bool allShown)
{
	QStringList rooms;
	int offline = 0;
	for (const auto& computer : computers)
	{
		const auto room = computer->computer().location();
		if (room.isEmpty() == false && rooms.contains(room) == false)
		{
			rooms.append(room);
		}
		offline += computer->state() == ComputerControlInterface::State::Connected ? 0 : 1;
	}

	QStringList parts;
	if (computers.size() == 1)
	{
		const auto name = computers.first()->computerName();
		parts.append(allShown ? QStringLiteral("Все показанные ПК: 1 — %1").arg(name) : name);
	}
	else
	{
		parts.append((allShown ? QStringLiteral("Все показанные ПК: %1") : QStringLiteral("Выбранные ПК: %1"))
						 .arg(computers.size()));
	}
	if (rooms.size() == 1)
	{
		parts.append(rooms.first());
	}
	else if (rooms.size() > 1)
	{
		parts.append(QStringLiteral("кабинетов: %1").arg(rooms.size()));
	}
	if (offline > 0)
	{
		parts.append(QStringLiteral("не в сети: %1").arg(offline));
	}
	return parts.join(QStringLiteral(" · "));
}



Configuration::Object& CommandDialog::userConfig() const
{
	return *m_master.userConfigurationObject();
}



QLabel* CommandDialog::addError(QVBoxLayout* layout, const char* name)
{
	auto label = new QLabel;
	label->setObjectName(QLatin1String(name));
	label->setProperty("kind", QStringLiteral("error"));
	label->setWordWrap(true);
	label->hide();
	layout->addWidget(label);
	return label;
}



void CommandDialog::showError(QLabel* label, const QString& text)
{
	label->setText(text);
	label->setVisible(text.isEmpty() == false);
}



QVBoxLayout* CommandDialog::addSection(const QString& title, const char* name, QVBoxLayout* into)
{
	auto header = new QPushButton(title);
	MapTheme::setPicture(header, Icon::ChevronRight);
	header->setObjectName(QLatin1String(name));
	header->setCheckable(true);
	header->setAutoDefault(false);
	header->setCursor(Qt::PointingHandCursor);
	// раскрытый блок — не «выбранная» кнопка, поэтому без оранжевой заливки
	header->setStyleSheet(QStringLiteral("QPushButton { text-align: left; }"
										 "QPushButton:checked { background: #FFFFFF; border-color: #D8DBE0; color: #111318; }"
										 "QPushButton:focus { border-color: #C2410C; }"));

	auto content = new QWidget;
	auto rows = new QVBoxLayout(content);
	rows->setContentsMargins(16, 8, 0, 8);
	content->hide();

	(into ? into : m_body)->addWidget(header);
	(into ? into : m_body)->addWidget(content);
	connect(header, &QPushButton::toggled, this, [this, header, content](bool open) {
		MapTheme::setPicture(header, open ? Icon::ChevronDown : Icon::ChevronRight);
		content->setVisible(open);
		adjustSize();
	});
	return rows;
}



QWidget* CommandDialog::createRecent(const QString& heading, const QString& key, const char* name, Icon icon,
									 const std::function<void(const QString&)>& fill)
{
	auto widget = new QWidget;
	auto rows = new QVBoxLayout(widget);
	rows->setContentsMargins(0, 0, 0, 0);
	rows->setSpacing(8);

	auto top = new QHBoxLayout;
	auto label = new QLabel(heading);
	label->setProperty("kind", QStringLiteral("subheading"));
	auto clear = link(QStringLiteral("Очистить"), QLatin1String(name) + QStringLiteral("Clear"));
	top->addWidget(label, 1);
	top->addWidget(clear);
	rows->addLayout(top);

	auto list = new CommandList(name);
	list->picked = fill;
	list->visibleRows = 3;
	rows->addWidget(list);

	const auto refresh = [this, list, clear, key, icon]() {
		list->clear();
		const auto values = CommandHistory::read(userConfig(), key);
		for (const auto& value : values)
		{
			const auto lines = value.split(QLatin1Char('\n'));
			list->addEntry(icon, lines.first(), lines.size() > 1 ? QStringLiteral("и ещё строк: %1").arg(lines.size() - 1)
																 : QStringLiteral("недавнее"), value);
		}
		clear->setEnabled(values.isEmpty() == false);
		list->showPlaceholder();
	};
	connect(clear, &QPushButton::clicked, this, [this, key, refresh]() {
		CommandHistory::clear(userConfig(), key);
		refresh();
	});
	refresh();

	return widget;
}



// в setVisible, а не в showEvent: QDialog назначает фокус раньше showEvent
void CommandDialog::setVisible(bool visible)
{
	if (visible && isVisible() == false)
	{
		// «Отмена» и действие созданы раньше полей: без этого Tab начинал бы с них
		QWidget* last = nullptr;
		QWidget* input = nullptr;
		for (auto widget = nextInFocusChain(); widget && widget != this; widget = widget->nextInFocusChain())
		{
			if (widget == m_cancel || widget == m_action || isAncestorOf(widget) == false)
			{
				continue;
			}
			last = widget;
			if (input == nullptr && widget->isEnabled() && widget->isVisibleTo(this) &&
				(qobject_cast<QLineEdit*>(widget) || qobject_cast<QTextEdit*>(widget) || qobject_cast<QPlainTextEdit*>(widget)))
			{
				input = widget;
			}
		}
		if (last)
		{
			setTabOrder(last, m_cancel);
			setTabOrder(m_cancel, m_action);
		}
		if (input && focusWidget() == nullptr)
		{
			input->setFocus();
		}

		// короткое проявление окна; закрывается сразу, чтобы не задерживать
		auto fade = new QPropertyAnimation(this, "windowOpacity", this);
		fade->setDuration(140);
		fade->setStartValue(0.0);
		fade->setEndValue(1.0);
		fade->start(QAbstractAnimation::DeleteWhenStopped);
	}

	QDialog::setVisible(visible);
}



void CommandDialog::accept()
{
	m_targetError->hide();
	if (validate && validate() == false)
	{
		return;
	}

	// пока окно было открыто, компьютеры могли выключиться
	const auto online = std::any_of(m_computers.cbegin(), m_computers.cend(), [](const ComputerControlInterface::Pointer& computer) {
		return computer->state() == ComputerControlInterface::State::Connected;
	});
	if (needsConnection && online == false)
	{
		showError(m_targetError, QStringLiteral("Сейчас ни один из этих ПК не в сети. Команда не отправлена."));
		return;
	}

	if (confirmed)
	{
		confirmed();
		return;
	}
	QDialog::accept();
}



void CommandDialog::reject()
{
	if (cancelled && cancelled())
	{
		return;
	}
	QDialog::reject();
}
