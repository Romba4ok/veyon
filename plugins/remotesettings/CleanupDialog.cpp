// SPDX-License-Identifier: GPL-2.0-or-later

#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

#include "CleanupDialog.h"
#include "RemoteSettingsDialog.h"
#include "RemoteSettingsManager.h"


CleanupDialog::CleanupDialog(RemoteSettingsManager& manager, VeyonMasterInterface& master,
							 const ComputerControlInterfaceList& computers) :
	CommandDialog(MapTheme::Icon::Refresh, QStringLiteral("Навести порядок"),
				  QStringLiteral("Навести порядок (%1)").arg(computers.size()), master, computers),
	m_manager(manager)
{
	setSubtitle(QStringLiteral("После пары: подготовить компьютеры для следующей группы"));

	m_options = new QWidget;
	auto options = new QVBoxLayout(m_options);
	options->setContentsMargins(0, 0, 0, 0);
	options->setSpacing(8);
	const auto option = [options](const QString& text, const char* name, bool checked) {
		auto box = new MapTheme::CheckBox;
		box->setObjectName(QString::fromLatin1(name));
		box->setText(text);
		box->setChecked(checked);
		options->addWidget(box);
		return box;
	};
	m_programs = option(QStringLiteral("Закрыть все программы и окна"), "cleanPrograms", false);
	m_signOut = option(QStringLiteral("Выйти из аккаунтов и сайтов в браузерах"), "cleanSignOut", false);
	m_passwords = option(QStringLiteral("Удалить сохранённые в браузерах пароли"), "cleanPasswords", false);
	m_wallpaper = option(QStringLiteral("Вернуть стандартные обои Windows"), "cleanWallpaper", false);

	auto hint = new QLabel(QStringLiteral("Несохранённые работы учеников пропадут. Файлы на компьютерах не удаляются."));
	hint->setProperty("kind", QStringLiteral("muted"));
	hint->setWordWrap(true);
	options->addWidget(hint);

	const auto offline = std::count_if(computers.cbegin(), computers.cend(), [](const ComputerControlInterface::Pointer& computer) {
		return RemoteSettingsManager::isOnline(computer) == false;
	});
	if (offline)
	{
		m_later = option(QStringLiteral("Выключенным (%1) выполнить, когда включатся (в течение суток)").arg(offline),
						 "cleanLater", false);
	}
	body()->addWidget(m_options);

	m_progress = new QListWidget;
	m_progress->setObjectName(QStringLiteral("cleanProgress"));
	m_progress->setSelectionMode(QAbstractItemView::NoSelection);
	m_progress->setMinimumHeight(220);
	m_progress->hide();
	body()->addWidget(m_progress);
	m_error = addError(body(), "cleanError");

	actionButton()->setProperty("kind", QStringLiteral("destructive"));
	// выключенные компьютеры принимаются, только если их отложили
	needsConnection = m_later == nullptr;
	validate = [this]() { return check(); };
	confirmed = [this]() { run(); };
	connect(&m_manager, &RemoteSettingsManager::historyChanged, this, [this]() { showProgress(); });

	if (currentUserIsAdministrator() == false)
	{
		actionButton()->setEnabled(false);
		showError(m_error, QStringLiteral("Это может только администратор этого компьютера."));
	}
}



bool CleanupDialog::check()
{
	m_error->hide();
	if (m_programs->isChecked() == false && m_signOut->isChecked() == false && m_passwords->isChecked() == false &&
		m_wallpaper->isChecked() == false)
	{
		showError(m_error, QStringLiteral("Отметьте, что сделать."));
		return false;
	}
	const auto online = std::any_of(computers().cbegin(), computers().cend(), [](const ComputerControlInterface::Pointer& computer) {
		return RemoteSettingsManager::isOnline(computer);
	});
	if (online == false && (m_later == nullptr || m_later->isChecked() == false))
	{
		showError(m_error, QStringLiteral("Ни один из этих ПК не в сети."));
		return false;
	}
	return true;
}



void CleanupDialog::run()
{
	QJsonArray list;
	const auto add = [&list](const QCheckBox* box, const char* id, const QString& value) {
		if (box->isChecked())
		{
			list.append(QJsonObject{{QStringLiteral("id"), QString::fromLatin1(id)},
									{QStringLiteral("value"), value},
									{QStringLiteral("title"), box->text()}});
		}
	};
	// программы закрываются первыми: открытый браузер держит свои файлы
	add(m_programs, "clean.programs", {});
	add(m_signOut, "clean.signout", {});
	add(m_passwords, "clean.passwords", {});
	add(m_wallpaper, "desk.wallpaper", QStringLiteral("default"));

	m_options->hide();
	m_progress->show();
	actionButton()->hide();
	cancelButton()->setText(QStringLiteral("Закрыть"));

	m_batch = QUuid::createUuid();
	for (const auto& computer : computers())
	{
		auto item = new QListWidgetItem(computer->computerName(), m_progress);
		const auto host = computer->computer().hostName();
		item->setData(Qt::UserRole, host);
		item->setData(Qt::UserRole + 1, computer->computerName());
		if (RemoteSettingsManager::isOnline(computer))
		{
			m_expected.insert(host, int(list.size()));
			item->setText(computer->computerName() + QStringLiteral(" — выполняется…"));
		}
		else if (m_later && m_later->isChecked())
		{
			// всем пользователям компьютера, а не только вошедшему
			m_manager.postpone(computer, list, QStringLiteral("all"), 24);
			item->setText(computer->computerName() + QStringLiteral(" — выполнится, когда включится"));
		}
		else
		{
			item->setText(computer->computerName() + QStringLiteral(" — не в сети, пропущен"));
		}
	}
	for (const auto& computer : computers())
	{
		if (m_expected.contains(computer->computer().hostName()))
		{
			m_manager.apply(computer, list, QStringLiteral("all"), m_batch);
		}
	}
	showProgress();
}



void CleanupDialog::showProgress()
{
	const auto& history = m_manager.history();
	for (int row = 0; row < m_progress->count(); ++row)
	{
		auto item = m_progress->item(row);
		const auto host = item->data(Qt::UserRole).toString();
		if (m_expected.contains(host) == false)
		{
			continue;
		}
		int answers = 0;
		QStringList problems;
		for (const auto& value : history)
		{
			const auto entry = value.toObject();
			if (entry.value(QStringLiteral("batch")).toString() != m_batch.toString() ||
				entry.value(QStringLiteral("host")).toString() != host)
			{
				continue;
			}
			++answers;
			const auto message = entry.value(QStringLiteral("message")).toString();
			if (entry.value(QStringLiteral("ok")).toBool() == false && problems.contains(message) == false)
			{
				problems.append(message);
			}
		}
		if (answers >= m_expected.value(host))
		{
			item->setText(item->data(Qt::UserRole + 1).toString() + QStringLiteral(" — ") +
						  (problems.isEmpty() ? QStringLiteral("готово") : problems.join(QStringLiteral("; "))));
		}
	}
}
