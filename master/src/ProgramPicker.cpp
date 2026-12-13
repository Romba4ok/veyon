// SPDX-License-Identifier: GPL-2.0-or-later

#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QTimer>
#include <QVBoxLayout>

#include "PluginManager.h"
#include "ProgramPicker.h"
#include "VeyonCore.h"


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
	const auto choose = [this](const QListWidgetItem* item) {
		if (picked && item)
		{
			picked(item->data(Qt::UserRole + 1).toString(), item->data(Qt::UserRole).toString());
		}
	};
	connect(m_list, &QListWidget::itemClicked, this, choose);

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



void ProgramPicker::refresh()
{
	const auto needle = m_search->text().trimmed();
	m_list->clear();
	for (auto it = m_programs.constBegin(); it != m_programs.constEnd(); ++it)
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

	const auto left = m_expected.size() - m_answered.size();
	m_status->setText(m_expected.isEmpty() ? QStringLiteral("Компьютеры не в сети: список программ не получить, введите вручную.")
					  : left == 0		   ? QStringLiteral("Нажмите на программу, чтобы добавить её.")
					  : m_timeout->isActive()
						  ? QStringLiteral("Собираю список программ… осталось компьютеров: %1").arg(left)
						  : QStringLiteral("Не ответили компьютеры: %1 (там нужна новая версия Veyon).").arg(left));
}
