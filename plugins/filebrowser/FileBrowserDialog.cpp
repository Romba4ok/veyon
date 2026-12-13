// SPDX-License-Identifier: GPL-2.0-or-later

#include <QCloseEvent>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QMimeData>
#include <QProgressBar>
#include <QPushButton>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include "FileBrowserDialog.h"
#include "FileOps.h"
#include "MapTheme.h"

using MapTheme::Icon;

namespace
{

// столько ждём ответа: дольше одна часть файла по локальной сети не идёт
constexpr int ReplyTimeout = 30 * 1000;
constexpr int MaximumDepth = 20;


QPushButton* button(const QString& text, const char* name, const char* kind = nullptr)
{
	auto result = new QPushButton(text);
	result->setObjectName(QLatin1String(name));
	result->setCursor(Qt::PointingHandCursor);
	result->setAutoDefault(false);
	if (kind)
	{
		result->setProperty("kind", QLatin1String(kind));
	}
	return result;
}


QString readableSize(qint64 size)
{
	if (size < 1024)
	{
		return QStringLiteral("%1 Б").arg(size);
	}
	auto value = double(size) / 1024;
	const char* units[] = {"КБ", "МБ", "ГБ", "ТБ"};
	int unit = 0;
	while (value >= 1024 && unit < 3)
	{
		value /= 1024;
		++unit;
	}
	return QStringLiteral("%1 %2").arg(value, 0, 'f', value < 10 ? 1 : 0).arg(QString::fromUtf8(units[unit]));
}


QString joined(const QString& folder, const QString& name)
{
	return folder.endsWith(QLatin1Char('/')) ? folder + name : folder + QLatin1Char('/') + name;
}

}



