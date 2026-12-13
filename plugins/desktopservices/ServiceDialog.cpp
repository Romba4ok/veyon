// SPDX-License-Identifier: GPL-2.0-or-later

#include <QButtonGroup>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>

#include "ProgramPicker.h"
#include "ServiceDialog.h"


using MapTheme::Icon;


ServiceDialog::ServiceDialog(DesktopServiceObject::Type type, const Presets& presets,
							 VeyonMasterInterface& master, const ComputerControlInterfaceList& computers) :
	CommandDialog(type == DesktopServiceObject::Type::Website ? Icon::Globe : Icon::Window,
				  type == DesktopServiceObject::Type::Website ? QStringLiteral("Открыть сайт")
															  : QStringLiteral("Запустить приложение"),
				  type == DesktopServiceObject::Type::Website ? QStringLiteral("Открыть сайт")
															  : QStringLiteral("Запустить"),
				  master, computers),
	m_type(type),
	m_presets(presets)
{
	auto label = new QLabel(isWebsite() ? QStringLiteral("Адрес сайта") : QStringLiteral("Приложения"));
	label->setProperty("kind", QStringLiteral("subheading"));
	body()->addWidget(label);

	if (isWebsite())
	{
		m_address = new QLineEdit;
		m_address->setObjectName(QStringLiteral("commandValue"));
		m_address->setPlaceholderText(QStringLiteral("https://example.com"));
		label->setBuddy(m_address);
		body()->addWidget(m_address);
	}
	else
	{
		m_apps = new QPlainTextEdit;
		m_apps->setObjectName(QStringLiteral("commandValue"));
		m_apps->setPlaceholderText(QStringLiteral("Например, notepad.exe"));
		m_apps->setTabChangesFocus(true);
		m_apps->setFixedHeight(84);
		label->setBuddy(m_apps);
		body()->addWidget(m_apps);
		auto hint = new QLabel(QStringLiteral("Одно приложение на строку"));
		hint->setProperty("kind", QStringLiteral("muted"));
		body()->addWidget(hint);
		auto picker = new ProgramPicker(computers);
		picker->picked = [this](const QString&, const QString& path) {
			// в кавычках: путь с пробелами иначе разорвётся на программу и ключи
			const auto line = QLatin1Char('"') + path + QLatin1Char('"');
			if (value().split(QLatin1Char('\n')).contains(line, Qt::CaseInsensitive) == false)
			{
				m_apps->appendPlainText(line);
			}
		};
		body()->addWidget(picker);
	}
	m_error = addError(body(), "commandError");
	markField(m_error, m_address ? static_cast<QWidget*>(m_address) : m_apps);
	if (m_address)
	{
		connect(m_address, &QLineEdit::textChanged, m_error, &QWidget::hide);
	}
	else
	{
		connect(m_apps, &QPlainTextEdit::textChanged, m_error, &QWidget::hide);
	}

	auto history = new QFrame;
	history->setObjectName(QStringLiteral("commandHistory"));
	auto historyLayout = new QVBoxLayout(history);
	historyLayout->setContentsMargins(8, 8, 8, 8);
	historyLayout->setSpacing(6);
	auto tabs = new QHBoxLayout;
	tabs->setSpacing(4);
	auto group = new QButtonGroup(this);
	const auto names = {QStringLiteral("recentTab"), QStringLiteral("savedTab")};
	int index = 0;
	for (const auto& name : names)
	{
		auto tab = new QPushButton(index == 0 ? QStringLiteral("Недавние") : QStringLiteral("Сохранённые"));
		tab->setObjectName(name);
		tab->setProperty("kind", QStringLiteral("historyTab"));
		tab->setCheckable(true);
		tab->setAutoDefault(false);
		group->addButton(tab, index++);
		tabs->addWidget(tab);
	}
	tabs->addStretch();
	historyLayout->addLayout(tabs);
	body()->addWidget(history);

	auto recent = createRecent({}, historyKey(), "recent", isWebsite() ? Icon::Globe : Icon::Window,
							   [this](const QString& value) { setText(value); });
	historyLayout->addWidget(recent);

	m_saved = new CommandList("saved");
	m_saved->visibleRows = 3;
	m_saved->picked = [this](const QString& value) { setText(value); };
	m_saved->removed = [this](const QString& uid) {
		m_presets.remove(uid);
		showSaved();
	};
	m_saved->setToolTip(QStringLiteral("Delete — удалить свою запись"));
	historyLayout->addWidget(m_saved);
	m_saved->hide();
	const auto showHistory = [this, recent](int index) {
		recent->setVisible(index == 0);
		m_saved->setVisible(index == 1);
		adjustSize();
	};
	connect(group, &QButtonGroup::idClicked, this, showHistory);
	group->button(0)->setChecked(true);

	auto save = new QPushButton(isWebsite() ? QStringLiteral("Сохранить сайт") : QStringLiteral("Сохранить набор"));
	save->setObjectName(QStringLiteral("savePreset"));
	save->setProperty("kind", QStringLiteral("soft"));
	save->setCheckable(true);
	save->setAutoDefault(false);
	historyLayout->addWidget(save, 0, Qt::AlignLeft);

	auto form = new QWidget;
	auto row = new QHBoxLayout(form);
	row->setContentsMargins(0, 0, 0, 0);
	auto name = new QLineEdit;
	name->setObjectName(QStringLiteral("presetName"));
	name->setPlaceholderText(QStringLiteral("Название"));
	auto store = new QPushButton(QStringLiteral("Сохранить"));
	store->setObjectName(QStringLiteral("storePreset"));
	store->setProperty("kind", QStringLiteral("outline"));
	store->setAutoDefault(false);
	row->addWidget(name, 1);
	row->addWidget(store);
	form->hide();
	historyLayout->addWidget(form);
	auto nameError = addError(historyLayout, "presetError");
	markField(nameError, name);
	connect(save, &QPushButton::toggled, this, [this, form, name, nameError](bool open) {
		form->setVisible(open);
		if (open)
		{
			name->setFocus();
		}
		else
		{
			showError(nameError, {});
		}
		adjustSize();
	});

	const auto storePreset = [this, name, nameError, save, group, showHistory]() {
		showError(nameError, {});
		if (check() == false)
		{
			return;
		}
		if (name->text().trimmed().isEmpty())
		{
			showError(nameError, QStringLiteral("Введите название"));
			return;
		}
		m_presets.save(name->text().trimmed(), value());
		name->clear();
		save->setChecked(false);
		showSaved();
		group->button(1)->setChecked(true);
		showHistory(1);
	};
	connect(store, &QPushButton::clicked, this, storePreset);

	validate = [this, name, storePreset]() {
		// Enter в поле названия сохраняет запись, а не запускает команду
		if (name->hasFocus())
		{
			storePreset();
			return false;
		}
		return check();
	};
	// сюда окно доходит только после всех проверок: в историю идёт то, что отправлено
	confirmed = [this]() {
		CommandHistory::add(userConfig(), historyKey(), value());
		QDialog::accept();
	};

	showSaved();
}



