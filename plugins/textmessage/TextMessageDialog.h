// SPDX-FileCopyrightText: 2017-2026 Tobias Junghans <tobydox@veyon.io>
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "CommandDialog.h"

class QGridLayout;
class QLineEdit;
class QTextEdit;

class TextMessageDialog : public CommandDialog
{
	Q_OBJECT
public:
	TextMessageDialog(VeyonMasterInterface& master, const ComputerControlInterfaceList& computers);

	// то, что уходит на компьютеры (разметка, как и раньше)
	QString message() const;
	QString title() const;

private:
	QStringList templates() const;
	void setTemplates(const QStringList& templates);
	void showTemplates();
	void removeTemplate(const QString& text);

	QLineEdit* m_title;
	QTextEdit* m_text;
	QGridLayout* m_templates;
};
