// SPDX-License-Identifier: GPL-2.0-or-later
// Список программ, установленных на выбранных компьютерах, с поиском. Компьютеры спрашивает lab.dll:
// окно находит его среди загруженных плагинов, поэтому один и тот же список работает в разных DLL.

#pragma once

#include <functional>

#include <QMap>
#include <QSet>
#include <QWidget>

#include "ComputerControlInterface.h"

class QLabel;
class QLineEdit;
class QListWidget;
class QTimer;

class ProgramPicker : public QWidget
{
	Q_OBJECT
public:
	explicit ProgramPicker(const ComputerControlInterfaceList& computers, QWidget* parent = nullptr);

	std::function<void(const QString& name, const QString& path)> picked;

public Q_SLOTS:
	// programs — строки «название\tпуть к .exe»
	void receive(const QString& host, const QStringList& programs);

private:
	struct Program {
		QString path;
		QSet<QString> hosts;
	};

	void refresh();

	QMap<QString, Program> m_programs;	// по названию, в порядке алфавита
	QSet<QString> m_expected;
	QSet<QString> m_answered;
	QLineEdit* m_search;
	QListWidget* m_list;
	QLabel* m_status;
	QTimer* m_timeout;
};