FileBrowserDialog::FileBrowserDialog(const QString& computerName, QWidget* parent) :
	QDialog(parent, Qt::Window)
{
	setObjectName(QStringLiteral("fileBrowser"));
	setWindowTitle(QStringLiteral("Файлы — %1").arg(computerName));
	setAcceptDrops(true);
	resize(1040, 700);
	setStyleSheet(MapTheme::resolve(QStringLiteral(
		"#fileBrowser { background: @Background; }"
		"#filePlaces { background: transparent; border: none; outline: 0; font-weight: 600; }"
		"#filePlaces::item { height: 38px; padding-left: 8px; border-radius: 8px; border-left: 3px solid transparent;"
		" color: @TextPrimary; }"
		"#filePlaces::item:hover { background: @Neutral; }"
		"#filePlaces::item:selected { background: @Surface; color: @TextPrimary; border-left: 3px solid @Primary; }"
		"#fileBrowser QLabel[kind=\"page\"] { font-family: Manrope; font-size: 24px; font-weight: 800; }")));

	auto layout = new QHBoxLayout(this);
	layout->setContentsMargins(12, 14, 16, 14);
	layout->setSpacing(16);

	m_places = new QListWidget;
	m_places->setObjectName(QStringLiteral("filePlaces"));
	m_places->setIconSize({20, 20});
	m_places->setFixedWidth(200);
	layout->addWidget(m_places);

	auto main = new QVBoxLayout;
	main->setSpacing(10);
	auto title = new QLabel(computerName);
	title->setTextFormat(Qt::PlainText);
	title->setProperty("kind", QStringLiteral("page"));
	main->addWidget(title);

	auto navigation = new QHBoxLayout;
	m_back = button(QStringLiteral("Назад"), "fileBack");
	m_up = button(QStringLiteral("Вверх"), "fileUp");
	m_refresh = button(QStringLiteral("Обновить"), "fileRefresh");
	m_path = new QLabel;
	m_path->setTextFormat(Qt::PlainText);
	m_path->setProperty("kind", QStringLiteral("muted"));
	m_path->setTextInteractionFlags(Qt::TextSelectableByMouse);
	navigation->addWidget(m_back);
	navigation->addWidget(m_up);
	navigation->addWidget(m_path, 1);
	navigation->addWidget(m_refresh);
	main->addLayout(navigation);

	m_table = new QTableWidget(0, 3);
	m_table->setObjectName(QStringLiteral("fileTable"));
	m_table->setHorizontalHeaderLabels({QStringLiteral("Имя"), QStringLiteral("Размер"), QStringLiteral("Изменён")});
	m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
	m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
	m_table->setSelectionMode(QAbstractItemView::ExtendedSelection);
	m_table->setShowGrid(false);
	m_table->setWordWrap(false);
	m_table->verticalHeader()->hide();
	m_table->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
	m_table->verticalHeader()->setDefaultSectionSize(36);
	m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
	m_table->setColumnWidth(1, 110);
	m_table->setColumnWidth(2, 160);
	main->addWidget(m_table, 1);

	auto progress = new QHBoxLayout;
	m_status = new QLabel(QStringLiteral("Файлы можно перетащить в это окно из проводника"));
	m_status->setObjectName(QStringLiteral("fileStatus"));
	m_status->setTextFormat(Qt::PlainText);
	m_status->setWordWrap(true);
	m_status->setProperty("kind", QStringLiteral("muted"));
	progress->addWidget(m_status, 1);
	m_progress = new QProgressBar;
	m_progress->setFixedWidth(220);
	m_progress->setRange(0, 1000);
	m_progress->hide();
	progress->addWidget(m_progress);
	m_cancel = button(QStringLiteral("Отменить передачу"), "fileCancel", "danger");
	m_cancel->hide();
	progress->addWidget(m_cancel);
	main->addLayout(progress);

	auto actions = new QHBoxLayout;
	m_newFolder = button(QStringLiteral("Новая папка…"), "fileNewFolder");
	m_sendFolder = button(QStringLiteral("Отправить папку…"), "fileSendFolder");
	m_sendFiles = button(QStringLiteral("Отправить файлы…"), "fileSendFiles");
	m_download = button(QStringLiteral("Скачать к себе…"), "fileDownload", "primary");
	actions->addWidget(m_newFolder);
	actions->addStretch();
	actions->addWidget(m_sendFolder);
	actions->addWidget(m_sendFiles);
	actions->addWidget(m_download);
	main->addLayout(actions);
	layout->addLayout(main, 1);

	m_deadline = new QTimer(this);
	m_deadline->setSingleShot(true);
	connect(m_deadline, &QTimer::timeout, this, &FileBrowserDialog::timedOut);

	confirmReplace = [this](const QString& name) { return mayReplace(name); };

	connect(m_places, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
		open(item->data(Qt::UserRole).toString());
	});
	connect(m_table, &QTableWidget::itemSelectionChanged, this, &FileBrowserDialog::updateButtons);
	connect(m_table, &QTableWidget::cellDoubleClicked, this, [this](int row) {
		if (row < m_entries.size() && m_entries.at(row).directory)
		{
			open(m_entries.at(row).path);
		}
	});
	connect(m_back, &QPushButton::clicked, this, [this]() {
		if (m_history.size() > 1)
		{
			m_history.removeLast();
			const auto previous = m_history.takeLast();
			open(previous);
		}
	});
	connect(m_up, &QPushButton::clicked, this, [this]() { open(QFileInfo(m_current).path()); });
	connect(m_refresh, &QPushButton::clicked, this, [this]() {
		if (m_current.isEmpty())
		{
			start();
		}
		else
		{
			open(m_current);
		}
	});
	connect(m_cancel, &QPushButton::clicked, this, [this]() {
		cancel();
		refresh(QStringLiteral("Передача отменена"));
	});
	connect(m_download, &QPushButton::clicked, this, [this]() {
		static QString last;
		const auto folder = QFileDialog::getExistingDirectory(this, QStringLiteral("Куда сохранить"), last);
		if (folder.isEmpty() == false)
		{
			last = folder;
			downloadSelected(folder);
		}
	});
	connect(m_sendFiles, &QPushButton::clicked, this, [this]() {
		upload(QFileDialog::getOpenFileNames(this, QStringLiteral("Что отправить")));
	});
	connect(m_sendFolder, &QPushButton::clicked, this, [this]() {
		const auto folder = QFileDialog::getExistingDirectory(this, QStringLiteral("Какую папку отправить"));
		if (folder.isEmpty() == false)
		{
			upload({folder});
		}
	});
	connect(m_newFolder, &QPushButton::clicked, this, [this]() {
		const auto name = QInputDialog::getText(this, windowTitle(), QStringLiteral("Название папки:")).trimmed();
		if (name.isEmpty())
		{
			return;
		}
		if (FileOps::isSafeName(name) == false)
		{
			QMessageBox::warning(this, windowTitle(), QStringLiteral("Такое название папке дать нельзя."));
			return;
		}
		enqueue({Job::Type::MakeDir, joined(m_current, name), {}, 0, 0});
	});

	updateButtons();
}



