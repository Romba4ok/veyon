// SPDX-License-Identifier: GPL-2.0-or-later
// «Файлы ПК», окно преподавателя: смотреть папки ученика, отправить ему файлы, забрать себе.
// Само ничего не шлёт: запросы выходят сигналом request(), ответы приходят в received().

#pragma once

#include <functional>

#include <QDialog>
#include <QFile>
#include <QQueue>
#include <QVariantMap>

class QLabel;
class QListWidget;
class QProgressBar;
class QPushButton;
class QTableWidget;
class QTimer;

class FileBrowserDialog : public QDialog
{
	Q_OBJECT
public:
	FileBrowserDialog(const QString& computerName, QWidget* parent);

	void start();
	void received(const QVariantMap& reply);

	void open(const QString& path);
	// скачать выделенное в папку на этом компьютере
	void downloadSelected(const QString& folder);
	// отправить файлы и папки в открытую папку ученика
	void upload(const QStringList& localPaths);
	bool isBusy() const
	{
		return m_busy;
	}
	const QString& currentPath() const
	{
		return m_current;
	}

	// вопрос «заменить?»: true — заменить. Подменяется в проверке
	std::function<bool(const QString&)> confirmReplace;

Q_SIGNALS:
	void request(const QVariantMap& data);

protected:
	void closeEvent(QCloseEvent* event) override;
	void dragEnterEvent(QDragEnterEvent* event) override;
	void dropEvent(QDropEvent* event) override;
	void reject() override;

private:
	struct Entry {
		QString name;
		QString path;
		bool directory = false;
		bool link = false;
		qint64 size = 0;
		QString time;
	};
	struct Job {
		enum class Type { List, Get, Put, MakeDir };
		Type type = Type::Get;
		QString remote;
		QString local;
		qint64 size = 0;
		int depth = 0;
	};

	int send(const QString& operation, QVariantMap data);
	void timedOut();
	void showPlaces(const QVariantList& entries);
	void showEntries(const QVariantList& entries, bool truncated);
	void updateButtons();
	// перечитать открытую папку, оставив в строке состояния этот текст
	void refresh(const QString& status);

	void enqueue(const Job& job);
	void addLocal(const QString& local, const QString& remoteFolder, int depth);
	void nextJob();
	void sendChunk();
	void jobReply(const QVariantMap& reply);
	void finishJob(const QString& error = {});
	void finishBatch();
	void cancel();
	// true — заменять; «для всех» запоминается до конца передачи
	bool mayReplace(const QString& name);

	QListWidget* m_places;
	QTableWidget* m_table;
	QLabel* m_path;
	QLabel* m_status;
	QProgressBar* m_progress;
	QPushButton* m_back;
	QPushButton* m_up;
	QPushButton* m_refresh;
	QPushButton* m_download;
	QPushButton* m_sendFiles;
	QPushButton* m_sendFolder;
	QPushButton* m_newFolder;
	QPushButton* m_cancel;
	QTimer* m_deadline;

	QString m_current;
	QStringList m_history;
	QList<Entry> m_entries;
	int m_sequence = 0;
	int m_listSequence = 0;
	int m_jobSequence = 0;

	QQueue<Job> m_jobs;
	Job m_job;
	bool m_busy = false;
	bool m_overwrite = false;
	int m_replaceAll = 0;	// 1 — заменять все, -1 — пропускать все
	QFile m_file;
	qint64 m_offset = 0;
	qint64 m_sent = 0;
	qint64 m_total = 0;
	qint64 m_done = 0;
	int m_files = 0;
	bool m_uploading = false;
	bool m_keepStatus = false;
	QString m_target;
	QStringList m_errors;
};
