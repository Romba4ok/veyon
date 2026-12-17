// SPDX-FileCopyrightText: 2018-2026 Tobias Junghans <tobydox@veyon.io>
// SPDX-License-Identifier: GPL-2.0-or-later

#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QProgressBar>
#include <QStyle>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QVBoxLayout>

#include "FileTransferController.h"
#include "FileTransferDialog.h"


using MapTheme::Icon;

static const auto HistoryKey = QStringLiteral("DistributeFolders");


FileTransferDialog::FileTransferDialog(const Source& source, VeyonMasterInterface& master,
									   const ComputerControlInterfaceList& computers) :
	CommandDialog(Icon::Folder, QStringLiteral("Отправить файл"), QStringLiteral("Начать передачу"), master, computers),
	m_source(source),
	m_list(new CommandList("files")),
	m_options(new QWidget),
	m_directory(new QLineEdit),
	m_openFolder(new QRadioButton(QStringLiteral("Передать и открыть папку"))),
	m_openProgram(new QRadioButton(QStringLiteral("Передать и открыть файлы в программах"))),
	m_overwrite(new MapTheme::CheckBox(QStringLiteral("Заменять существующие файлы"))),
	m_state(new QLabel),
	m_progress(new QProgressBar)
{
	auto filesRow = new QHBoxLayout;
	auto filesLabel = new QLabel(QStringLiteral("1. Что передать?"));
	filesLabel->setProperty("kind", QStringLiteral("subheading"));
	auto add = new QPushButton(QStringLiteral("+ Добавить файлы"));
	add->setObjectName(QStringLiteral("addFiles"));
	add->setProperty("kind", QStringLiteral("soft"));
	add->setAutoDefault(false);
	filesRow->addWidget(filesLabel, 1);
	filesRow->addWidget(add);
	body()->addLayout(filesRow);
	m_list->setSelectionMode(QAbstractItemView::SingleSelection);
	body()->addWidget(m_list);
	m_filesError = addError(body(), "filesError");

	auto options = new QVBoxLayout(m_options);
	options->setContentsMargins(0, 0, 0, 0);
	auto directoryRow = new QHBoxLayout;
	auto directoryLabel = new QLabel(QStringLiteral("2. Куда сохранить на компьютерах?"));
	directoryLabel->setProperty("kind", QStringLiteral("subheading"));
	directoryLabel->setBuddy(m_directory);
	auto recent = new MapTheme::MenuButton(QStringLiteral("Недавние папки      "));
	recent->setObjectName(QStringLiteral("recentFolders"));
	recent->setAutoDefault(false);
	auto menu = new QMenu(recent);
	recent->setMenu(menu);
	connect(menu, &QMenu::aboutToShow, this, [this, menu]() {
		menu->clear();
		const auto folders = CommandHistory::read(userConfig(), HistoryKey);
		for (const auto& folder : folders)
		{
			menu->addAction(QString(folder).replace(QLatin1Char('&'), QStringLiteral("&&")), this,
							[this, folder]() { m_directory->setText(folder); });
		}
		if (folders.isEmpty())
		{
			menu->addAction(QStringLiteral("Пока пусто"))->setEnabled(false);
			return;
		}
		menu->addSeparator();
		menu->addAction(QStringLiteral("Очистить"), this,
						[this]() { CommandHistory::clear(userConfig(), HistoryKey); });
	});
	directoryRow->addWidget(directoryLabel, 1);
	directoryRow->addWidget(recent);
	options->addLayout(directoryRow);
	m_directory->setObjectName(QStringLiteral("commandValue"));
	m_directory->setPlaceholderText(QStringLiteral("Например, Desktop/Задания — пусто: папка из настроек"));
	options->addWidget(m_directory);
	m_directoryError = addError(options, "commandError");
	markField(m_directoryError, m_directory);
	connect(m_directory, &QLineEdit::textChanged, m_directoryError, &QWidget::hide);

	auto section = addSection(QStringLiteral("Параметры передачи"), "transferOptions", options);
	auto onlyTransfer = new QRadioButton(QStringLiteral("Только передать"));
	onlyTransfer->setChecked(true);
	m_openFolder->setObjectName(QStringLiteral("openFolder"));
	m_openProgram->setObjectName(QStringLiteral("openProgram"));
	m_overwrite->setObjectName(QStringLiteral("overwrite"));
	section->addWidget(onlyTransfer);
	section->addWidget(m_openProgram);
	section->addWidget(m_openFolder);
	section->addWidget(m_overwrite);
	body()->addWidget(m_options);

	m_state->setObjectName(QStringLiteral("transferState"));
	m_state->hide();
	m_progress->setObjectName(QStringLiteral("transferProgress"));
	m_progress->hide();
	body()->addWidget(m_state);
	body()->addWidget(m_progress);
	m_transferErrors = addError(body(), "transferErrors");
	m_transferErrors->setTextFormat(Qt::PlainText);

	connect(add, &QPushButton::clicked, this, [this]() {
		const auto files = QFileDialog::getOpenFileNames(this, QStringLiteral("Файлы для отправки"), m_source.directory);
		if (files.isEmpty() == false)
		{
			m_source.directory = QFileInfo(files.first()).absolutePath();
			m_source.rememberDirectory(m_source.directory);
			addFiles(files);
		}
	});

	validate = [this]() { return check(); };
	confirmed = [this]() { start(); };
	cancelled = [this]() {
		if (m_controller && m_controller->isRunning())
		{
			m_controller->stop();
		}
		return false;
	};

	showFiles();
}



void FileTransferDialog::addFiles(const QStringList& files)
{
	for (const auto& file : files)
	{
		if (m_files.contains(file) == false)
		{
			m_files.append(file);
		}
	}
	showError(m_filesError, {});
	showFiles();
}



