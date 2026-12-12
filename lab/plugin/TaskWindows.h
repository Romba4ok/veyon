// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

// Окна вместо консоли PowerShell: ход установки по компьютерам и командная строка.
// Скрипты те же (lab/install.ps1, lab/console.ps1) и работают скрыто.

#include <QDialog>
#include <QHash>
#include <QProcess>

#include "MapTheme.h"

class QHBoxLayout;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QTimer;
class QTreeWidget;
class QTreeWidgetItem;
class QVBoxLayout;

// общий вид: заголовок, содержимое, нижняя строка с итогом и кнопками
class TaskWindow : public QDialog
{
protected:
	TaskWindow(MapTheme::Icon icon, const QString& title, const QString& subtitle, QWidget* parent);

	// PowerShell без своего окна
	static void hideConsole(QProcess& process);

	QVBoxLayout* m_body;
	QHBoxLayout* m_footer;
	QLabel* m_summary;
	QPushButton* m_close;
};


class InstallWindow : public TaskWindow
{
public:
	// hosts — имена для скрипта, names — как ПК называются в списке; идут парами
	InstallWindow(const QString& title, const QStringList& hosts, const QStringList& names, QWidget* parent);
	~InstallWindow() override;

	// arguments — аргументы powershell.exe; скрипт пишет ход в statusFile.
	// Запускается отдельно от Master: если закрыть программу, установка не прервётся
	bool start(const QStringList& arguments, const QString& statusFile);

private:
	void poll();
	void apply(const QString& host, const QString& state, const QString& text);
	void refresh();
	void finish(const QString& problem);
	bool isRunning() const;

	QTreeWidget* m_table;
	QProgressBar* m_progress;
	QLabel* m_details;
	QTimer* m_timer;
	QHash<QString, QTreeWidgetItem*> m_rows;
	QString m_statusFile;
	qint64 m_read = 0;
	void* m_process = nullptr;
	bool m_finished = false;
};


class ConsoleWindow : public TaskWindow
{
public:
	ConsoleWindow(const QString& title, const QString& subtitle, QWidget* parent);

	bool start(const QStringList& arguments);
	void reject() override;

private:
	void read();
	void send();
	void write(const QString& command);
	void setReady(bool ready);
	void append(const QString& text, const QColor& color, bool bold = false);
	bool eventFilter(QObject* watched, QEvent* event) override;

	QProcess m_process;
	QPlainTextEdit* m_output;
	QLineEdit* m_input;
	QPushButton* m_run;
	QByteArray m_buffer;
	QString m_commandFile;
	QStringList m_history;
	int m_historyIndex = 0;
	bool m_ready = false;
};
