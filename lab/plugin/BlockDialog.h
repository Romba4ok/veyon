// SPDX-License-Identifier: GPL-2.0-or-later
// Окно «Блокировка»: какие сайты и программы закрыть на уроке и на сколько.

#pragma once

#include <functional>

#include "CommandDialog.h"

class QCheckBox;
class QComboBox;
class QPlainTextEdit;

class BlockDialog : public CommandDialog
{
public:
	BlockDialog(VeyonMasterInterface& master, const ComputerControlInterfaceList& computers);

	// отправка команд — дело плагина
	std::function<void(const QStringList& sites, const QStringList& programs, int minutes, bool closeBrowsers)> block;
	std::function<void()> unblock;
	// ответ компьютера: закрыто ли что-нибудь сейчас
	void answered(const QString& host, bool blocked);

private:
	void waitFor(const QString& done);

	QPlainTextEdit* m_sites;
	QPlainTextEdit* m_programs;
	QComboBox* m_duration;
	QCheckBox* m_closeBrowsers;
	QPushButton* m_unblock;
	QWidget* m_form;
	QListWidget* m_progress;
	QLabel* m_error;
	QString m_done;
};