void FileBrowserDialog::start()
{
	m_status->setText(QStringLiteral("Соединение с компьютером…"));
	m_listSequence = send(QStringLiteral("roots"), {});
}



int FileBrowserDialog::send(const QString& operation, QVariantMap data)
{
	++m_sequence;
	data.insert(QStringLiteral("seq"), m_sequence);
	data.insert(QStringLiteral("op"), operation);
	m_deadline->start(ReplyTimeout);
	Q_EMIT request(data);
	return m_sequence;
}



void FileBrowserDialog::timedOut()
{
	m_listSequence = 0;
	cancel();
	m_status->setText(QStringLiteral("Компьютер не отвечает. Проверьте, что он включён, ученик вошёл в Windows "
									 "и на нём обновлён Veyon."));
}



void FileBrowserDialog::open(const QString& path)
{
	if (path.isEmpty())
	{
		return;
	}
	m_listSequence = send(QStringLiteral("list"), {{QStringLiteral("path"), path}});
}



void FileBrowserDialog::received(const QVariantMap& reply)
{
	const auto sequence = reply.value(QStringLiteral("seq")).toInt();
	const auto error = reply.value(QStringLiteral("error")).toString();

	if (sequence && sequence == m_listSequence)
	{
		m_listSequence = 0;
		if (error.isEmpty() == false)
		{
			m_status->setText(error);
		}
		else if (reply.value(QStringLiteral("op")).toString() == QStringLiteral("roots"))
		{
			showPlaces(reply.value(QStringLiteral("entries")).toList());
		}
		else
		{
			const auto path = reply.value(QStringLiteral("path")).toString();
			m_current = path;
			if (m_history.isEmpty() || m_history.last() != path)
			{
				m_history.append(path);
			}
			showEntries(reply.value(QStringLiteral("entries")).toList(), reply.value(QStringLiteral("truncated")).toBool());
		}
	}
	else if (sequence && sequence == m_jobSequence)
	{
		m_jobSequence = 0;
		jobReply(reply);
	}
	else
	{
		return;
	}

	if (m_listSequence == 0 && m_jobSequence == 0)
	{
		m_deadline->stop();
	}
	updateButtons();
}



void FileBrowserDialog::showPlaces(const QVariantList& entries)
{
	m_places->clear();
	for (const auto& value : entries)
	{
		const auto map = value.toMap();
		const auto name = map.value(QStringLiteral("n")).toString();
		auto item = new QListWidgetItem(MapTheme::icon(name.startsWith(QStringLiteral("Диск")) ? Icon::Monitor : Icon::Folder,
													   MapTheme::ActionFill), name, m_places);
		item->setData(Qt::UserRole, map.value(QStringLiteral("p")).toString());
	}
	m_status->setText(QStringLiteral("Файлы можно перетащить в это окно из проводника"));
	if (m_places->count())
	{
		m_places->setCurrentRow(0);
		open(m_places->item(0)->data(Qt::UserRole).toString());
	}
}



