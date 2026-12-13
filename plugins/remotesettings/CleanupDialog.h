// SPDX-License-Identifier: GPL-2.0-or-later
// «Навести порядок» — кнопка на панели команд: после пары закрыть программы учеников, выйти из их
// аккаунтов в браузерах и вернуть обои. Выполняет тот же сценарий, что и «Панель управления».

#pragma once

#include <QHash>
#include <QUuid>

#include "CommandDialog.h"

class QCheckBox;
class RemoteSettingsManager;

class CleanupDialog : public CommandDialog
{
public:
	CleanupDialog(RemoteSettingsManager& manager, VeyonMasterInterface& master,
				  const ComputerControlInterfaceList& computers);

private:
	bool check();
	void run();
	void showProgress();

	RemoteSettingsManager& m_manager;
	QCheckBox* m_programs;
	QCheckBox* m_signOut;
	QCheckBox* m_passwords;
	QCheckBox* m_wallpaper;
	QCheckBox* m_later = nullptr;
	QWidget* m_options;
	QListWidget* m_progress;
	QLabel* m_error;

	QUuid m_batch;
	// сколько действий отправлено на компьютер: пока в журнале меньше ответов, он ещё выполняет
	QHash<QString, int> m_expected;
};
