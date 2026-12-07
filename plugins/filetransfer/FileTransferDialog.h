// SPDX-FileCopyrightText: 2018-2026 Tobias Junghans <tobydox@veyon.io>
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QSet>

#include "CommandDialog.h"

class FileTransferController;
class QLineEdit;
class QProgressBar;
class QRadioButton;

class FileTransferDialog : public CommandDialog
{
	Q_OBJECT
public:
	struct Source
	{
		// где открывать выбор файлов
		QString directory;
		std::function<void(const QString&)> rememberDirectory;
		// готовит передачу выбранных файлов
		std::function<FileTransferController*(const QStringList&)> prepare;
	};

	FileTransferDialog(const Source& source, VeyonMasterInterface& master, const ComputerControlInterfaceList& computers);

	void addFiles(const QStringList& files);

private:
	void showFiles();
	bool check();
	void start();

	Source m_source;
	FileTransferController* m_controller{nullptr};
	QStringList m_files;
	QSet<int> m_failed;

	CommandList* m_list;
	QWidget* m_options;
	QLineEdit* m_directory;
	QRadioButton* m_openFolder;
	QRadioButton* m_openProgram;
	MapTheme::CheckBox* m_overwrite;
	QLabel* m_filesError;
	QLabel* m_directoryError;
	QLabel* m_transferErrors;
	QLabel* m_state;
	QProgressBar* m_progress;
};