void FileBrowserDialog::showEntries(const QVariantList& entries, bool truncated)
{
	m_entries.clear();
	m_table->setRowCount(int(entries.size()));
	for (int row = 0; row < entries.size(); ++row)
	{
		const auto map = entries.at(row).toMap();
		const Entry item{map.value(QStringLiteral("n")).toString(), map.value(QStringLiteral("p")).toString(),
						 map.value(QStringLiteral("d")).toBool(), map.value(QStringLiteral("l")).toBool(),
						 map.value(QStringLiteral("s")).toLongLong(), map.value(QStringLiteral("t")).toString()};
		m_entries.append(item);

		auto name = new QTableWidgetItem(MapTheme::icon(item.directory ? Icon::Folder : Icon::Window,
														item.directory ? MapTheme::ActionFill : MapTheme::TextSecondary),
										 item.name);
		name->setToolTip(item.name);
		m_table->setItem(row, 0, name);
		m_table->setItem(row, 1, new QTableWidgetItem(item.directory ? QString() : readableSize(item.size)));
		m_table->setItem(row, 2, new QTableWidgetItem(item.time));
	}
	m_table->clearSelection();
	// слева подсвечена та папка, что открыта; внутри неё — ничего
	m_places->setCurrentRow(-1);
	for (int row = 0; row < m_places->count(); ++row)
	{
		if (m_places->item(row)->data(Qt::UserRole).toString() == m_current)
		{
			m_places->setCurrentRow(row);
		}
	}
	m_path->setText(QDir::toNativeSeparators(m_current));
	if (m_keepStatus)
	{
		m_keepStatus = false;
	}
	else if (m_busy == false)
	{
		m_status->setText(truncated ? QStringLiteral("Показаны первые %1 файлов").arg(entries.size()) :
						  entries.isEmpty() ? QStringLiteral("Папка пуста. Файлы можно перетащить в это окно") :
											  QStringLiteral("Файлов и папок: %1").arg(entries.size()));
	}
}



void FileBrowserDialog::updateButtons()
{
	const auto open = m_current.isEmpty() == false;
	m_back->setEnabled(m_history.size() > 1);
	m_up->setEnabled(open && QFileInfo(m_current).path() != m_current && QDir(m_current).isRoot() == false);
	m_refresh->setEnabled(true);
	m_download->setEnabled(m_busy == false && m_table->selectionModel()->hasSelection());
	m_sendFiles->setEnabled(m_busy == false && open);
	m_sendFolder->setEnabled(m_busy == false && open);
	m_newFolder->setEnabled(m_busy == false && open);
	m_cancel->setVisible(m_busy);
	m_progress->setVisible(m_busy);
}



void FileBrowserDialog::downloadSelected(const QString& folder)
{
	if (m_busy || folder.isEmpty())
	{
		return;
	}
	const auto rows = m_table->selectionModel()->selectedRows();
	m_target = folder;
	m_uploading = false;
	for (const auto& index : rows)
	{
		if (index.row() >= m_entries.size())
		{
			continue;
		}
		const auto& item = m_entries.at(index.row());
		// имя прислал ученический ПК: чужие разделители пути увели бы файл из выбранной папки
		if (FileOps::isSafeName(item.name) == false)
		{
			m_errors.append(QStringLiteral("%1: такое имя сохранить нельзя").arg(item.name));
			continue;
		}
		const auto local = joined(folder, item.name);
		if (item.directory)
		{
			if (item.link == false)
			{
				QDir().mkpath(local);
				m_jobs.enqueue({Job::Type::List, item.path, local, 0, 0});
			}
		}
		else
		{
			m_total += item.size;
			m_jobs.enqueue({Job::Type::Get, item.path, local, item.size, 0});
		}
	}
	if (m_busy == false)
	{
		nextJob();
	}
}



