// SPDX-License-Identifier: GPL-2.0-or-later

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QTimer>
#include <QVBoxLayout>

#include "BlockDialog.h"
#include "Filesystem.h"
#include "LessonBlock.h"
#include "ProgramPicker.h"
#include "VeyonConfiguration.h"
#include "VeyonCore.h"
#include "VeyonMasterInterface.h"


namespace
{

QString settingsFile()
{
	return VeyonCore::filesystem().expandPath(VeyonCore::config().userConfigurationDirectory()) + QStringLiteral("/Lab.ini");
}


QStringList lines(const QPlainTextEdit* edit)
{
	QStringList result;
	const auto all = edit->toPlainText().split(QLatin1Char('\n'));
	for (const auto& line : all)
	{
		if (line.trimmed().isEmpty() == false)
		{
			result.append(line.trimmed());
		}
	}
	return result;
}

}


BlockDialog::BlockDialog(VeyonMasterInterface& master, const ComputerControlInterfaceList& computers) :
	CommandDialog(MapTheme::Icon::Lock, QStringLiteral("Блокировка на уроке"),
				  QStringLiteral("Заблокировать (%1)").arg(computers.size()), master, computers)
{
	setMinimumWidth(820);
	const QSettings saved(settingsFile(), QSettings::IniFormat);

	m_form = new QWidget;
	auto form = new QVBoxLayout(m_form);
	form->setContentsMargins(0, 0, 0, 0);
	form->setSpacing(10);
	auto columns = new QHBoxLayout;
	columns->setSpacing(16);
	form->addLayout(columns);

	const auto column = [columns](const QString& title, const QString& placeholder, const char* name, const QString& text) {
		auto layout = new QVBoxLayout;
		layout->setSpacing(6);
		auto label = new QLabel(title);
		label->setProperty("kind", QStringLiteral("subheading"));
		auto edit = new QPlainTextEdit(text);
		edit->setObjectName(QString::fromLatin1(name));
		edit->setPlaceholderText(placeholder);
		edit->setTabChangesFocus(true);
		label->setBuddy(edit);
		layout->addWidget(label);
		layout->addWidget(edit);
		columns->addLayout(layout, 1);
		return QPair<QVBoxLayout*, QPlainTextEdit*>{layout, edit};
	};
	const auto sites = column(QStringLiteral("Сайты"), QStringLiteral("youtube.com\nvk.com"), "blockSites",
							  saved.value(QStringLiteral("BlockSites")).toString());
	m_sites = sites.second;
	const auto programs = column(QStringLiteral("Программы"), QStringLiteral("steam.exe"), "blockPrograms",
								 saved.value(QStringLiteral("BlockPrograms")).toString());
	m_programs = programs.second;
	m_programs->setFixedHeight(72);
	auto picker = new ProgramPicker(computers);
	picker->picked = [this](const QString&, const QString& path) {
		const auto name = LessonBlock::program(path);
		if (name.isEmpty() == false && lines(m_programs).contains(name, Qt::CaseInsensitive) == false)
		{
			m_programs->appendPlainText(name);
		}
	};
	programs.first->addWidget(picker);

	auto options = new QHBoxLayout;
	options->setSpacing(10);
	options->addWidget(new QLabel(QStringLiteral("На сколько")));
	m_duration = new QComboBox;
	m_duration->setObjectName(QStringLiteral("blockDuration"));
	m_duration->addItem(QStringLiteral("На пару — 90 минут"), 90);
	m_duration->addItem(QStringLiteral("На 3 часа"), 180);
	m_duration->addItem(QStringLiteral("Пока не сниму"), 0);
	options->addWidget(m_duration);
	m_closeBrowsers = new MapTheme::CheckBox;
	m_closeBrowsers->setObjectName(QStringLiteral("blockCloseBrowsers"));
	m_closeBrowsers->setText(QStringLiteral("Закрыть открытые браузеры"));
	m_closeBrowsers->setChecked(true);
	options->addWidget(m_closeBrowsers);
	options->addStretch();
	form->addLayout(options);

	auto hint = new QLabel(QStringLiteral("Сайт закрывается вместе с поддоменами в Chrome, Edge, Яндекс Браузере и Firefox. "
										  "В Opera политики не действуют — добавьте opera.exe в программы. "
										  "Программы закрываются сразу: несохранённое в них пропадёт."));
	hint->setProperty("kind", QStringLiteral("muted"));
	hint->setWordWrap(true);
	form->addWidget(hint);
	body()->addWidget(m_form);

	m_progress = new QListWidget;
	m_progress->setObjectName(QStringLiteral("blockProgress"));
	m_progress->setSelectionMode(QAbstractItemView::NoSelection);
	m_progress->setMinimumHeight(220);
	m_progress->hide();
	body()->addWidget(m_progress);
	m_error = addError(body(), "blockError");
	connect(m_sites, &QPlainTextEdit::textChanged, m_error, &QWidget::hide);
	connect(m_programs, &QPlainTextEdit::textChanged, m_error, &QWidget::hide);

	m_unblock = new QPushButton(QStringLiteral("Снять блокировку"));
	m_unblock->setObjectName(QStringLiteral("blockRemove"));
	m_unblock->setAutoDefault(false);
	addFooterButton(m_unblock);
	connect(m_unblock, &QPushButton::clicked, this, [this]() {
		if (unblock)
		{
			waitFor(QStringLiteral("блокировка снята"));
			unblock();
		}
	});

	validate = [this]() {
		m_error->hide();
		QString problem;
		const auto sites = lines(m_sites);
		for (const auto& site : sites)
		{
			if (LessonBlock::host(site).isEmpty())
			{
				problem = QStringLiteral("Это не адрес сайта: %1").arg(site);
			}
		}
		const auto programs = lines(m_programs);
		for (const auto& value : programs)
		{
			if (LessonBlock::program(value).isEmpty())
			{
				problem = QStringLiteral("Это закрыть нельзя (нужна Windows или Veyon): %1").arg(value);
			}
		}
		if (sites.isEmpty() && programs.isEmpty())
		{
			problem = QStringLiteral("Укажите сайты или программы.");
		}
		showError(m_error, problem);
		return problem.isEmpty();
	};
	confirmed = [this]() {
		QSettings saved(settingsFile(), QSettings::IniFormat);
		saved.setValue(QStringLiteral("BlockSites"), m_sites->toPlainText());
		saved.setValue(QStringLiteral("BlockPrograms"), m_programs->toPlainText());
		if (block)
		{
			const auto closing = m_closeBrowsers->isChecked() && lines(m_sites).isEmpty() == false;
			waitFor(QStringLiteral("заблокировано"));
			block(lines(m_sites), lines(m_programs), m_duration->currentData().toInt(), closing);
		}
	};
}



