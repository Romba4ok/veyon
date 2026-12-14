// SPDX-License-Identifier: GPL-2.0-or-later

#include <QCloseEvent>
#include <QDesktopServices>
#include <QMenu>
#include <QPlainTextEdit>
#include <QShortcut>
#include <QStringConverter>
#include <QUrl>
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
// копирование папки на самом ПК идёт долго
constexpr int ActionTimeout = 10 * 60 * 1000;
// больше во встроенном редакторе не открывается
constexpr qint64 MaximumTextSize = 1024 * 1024;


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


// эти открываются своей программой; всё, что может запуститься (exe, bat, js, py, ярлыки…), — никогда
bool isDocument(const QString& name)
{
	static const QStringList Safe{
		QStringLiteral("docx"), QStringLiteral("xlsx"), QStringLiteral("pptx"), QStringLiteral("odt"),
		QStringLiteral("ods"), QStringLiteral("odp"), QStringLiteral("pdf"), QStringLiteral("png"),
		QStringLiteral("jpg"), QStringLiteral("jpeg"), QStringLiteral("gif"), QStringLiteral("bmp"),
		QStringLiteral("webp"), QStringLiteral("mp3"), QStringLiteral("wav"), QStringLiteral("mp4"),
		QStringLiteral("avi"), QStringLiteral("mkv")};
	return Safe.contains(QFileInfo(name).suffix().toLower());
}


// простой редактор: сохраняет в той же кодировке и с теми же переводами строк
class TextEditor : public QDialog
{
public:
	TextEditor(const QString& path, const QString& title, QWidget* parent) :
		QDialog(parent, Qt::Window),
		m_path(path),
		m_text(new QPlainTextEdit)
	{
		setObjectName(QStringLiteral("fileEditor"));
		setWindowTitle(QStringLiteral("%1 — редактирование").arg(title));
		setAttribute(Qt::WA_DeleteOnClose);
		resize(760, 560);
		auto layout = new QVBoxLayout(this);
		m_text->setObjectName(QStringLiteral("fileEditorText"));
		layout->addWidget(m_text);
		auto buttons = new QHBoxLayout;
		buttons->addStretch();
		auto close = button(QStringLiteral("Закрыть"), "fileEditorClose");
		auto save = button(QStringLiteral("Сохранить на ПК ученика"), "fileEditorSave", "primary");
		buttons->addWidget(close);
		buttons->addWidget(save);
		layout->addLayout(buttons);
		connect(close, &QPushButton::clicked, this, &QDialog::close);
		connect(save, &QPushButton::clicked, this, [this]() { store(); });
		connect(new QShortcut(QKeySequence::Save, this), &QShortcut::activated, this, [this]() { store(); });
	}

	std::function<void()> saved;