void FileBrowserDialog::addLocal(const QString& local, const QString& remoteFolder, int depth)
{
	const QFileInfo info(local);
	if (info.exists() == false || (info.isShortcut() == false && info.isSymLink() && info.isDir()))
	{
		return;
	}
	const auto remote = joined(remoteFolder, info.fileName());
	if (info.isDir() && info.isShortcut() == false)
	{
		if (depth >= MaximumDepth)
		{
			return;
		}
		m_jobs.enqueue({Job::Type::MakeDir, remote, {}, 0, 0});
		const auto items = QDir(local).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot, QDir::DirsFirst);
		for (const auto& item : items)
		{
			addLocal(item.absoluteFilePath(), remote, depth + 1);
		}
		return;
	}
	const auto size = QFile(local).size();
	m_total += size;
	m_jobs.enqueue({Job::Type::Put, remote, local, size, 0});
}



void FileBrowserDialog::upload(const QStringList& localPaths)
{
	if (m_busy || m_current.isEmpty() || localPaths.isEmpty())
	{
		return;
	}
	m_uploading = true;
	for (const auto& path : localPaths)
	{
		addLocal(path, m_current, 0);
	}
	if (m_busy == false)
	{
		nextJob();
	}
}



void FileBrowserDialog::enqueue(const Job& job)
{
	m_jobs.enqueue(job);
	if (m_busy == false)
	{
		m_uploading = true;
		nextJob();
	}
}



void FileBrowserDialog::nextJob()
{
	if (m_jobs.isEmpty())
	{
		finishBatch();
		return;
	}

	m_busy = true;
	m_job = m_jobs.dequeue();
	m_offset = 0;
	m_overwrite = false;
	updateButtons();

	const QVariantMap path{{QStringLiteral("path"), m_job.remote}};
	const auto name = QFileInfo(m_job.remote).fileName();
	switch (m_job.type)
	{
	case Job::Type::List:
		m_jobSequence = send(QStringLiteral("list"), path);
		break;
	case Job::Type::MakeDir:
		m_jobSequence = send(QStringLiteral("mkdir"), path);
		break;
	case Job::Type::Get:
		m_status->setText(QStringLiteral("Скачивается: %1").arg(name));
		if (QFileInfo::exists(m_job.local) && confirmReplace(QFileInfo(m_job.local).fileName()) == false)
		{
			m_done += m_job.size;
			nextJob();
			return;
		}
		m_file.setFileName(m_job.local + FileOps::PartSuffix);
		if (m_file.open(QIODevice::WriteOnly | QIODevice::Truncate) == false)
		{
			finishJob(QStringLiteral("%1: %2").arg(name, m_file.errorString()));
			return;
		}
		m_jobSequence = send(QStringLiteral("read"), {{QStringLiteral("path"), m_job.remote}, {QStringLiteral("offset"), 0}});
		break;
	case Job::Type::Put:
		m_status->setText(QStringLiteral("Отправляется: %1").arg(name));
		m_file.setFileName(m_job.local);
		if (m_file.open(QIODevice::ReadOnly) == false)
		{
			finishJob(QStringLiteral("%1: %2").arg(name, m_file.errorString()));
			return;
		}
		sendChunk();
		break;
	}
}



void FileBrowserDialog::sendChunk()
{
	const auto data = m_file.read(FileOps::ChunkSize);
	m_sent = data.size();
	m_jobSequence = send(QStringLiteral("write"), {{QStringLiteral("path"), m_job.remote},
												   {QStringLiteral("offset"), m_offset},
												   {QStringLiteral("data"), data},
												   {QStringLiteral("last"), m_file.atEnd()},
												   {QStringLiteral("overwrite"), m_overwrite}});
}



