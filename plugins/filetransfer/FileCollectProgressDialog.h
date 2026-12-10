// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QElapsedTimer>
#include <QPointer>
#include <QTimer>

#include "CommandDialog.h"

class FileCollectController;
class QProgressBar;
class QPropertyAnimation;
class QTreeWidget;
class QTreeWidgetItem;

// ход сбора и его итог. Не мешает работать: окно можно скрыть, сбор продолжится
class FileCollectProgressDialog : public CommandDialog
{
	Q_OBJECT
public:
	FileCollectProgressDialog(FileCollectController& controller, VeyonMasterInterface& master,
							  const ComputerControlInterfaceList& computers);

	void start();

private:
	struct Row {
		ComputerControlInterface::Pointer computer;
		QTreeWidgetItem* item = nullptr;
		bool active = false;	// участвует в текущем запуске
		bool failed = false;	// есть смысл повторить
		bool finished = false;
		QString status;
		QStringList problems;
		int progress = 0;
		// накоплено прошлыми запусками и всего
		int earlierFiles = 0;
		qint64 earlierBytes = 0;
		int files = 0;
		qint64 bytes = 0;
		int skipped = 0;
		int existing = 0;
	};

	void run(const ComputerControlInterfaceList& computers);
	void retry();
	void refresh();
	void showResult();
	void updateRow(Row& row);
	// цвет полосы по итогу: "success", "error" или пусто (идёт)
	void setResult(const QString& result);
	ComputerControlInterfaceList failedComputers() const;

	// контроллер удаляет выключение функции (в том числе при закрытии Master)
	QPointer<FileCollectController> m_controller;
	QList<Row> m_rows;
	QLabel* m_stats;
	QProgressBar* m_bar;
	QPropertyAnimation* m_animation;
	QTreeWidget* m_list;
	QLabel* m_note;
	QPushButton* m_stop;
	QPushButton* m_retry;
	QTimer m_timer;
	QElapsedTimer m_elapsed;
	qint64 m_duration = 0;
	qint64 m_earlierDuration = 0;
	// прошлые отсчёты для скорости
	QList<std::pair<qint64, qint64>> m_samples;
	bool m_running = false;
	bool m_stopped = false;
};