	// false — это не текст
	bool load()
	{
		QFile file(m_path);
		if (file.open(QIODevice::ReadOnly) == false)
		{
			return false;
		}
		const auto data = file.read(MaximumTextSize + 1);
		const auto detected = QStringConverter::encodingForData(data);
		m_bom = detected.has_value();
		m_encoding = detected.value_or(QStringConverter::Utf8);
		if (data.size() > MaximumTextSize || (m_bom == false && data.contains('\0')))
		{
			return false;
		}
		QStringDecoder decoder(m_encoding);
		QString text = decoder(data);
		// не UTF-8 — старая кодировка Windows
		if (decoder.hasError() && m_bom == false)
		{
			m_encoding = QStringConverter::System;
			text = QStringDecoder(m_encoding)(data);
		}
		m_windows = text.contains(QStringLiteral("\r\n"));
		text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
		m_text->setPlainText(text);
		m_text->document()->setModified(false);
		return true;
	}

protected:
	void closeEvent(QCloseEvent* event) override
	{
		if (m_text->document()->isModified())
		{
			const auto answer = QMessageBox::question(this, windowTitle(), QStringLiteral("Сохранить изменения?"),
													  QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
			if (answer == QMessageBox::Cancel)
			{
				event->ignore();
				return;
			}
			if (answer == QMessageBox::Save)
			{
				store();
			}
		}
		QDialog::closeEvent(event);
	}

	void reject() override
	{
		close();
	}

private:
	void store()
	{
		auto text = m_text->toPlainText();
		if (m_windows)
		{
			text.replace(QStringLiteral("\n"), QStringLiteral("\r\n"));
		}
		QStringEncoder encoder(m_encoding, m_bom ? QStringConverter::Flag::WriteBom : QStringConverter::Flag::Default);
		QByteArray data = encoder(text);
		// в старую кодировку не всё помещается — тогда UTF-8, чтобы буквы не пропали
		if (encoder.hasError())
		{
			data = text.toUtf8();
		}
		QFile file(m_path);
		if (file.open(QIODevice::WriteOnly | QIODevice::Truncate) == false || file.write(data) != data.size())
		{
			QMessageBox::warning(this, windowTitle(), file.errorString());
			return;
		}
		file.close();
		m_text->document()->setModified(false);
		if (saved)
		{
			saved();
		}
	}

	const QString m_path;
	QPlainTextEdit* m_text;
	QStringConverter::Encoding m_encoding = QStringConverter::Utf8;
	bool m_bom = false;
	bool m_windows = false;
};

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
	confirmDelete = [this](const QString& what) {
		return MapTheme::confirmDestructive(this, QStringLiteral("Удалить на ПК ученика?"),
											QStringLiteral("%1 попадёт в корзину на компьютере ученика.").arg(what),
											QStringLiteral("Удалить"));
	};
	confirmSaveBack = [this](const QString& name) {
		return QMessageBox::question(this, windowTitle(),
									 QStringLiteral("«%1» изменён. Сохранить на ПК ученика?").arg(name)) == QMessageBox::Yes;
	};

	m_table->setContextMenuPolicy(Qt::CustomContextMenu);
	connect(m_table, &QWidget::customContextMenuRequested, this, &FileBrowserDialog::showMenu);
	const auto shortcut = [this](const QKeySequence& keys, const std::function<void()>& action) {
		auto item = new QShortcut(keys, m_table);
		item->setContext(Qt::WidgetShortcut);
		connect(item, &QShortcut::activated, this, action);
	};
	shortcut(Qt::Key_Delete, [this]() { removeSelected(); });
	shortcut(Qt::Key_F2, [this]() { askRename(); });
	shortcut(QKeySequence::Copy, [this]() { copySelected(false); });
	shortcut(QKeySequence::Cut, [this]() { copySelected(true); });
	shortcut(QKeySequence::Paste, [this]() { paste(m_current); });
	shortcut(Qt::Key_F5, [this]() { open(m_current); });
	shortcut(Qt::Key_Backspace, [this]() { m_up->click(); });
	shortcut(Qt::Key_Return, [this]() { openSelected(false); });
	shortcut(Qt::Key_Enter, [this]() { openSelected(false); });

	connect(m_places, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
		open(item->data(Qt::UserRole).toString());
	});
	connect(m_table, &QTableWidget::itemSelectionChanged, this, &FileBrowserDialog::updateButtons);
	connect(m_table, &QTableWidget::cellDoubleClicked, this, [this]() { openSelected(false); });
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
		startBatch(Batch::Action);
		enqueue({Job::Type::MakeDir, joined(m_current, name)});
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
	const auto slow = operation == QStringLiteral("copy") || operation == QStringLiteral("move") ||
					  operation == QStringLiteral("delete");
	m_deadline->start(slow ? ActionTimeout : ReplyTimeout);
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
	m_progress->setVisible(m_busy && m_total > 0);
}