void FileBrowserDialog::jobReply(const QVariantMap& reply)
{
	const auto error = reply.value(QStringLiteral("error")).toString();
	const auto name = QFileInfo(m_job.remote).fileName();

	if (error.isEmpty() == false)
	{
		if (m_job.type == Job::Type::Put && reply.value(QStringLiteral("exists")).toBool() && m_overwrite == false)
		{
			if (confirmReplace(name))
			{
				m_overwrite = true;
				m_offset = 0;
				m_file.seek(0);
				sendChunk();
			}
			else
			{
				m_done += m_job.size;
				m_file.close();
				nextJob();
			}
			return;
		}
		finishJob(QStringLiteral("%1: %2").arg(name, error));
		return;
	}

	switch (m_job.type)
	{
	case Job::Type::List:
	{
		const auto entries = reply.value(QStringLiteral("entries")).toList();
		for (const auto& value : entries)
		{
			const auto map = value.toMap();
			const auto child = map.value(QStringLiteral("n")).toString();
			if (FileOps::isSafeName(child) == false)
			{
				m_errors.append(QStringLiteral("%1: такое имя сохранить нельзя").arg(child));
				continue;
			}
			const auto local = joined(m_job.local, child);
			const auto remote = map.value(QStringLiteral("p")).toString();
			const auto size = map.value(QStringLiteral("s")).toLongLong();
			if (map.value(QStringLiteral("d")).toBool() == false)
			{
				m_total += size;
				m_jobs.enqueue({Job::Type::Get, remote, local, size, 0});
			}
			else if (map.value(QStringLiteral("l")).toBool() == false && m_job.depth < MaximumDepth)
			{
				QDir().mkpath(local);
				m_jobs.enqueue({Job::Type::List, remote, local, 0, m_job.depth + 1});
			}
		}
		nextJob();
		break;
	}
	case Job::Type::MakeDir:
		nextJob();
		break;
	case Job::Type::Get:
	{
		const auto data = reply.value(QStringLiteral("data")).toByteArray();
		const auto eof = reply.value(QStringLiteral("eof")).toBool();
		if (data.size() > FileOps::ChunkSize || (data.isEmpty() && eof == false) || m_file.write(data) != data.size())
		{
			finishJob(QStringLiteral("%1: не удалось сохранить").arg(name));
			return;
		}
		m_offset += data.size();
		m_done += data.size();
		m_progress->setValue(m_total ? int(std::min(m_done, m_total) * 1000 / m_total) : 0);
		if (eof == false)
		{
			m_jobSequence = send(QStringLiteral("read"), {{QStringLiteral("path"), m_job.remote},
														  {QStringLiteral("offset"), m_offset}});
			return;
		}
		m_file.close();
		QFile::remove(m_job.local);
		if (m_file.rename(m_job.local) == false)
		{
			finishJob(QStringLiteral("%1: %2").arg(name, m_file.errorString()));
			return;
		}
		++m_files;
		nextJob();
		break;
	}
	case Job::Type::Put:
		m_offset += m_sent;
		m_done += m_sent;
		m_progress->setValue(m_total ? int(std::min(m_done, m_total) * 1000 / m_total) : 0);
		if (m_file.atEnd() == false)
		{
			sendChunk();
			return;
		}
		m_file.close();
		++m_files;
		nextJob();
		break;
	}
}



void FileBrowserDialog::finishJob(const QString& error)
{
	if (error.isEmpty() == false)
	{
		m_errors.append(error);
	}
	if (m_file.isOpen())
	{
		m_file.close();
	}
	// недокачанный кусок не нужен
	if (m_job.type == Job::Type::Get)
	{
		QFile::remove(m_job.local + FileOps::PartSuffix);
	}
	nextJob();
}



