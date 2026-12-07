// SPDX-License-Identifier: GPL-2.0-or-later
// Окна «Открыть сайт» и «Запустить приложение»: поле, недавние и сохранённые пресеты Veyon.

#pragma once

#include <QJsonArray>

#include "CommandDialog.h"
#include "DesktopServiceObject.h"

class QLineEdit;
class QPlainTextEdit;

class ServiceDialog : public CommandDialog
{
public:
	struct Presets
	{
		// все пресеты (из Configurator и свои)
		std::function<QJsonArray()> all;
		std::function<void(const QString& name, const QString& value)> save;
		// чужие (из Configurator) не удаляются
		std::function<void(const QString& uid)> remove;
	};

	ServiceDialog(DesktopServiceObject::Type type, const Presets& presets,
				  VeyonMasterInterface& master, const ComputerControlInterfaceList& computers);

	// проверенное значение; приложения — по одному на строку, без пустых
	QString value() const;

private:
	bool isWebsite() const
	{
		return m_type == DesktopServiceObject::Type::Website;
	}

	QString historyKey() const;
	bool check();
	void setText(const QString& text);
	void showSaved();

	const DesktopServiceObject::Type m_type;
	const Presets m_presets;
	QLineEdit* m_address{nullptr};
	QPlainTextEdit* m_apps{nullptr};
	QLabel* m_error{nullptr};
	CommandList* m_saved{nullptr};
};