QString ServiceDialog::value() const
{
	if (isWebsite())
	{
		return m_address->text().trimmed();
	}

	QStringList apps;
	const auto lines = m_apps->toPlainText().split(QLatin1Char('\n'));
	for (const auto& line : lines)
	{
		if (line.trimmed().isEmpty() == false)
		{
			apps.append(line.trimmed());
		}
	}
	return apps.join(QLatin1Char('\n'));
}



QString ServiceDialog::historyKey() const
{
	return isWebsite() ? QStringLiteral("Websites") : QStringLiteral("Applications");
}



bool ServiceDialog::check()
{
	QString error;
	const auto text = value();
	if (isWebsite())
	{
		// то же правило, что на компьютере ученика
		QUrl url(text, QUrl::TolerantMode);
		if (url.scheme().isEmpty())
		{
			url = QUrl(QStringLiteral("http://") + text, QUrl::TolerantMode);
		}
		if (text.isEmpty() || url.isValid() == false)
		{
			error = QStringLiteral("Нужен адрес сайта, например https://example.com");
		}
	}
	else if (text.isEmpty())
	{
		error = QStringLiteral("Укажите хотя бы одно приложение");
	}
	showError(m_error, error);
	return error.isEmpty();
}



void ServiceDialog::setText(const QString& text)
{
	showError(m_error, {});
	if (isWebsite())
	{
		m_address->setText(text);
	}
	else
	{
		m_apps->setPlainText(text);
	}
}



void ServiceDialog::showSaved()
{
	m_saved->clear();
	const auto presets = m_presets.all();
	for (const auto& preset : presets)
	{
		const DesktopServiceObject object(preset.toObject());
		m_saved->addEntry(isWebsite() ? Icon::Globe : Icon::Window, object.name(),
						  QString(object.path()).replace(QLatin1Char('\n'), QStringLiteral(", ")),
						  object.path(), object.uid().toString());
	}
	m_saved->showPlaceholder();
}