void FileBrowserDialog::finishBatch()
{
	const auto worked = m_busy || m_errors.isEmpty() == false;
	m_busy = false;
	if (worked)
	{
		auto text = m_uploading ? QStringLiteral("Готово: отправлено файлов — %1").arg(m_files) :
								  QStringLiteral("Готово: скачано файлов — %1 в %2").arg(m_files)
									  .arg(QDir::toNativeSeparators(m_target));
		if (m_errors.isEmpty() == false)
		{
			text += QStringLiteral("\nНе получилось (%1): %2").arg(m_errors.size())
						.arg(m_errors.mid(0, 3).join(QStringLiteral("; ")));
		}
		m_status->setText(text);
		if (m_uploading)
		{
			refresh(text);
		}
	}
	m_errors.clear();
	m_files = 0;
	m_total = 0;
	m_done = 0;
	m_replaceAll = 0;
	m_progress->setValue(0);
	updateButtons();
}



void FileBrowserDialog::refresh(const QString& status)
{
	m_status->setText(status);
	m_keepStatus = true;
	open(m_current);
}



void FileBrowserDialog::cancel()
{
	if (m_busy == false)
	{
		return;
	}
	const auto uploading = m_job.type == Job::Type::Put;
	const auto downloading = m_job.type == Job::Type::Get;
	m_jobs.clear();
	m_jobSequence = 0;
	m_busy = false;
	if (m_file.isOpen())
	{
		m_file.close();
	}
	if (downloading)
	{
		QFile::remove(m_job.local + FileOps::PartSuffix);
	}
	if (uploading)
	{
		send(QStringLiteral("cancel"), {{QStringLiteral("path"), m_job.remote}});
		m_deadline->stop();
	}
	m_errors.clear();
	m_files = 0;
	m_total = 0;
	m_done = 0;
	m_replaceAll = 0;
	updateButtons();
}



bool FileBrowserDialog::mayReplace(const QString& name)
{
	if (m_replaceAll)
	{
		return m_replaceAll > 0;
	}
	// пока ждём ответа человека, компьютер не «молчит»
	m_deadline->stop();
	QMessageBox box(QMessageBox::Question, windowTitle(), QStringLiteral("«%1» уже есть. Заменить?").arg(name),
					QMessageBox::Yes | QMessageBox::No | QMessageBox::YesToAll | QMessageBox::NoToAll, this);
	box.setTextFormat(Qt::PlainText);
	box.button(QMessageBox::Yes)->setText(QStringLiteral("Заменить"));
	box.button(QMessageBox::No)->setText(QStringLiteral("Пропустить"));
	box.button(QMessageBox::YesToAll)->setText(QStringLiteral("Заменить все"));
	box.button(QMessageBox::NoToAll)->setText(QStringLiteral("Пропустить все"));
	box.setDefaultButton(QMessageBox::No);
	const auto answer = box.exec();
	m_replaceAll = answer == QMessageBox::YesToAll ? 1 : answer == QMessageBox::NoToAll ? -1 : 0;
	return answer == QMessageBox::Yes || answer == QMessageBox::YesToAll;
}



void FileBrowserDialog::reject()
{
	close();
}



void FileBrowserDialog::closeEvent(QCloseEvent* event)
{
	if (m_busy && QMessageBox::question(this, windowTitle(), QStringLiteral("Передача не закончена. Прервать и закрыть?"))
					  != QMessageBox::Yes)
	{
		event->ignore();
		return;
	}
	cancel();
	m_deadline->stop();
	QDialog::closeEvent(event);
}



void FileBrowserDialog::dragEnterEvent(QDragEnterEvent* event)
{
	if (event->mimeData()->hasUrls() && m_busy == false && m_current.isEmpty() == false)
	{
		event->acceptProposedAction();
	}
}



void FileBrowserDialog::dropEvent(QDropEvent* event)
{
	QStringList paths;
	const auto urls = event->mimeData()->urls();
	for (const auto& url : urls)
	{
		if (url.isLocalFile())
		{
			paths.append(url.toLocalFile());
		}
	}
	upload(paths);
}