void BlockDialog::waitFor(const QString& done)
{
	m_done = done;
	m_form->hide();
	m_error->hide();
	m_progress->show();
	m_progress->clear();
	actionButton()->hide();
	m_unblock->hide();
	cancelButton()->setText(QStringLiteral("Закрыть"));
	for (const auto& computer : computers())
	{
		const auto online = computer->state() == ComputerControlInterface::State::Connected;
		auto item = new QListWidgetItem(computer->computerName() + (online ? QStringLiteral(" — выполняется…")
																		  : QStringLiteral(" — не в сети, пропущен")),
										m_progress);
		item->setData(Qt::UserRole, online ? computer->computer().hostName() : QString());
		item->setData(Qt::UserRole + 1, computer->computerName());
	}
	QTimer::singleShot(20000, this, [this]() {
		for (int row = 0; row < m_progress->count(); ++row)
		{
			auto item = m_progress->item(row);
			if (item->data(Qt::UserRole).toString().isEmpty() == false)
			{
				item->setText(item->data(Qt::UserRole + 1).toString() +
							  QStringLiteral(" — не ответил (нужна новая версия Veyon)"));
			}
		}
	});
}



void BlockDialog::answered(const QString& host, bool blocked)
{
	for (int row = 0; row < m_progress->count(); ++row)
	{
		auto item = m_progress->item(row);
		if (item->data(Qt::UserRole).toString() == host)
		{
			const auto expected = m_done == QStringLiteral("заблокировано");
			item->setText(item->data(Qt::UserRole + 1).toString() + QStringLiteral(" — ") +
						  (blocked == expected ? m_done : QStringLiteral("не получилось")));
			item->setData(Qt::UserRole, QString());
		}
	}
}