void FileBrowserDialog::downloadSelected(const QString& folder)
{
	if (m_busy || folder.isEmpty())
	{
		return;
	}
	const auto rows = m_table->selectionModel()->selectedRows();
	m_target = folder;
	startBatch(Batch::Download);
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
	startBatch(Batch::Upload);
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
	m_overwrite = m_job.overwrite;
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
	case Job::Type::Action:
	{
		auto values = m_job.values;
		values.insert(QStringLiteral("path"), m_job.remote);
		m_status->setText(QStringLiteral("Выполняется: %1").arg(name));
		m_jobSequence = send(m_job.operation, values);
		break;
	}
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
	case Job::Type::Action:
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
		if (m_job.done)
		{
			m_job.done();
		}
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
		auto text = m_batch == Batch::Upload ? QStringLiteral("Готово: отправлено файлов — %1").arg(m_files) :
					m_batch == Batch::Download ? QStringLiteral("Готово: скачано файлов — %1 в %2").arg(m_files)
													 .arg(QDir::toNativeSeparators(m_target)) :
					m_batch == Batch::Save ? QStringLiteral("Сохранено на ПК ученика") :
					m_batch == Batch::Open ? QStringLiteral("Открыто у вас. После сохранения вернитесь в это окно") :
											 QStringLiteral("Готово");
		if (m_errors.isEmpty() == false)
		{
			if (m_batch != Batch::Upload && m_batch != Batch::Download)
			{
				text.clear();
			}
			text += QStringLiteral("\nНе получилось (%1): %2").arg(m_errors.size())
						.arg(m_errors.mid(0, 3).join(QStringLiteral("; ")));
		}
		m_status->setText(text.trimmed());
		if (m_batch != Batch::Download && m_batch != Batch::Open)
		{
			refresh(text.trimmed());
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



void FileBrowserDialog::startBatch(Batch batch)
{
	if (m_busy == false)
	{
		m_batch = batch;
	}
}



QList<FileBrowserDialog::Entry> FileBrowserDialog::selection() const
{
	QList<Entry> result;
	const auto rows = m_table->selectionModel()->selectedRows();
	for (const auto& index : rows)
	{
		if (index.row() < m_entries.size())
		{
			result.append(m_entries.at(index.row()));
		}
	}
	return result;
}



void FileBrowserDialog::addAction(const QString& operation, const QString& remote, const QVariantMap& values)
{
	Job job{Job::Type::Action, remote};
	job.operation = operation;
	job.values = values;
	m_jobs.enqueue(job);
}



void FileBrowserDialog::removeSelected()
{
	const auto selected = selection();
	if (m_busy || selected.isEmpty() ||
		confirmDelete(selected.size() == 1 ? QStringLiteral("«%1»").arg(selected.first().name) :
											 QStringLiteral("Выбранное (%1)").arg(selected.size())) == false)
	{
		return;
	}
	startBatch(Batch::Action);
	for (const auto& item : selected)
	{
		addAction(QStringLiteral("delete"), item.path);
	}
	nextJob();
}



void FileBrowserDialog::askRename()
{
	const auto selected = selection();
	if (m_busy || selected.size() != 1)
	{
		return;
	}
	const auto name = QInputDialog::getText(this, windowTitle(), QStringLiteral("Новое имя:"), QLineEdit::Normal,
											selected.first().name).trimmed();
	if (name.isEmpty() == false)
	{
		renameSelected(name);
	}
}



void FileBrowserDialog::renameSelected(const QString& name)
{
	const auto selected = selection();
	if (m_busy || selected.size() != 1 || name == selected.first().name)
	{
		return;
	}
	if (FileOps::isSafeName(name) == false)
	{
		QMessageBox::warning(this, windowTitle(), QStringLiteral("Такое имя дать нельзя."));
		return;
	}
	startBatch(Batch::Action);
	addAction(QStringLiteral("rename"), selected.first().path, {{QStringLiteral("name"), name}});
	nextJob();
}



void FileBrowserDialog::createFile(const QString& name)
{
	if (m_busy || m_current.isEmpty())
	{
		return;
	}
	if (FileOps::isSafeName(name) == false)
	{
		QMessageBox::warning(this, windowTitle(), QStringLiteral("Такое имя дать нельзя."));
		return;
	}
	startBatch(Batch::Action);
	addAction(QStringLiteral("newfile"), joined(m_current, name));
	nextJob();
}



void FileBrowserDialog::copySelected(bool cut)
{
	const auto selected = selection();
	if (selected.isEmpty())
	{
		return;
	}
	m_clipboard.clear();
	for (const auto& item : selected)
	{
		m_clipboard.append(item.path);
	}
	m_cut = cut;
	m_status->setText(QStringLiteral("%1: %2. Откройте папку и нажмите «Вставить»")
						  .arg(cut ? QStringLiteral("Вырезано") : QStringLiteral("Скопировано")).arg(selected.size()));
}



void FileBrowserDialog::paste(const QString& folder)
{
	if (m_busy || folder.isEmpty() || m_clipboard.isEmpty())
	{
		return;
	}
	startBatch(Batch::Action);
	for (const auto& path : std::as_const(m_clipboard))
	{
		addAction(m_cut ? QStringLiteral("move") : QStringLiteral("copy"), path, {{QStringLiteral("to"), folder}});
	}
	if (m_cut)
	{
		m_clipboard.clear();
	}
	nextJob();
}



void FileBrowserDialog::openSelected(bool edit)
{
	const auto selected = selection();
	if (selected.size() != 1)
	{
		return;
	}
	const auto item = selected.first();
	if (item.directory)
	{
		open(item.path);
		return;
	}
	if (m_busy || FileOps::isSafeName(item.name) == false)
	{
		return;
	}
	const auto document = isDocument(item.name);
	if (document == false && item.size > MaximumTextSize)
	{
		m_status->setText(QStringLiteral("«%1» здесь открыть нельзя — скачайте его к себе").arg(item.name));
		return;
	}

	const auto folder = m_temp.filePath(QString::number(++m_openCount));
	QDir().mkpath(folder);
	Job job{Job::Type::Get, item.path, joined(folder, item.name), item.size};
	const auto local = job.local;
	const auto remote = item.path;
	job.done = [this, local, remote, document, edit]() {
		// «Редактировать» у картинки или PDF открывает их программу: текстом это не правится
		if (document == false)
		{
			// после обмена, чтобы окно не открывалось посреди разбора ответа
			QTimer::singleShot(0, this, [this, local, remote]() { editText(local, remote); });
			return;
		}
		// пометка «из сети»: Office откроет чужой документ в защищённом просмотре
		QFile zone(local + QStringLiteral(":Zone.Identifier"));
		if (zone.open(QIODevice::WriteOnly))
		{
			zone.write("[ZoneTransfer]\r\nZoneId=3\r\n");
			zone.close();
		}
		const QFileInfo info(local);
		m_opened.append({local, remote, info.lastModified(), info.size()});
		QDesktopServices::openUrl(QUrl::fromLocalFile(local));
	};
	m_total += item.size;
	startBatch(Batch::Open);
	enqueue(job);
}



void FileBrowserDialog::editText(const QString& local, const QString& remote)
{
	auto editor = new TextEditor(local, QFileInfo(local).fileName(), this);
	if (editor->load() == false)
	{
		delete editor;
		m_status->setText(QStringLiteral("Это не текстовый файл — скачайте его к себе"));
		return;
	}
	editor->saved = [this, local, remote]() { saveBack(local, remote); };
	editor->show();
}



void FileBrowserDialog::saveBack(const QString& local, const QString& remote)
{
	const auto size = QFileInfo(local).size();
	Job job{Job::Type::Put, remote, local, size};
	job.overwrite = true;
	m_total += size;
	startBatch(Batch::Save);
	enqueue(job);
}



void FileBrowserDialog::checkOpened()
{
	if (m_asking || m_busy)
	{
		return;
	}
	m_asking = true;
	for (int i = 0; i < m_opened.size(); ++i)
	{
		const QFileInfo info(m_opened.at(i).local);
		if (info.exists() == false ||
			(info.lastModified() == m_opened.at(i).time && info.size() == m_opened.at(i).size))
		{
			continue;
		}
		m_opened[i].time = info.lastModified();
		m_opened[i].size = info.size();
		const auto local = m_opened.at(i).local;
		const auto remote = m_opened.at(i).remote;
		if (confirmSaveBack(info.fileName()))
		{
			saveBack(local, remote);
		}
	}
	m_asking = false;
}



void FileBrowserDialog::changeEvent(QEvent* event)
{
	QDialog::changeEvent(event);
	if (event->type() == QEvent::ActivationChange && isActiveWindow() && m_opened.isEmpty() == false)
	{
		QTimer::singleShot(0, this, &FileBrowserDialog::checkOpened);
	}
}



void FileBrowserDialog::showMenu(const QPoint& position)
{
	const auto row = m_table->rowAt(position.y());
	if (row < 0)
	{
		m_table->clearSelection();
	}
	else if (m_table->selectionModel()->isRowSelected(row) == false)
	{
		m_table->selectRow(row);
	}

	const auto selected = selection();
	const auto free = m_busy == false && m_current.isEmpty() == false;
	QMenu menu(this);
	menu.setObjectName(QStringLiteral("fileMenu"));
	const auto add = [](QMenu* target, const QString& text, const char* name, bool enabled,
						const std::function<void()>& run, const QKeySequence& keys = {}) {
		auto action = target->addAction(text);
		action->setObjectName(QLatin1String(name));
		action->setEnabled(enabled);
		action->setShortcut(keys);
		QObject::connect(action, &QAction::triggered, target, run);
	};

	if (selected.isEmpty() == false)
	{
		const auto single = selected.size() == 1;
		const auto file = single && selected.first().directory == false;
		add(&menu, QStringLiteral("Открыть"), "menuOpen", single && (selected.first().directory || free),
			[this]() { openSelected(false); }, Qt::Key_Enter);
		if (file)
		{
			add(&menu, QStringLiteral("Редактировать"), "menuEdit", free, [this]() { openSelected(true); });
		}
		add(&menu, QStringLiteral("Скачать к себе…"), "menuDownload", m_busy == false, [this]() { m_download->click(); });
		menu.addSeparator();
		add(&menu, QStringLiteral("Вырезать"), "menuCut", free, [this]() { copySelected(true); }, QKeySequence::Cut);
		add(&menu, QStringLiteral("Копировать"), "menuCopy", free, [this]() { copySelected(false); }, QKeySequence::Copy);
		if (single && selected.first().directory)
		{
			const auto folder = selected.first().path;
			add(&menu, QStringLiteral("Вставить в эту папку"), "menuPasteInto", free && m_clipboard.isEmpty() == false,
				[this, folder]() { paste(folder); });
		}
		menu.addSeparator();
		add(&menu, QStringLiteral("Переименовать…"), "menuRename", free && single, [this]() { askRename(); }, Qt::Key_F2);
		add(&menu, QStringLiteral("Удалить"), "menuDelete", free, [this]() { removeSelected(); }, Qt::Key_Delete);
	}
	else
	{
		add(&menu, QStringLiteral("Вставить"), "menuPaste", free && m_clipboard.isEmpty() == false,
			[this]() { paste(m_current); }, QKeySequence::Paste);
		auto create = menu.addMenu(QStringLiteral("Создать"));
		create->setEnabled(free);
		add(create, QStringLiteral("Папку…"), "menuNewFolder", free, [this]() { m_newFolder->click(); });
		add(create, QStringLiteral("Текстовый документ…"), "menuNewFile", free, [this]() {
			auto name = QInputDialog::getText(this, windowTitle(), QStringLiteral("Название файла:"), QLineEdit::Normal,
											  QStringLiteral("Новый документ.txt")).trimmed();
			if (name.isEmpty() == false)
			{
				// ввели только имя: без расширения ученик не откроет документ
				if (name.contains(QLatin1Char('.')) == false)
				{
					name += QStringLiteral(".txt");
				}
				createFile(name);
			}
		});
		menu.addSeparator();
		add(&menu, QStringLiteral("Отправить файлы…"), "menuSendFiles", free, [this]() { m_sendFiles->click(); });
		add(&menu, QStringLiteral("Отправить папку…"), "menuSendFolder", free, [this]() { m_sendFolder->click(); });
		menu.addSeparator();
		add(&menu, QStringLiteral("Обновить"), "menuRefresh", true, [this]() { m_refresh->click(); }, Qt::Key_F5);
	}
	menu.exec(m_table->viewport()->mapToGlobal(position));
}



void FileBrowserDialog::reject()
{
	close();
}



void FileBrowserDialog::closeEvent(QCloseEvent* event)
{
	const auto editors = findChildren<QDialog*>(QStringLiteral("fileEditor"));
	for (auto editor : editors)
	{
		if (editor->isVisible() && editor->close() == false)
		{
			event->ignore();
			return;
		}
	}
	if (m_busy && QMessageBox::question(this, windowTitle(), QStringLiteral("Действие не закончено. Прервать и закрыть?"))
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