void FileTransferDialog::showFiles()
{
	m_list->clear();
	const auto running = m_controller != nullptr;
	for (int i = 0; i < m_files.size(); ++i)
	{
		const QFileInfo info(m_files[i]);
		auto item = new QListWidgetItem(m_list);
		auto row = new QWidget;
		auto layout = new QHBoxLayout(row);
		layout->setContentsMargins(8, 2, 4, 2);
		auto name = new QLabel(info.fileName());
		name->setTextFormat(Qt::PlainText);
		name->setToolTip(m_files[i]);
		layout->addWidget(name, 1);

		if (running)
		{
			const auto current = m_controller->currentFileIndex();
			auto state = new QLabel(m_failed.contains(i) ? QStringLiteral("не передан")
									: i < current		 ? QStringLiteral("передан")
									: i == current && m_controller->isRunning() ? QStringLiteral("передаётся")
																				: QStringLiteral("ожидает"));
			state->setProperty("kind", m_failed.contains(i) ? QStringLiteral("error") : QStringLiteral("muted"));
			layout->addWidget(state);
		}
		else
		{
			auto remove = new QPushButton(QStringLiteral("✕"));
			remove->setObjectName(QStringLiteral("removeFile"));
			remove->setProperty("kind", QStringLiteral("link"));
			remove->setAccessibleName(QStringLiteral("Убрать %1").arg(info.fileName()));
			remove->setAutoDefault(false);
			layout->addWidget(remove);
			connect(remove, &QPushButton::clicked, this, [this, i]() {
				m_files.removeAt(i);
				showFiles();
			}, Qt::QueuedConnection);
		}
		item->setSizeHint({0, 44});
		m_list->setItemWidget(item, row);
	}
	m_list->showPlaceholder();
}



bool FileTransferDialog::check()
{
	QString filesError;
	if (m_files.isEmpty())
	{
		filesError = QStringLiteral("Добавьте хотя бы один файл");
	}
	for (const auto& file : std::as_const(m_files))
	{
		const QFileInfo info(file);
		if (info.isFile() == false || info.isReadable() == false)
		{
			filesError = QStringLiteral("Файл недоступен: %1").arg(info.fileName());
		}
	}
	showError(m_filesError, filesError);

	// такой путь компьютер ученика отклонит
	static const QRegularExpression controls(QStringLiteral("[\\x00-\\x1F\\x7F]"));
	const auto badDirectory = m_directory->text().contains(controls);
	showError(m_directoryError, badDirectory ? QStringLiteral("Недопустимые символы в пути") : QString());

	return filesError.isEmpty() && badDirectory == false;
}



void FileTransferDialog::start()
{
	m_controller = m_source.prepare(m_files);
	if (m_controller == nullptr)
	{
		return;
	}

	const auto directory = m_directory->text().trimmed();
	CommandHistory::add(userConfig(), HistoryKey, directory);

	FileTransferController::Flags flags(FileTransferController::Transfer);
	if (m_openFolder->isChecked())
	{
		flags |= FileTransferController::OpenTransferFolder;
	}
	if (m_openProgram->isChecked())
	{
		flags |= FileTransferController::OpenFilesInApplication;
	}
	if (m_overwrite->isChecked())
	{
		flags |= FileTransferController::OverwriteExistingFiles;
	}

	connect(m_controller, &FileTransferController::progressChanged, this, [this](int progress) {
		m_progress->setValue(progress);
		showFiles();
	});
	connect(m_controller, &FileTransferController::groupChanged, this, [this](int group, int groups, int size) {
		m_state->setText(QStringLiteral("Идёт передача по очереди: группа %1 из %2 (по %3 компьютера за раз, чтобы не забивать сеть)")
							 .arg(group).arg(groups).arg(size));
	});
	connect(m_controller, &FileTransferController::errorOccurred, this, [this](const QString& message) {
		m_failed.insert(m_controller->currentFileIndex());
		showError(m_transferErrors, m_transferErrors->text().isEmpty() ? message
																		: m_transferErrors->text() + QLatin1Char('\n') + message);
	});
	connect(m_controller, &FileTransferController::finished, this, [this]() {
		// ход приёма на компьютерах Veyon не сообщает, поэтому «отправка», а не «получено»
		m_state->setText(m_failed.isEmpty() ? QStringLiteral("Отправка завершена")
											: QStringLiteral("Отправка завершена, не передано файлов: %1").arg(m_failed.size()));
		m_state->setProperty("kind", m_failed.isEmpty() ? QStringLiteral("success") : QStringLiteral("error"));
		m_state->style()->unpolish(m_state);
		m_state->style()->polish(m_state);
		cancelButton()->setText(QStringLiteral("Закрыть"));
		actionButton()->hide();
		m_progress->setProperty("result", m_failed.isEmpty() ? QStringLiteral("success") : QStringLiteral("error"));
		m_progress->style()->unpolish(m_progress);
		m_progress->style()->polish(m_progress);
		showFiles();
	});

	// пустое значение тоже передаётся: иначе осталась бы папка прошлой раздачи
	m_controller->setDestinationDirectory(directory);
	m_controller->setFlags(flags);

	for (auto widget : {m_options, findChild<QWidget*>(QStringLiteral("addFiles"))})
	{
		widget->setEnabled(false);
	}
	actionButton()->setEnabled(false);
	actionButton()->setText(QStringLiteral("Передача…"));
	m_state->setText(QStringLiteral("Идёт передача…"));
	m_state->show();
	m_progress->setValue(0);
	m_progress->show();
	m_controller->start();
	showFiles();
}
