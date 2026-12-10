// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>

#include <QDesktopServices>
#include <QDir>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QProgressBar>
#include <QStyle>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include "FileCollectController.h"
#include "FileCollectProgressDialog.h"


using MapTheme::Icon;


static QString sizeText(qint64 bytes)
{
	return QLocale(QLocale::Russian).formattedDataSize(bytes, 1, QLocale::DataSizeTraditionalFormat);
}


static QString durationText(qint64 milliseconds)
{
	const auto seconds = milliseconds / 1000;
	return seconds < 60 ? QStringLiteral("%1 с").arg(seconds)
						: QStringLiteral("%1 мин %2 с").arg(seconds / 60).arg(seconds % 60);
}



FileCollectProgressDialog::FileCollectProgressDialog(FileCollectController& controller, VeyonMasterInterface& master,
													 const ComputerControlInterfaceList& computers) :
	CommandDialog(Icon::Download, QStringLiteral("Идёт сбор файлов"), QStringLiteral("Открыть папку с файлами"),
				  master, computers),
	m_controller(&controller),
	m_stats(new QLabel),
	m_bar(new QProgressBar),
	m_animation(new QPropertyAnimation(m_bar, "value", this)),
	m_list(new QTreeWidget),
	m_note(new QLabel),
	m_stop(new QPushButton(QStringLiteral("Отменить сбор"))),
	m_retry(new QPushButton)
{
	setWindowModality(Qt::NonModal);
	setMinimumSize(720, 480);
	needsConnection = false;

	// вместо списка ПК под заголовком — папка назначения, сами ПК ниже
	if (auto target = findChild<QLabel*>(QStringLiteral("target")))
	{
		target->setText(QStringLiteral("Сохраняется в %1").arg(QDir::toNativeSeparators(controller.outputDirectory())));
		target->setTextInteractionFlags(Qt::TextSelectableByMouse);
	}
	if (auto show = findChild<QPushButton*>(QStringLiteral("showTargets")))
	{
		show->hide();
	}

	m_stats->setObjectName(QStringLiteral("collectStats"));
	m_stats->setWordWrap(true);
	m_bar->setRange(0, 1000);
	m_bar->setObjectName(QStringLiteral("collectProgress"));
	m_bar->setAccessibleName(QStringLiteral("Общий ход сбора"));
	m_animation->setDuration(180);

	m_list->setObjectName(QStringLiteral("collections"));
	m_list->setColumnCount(3);
	m_list->setHeaderLabels({QStringLiteral("Компьютер"), QStringLiteral("Состояние"), QStringLiteral("Получено")});
	m_list->header()->setStretchLastSection(false);
	m_list->header()->setSectionResizeMode(0, QHeaderView::Interactive);
	m_list->header()->setSectionResizeMode(1, QHeaderView::Stretch);
	m_list->header()->setSectionResizeMode(2, QHeaderView::Interactive);
	m_list->setColumnWidth(0, 170);
	m_list->setColumnWidth(2, 170);
	m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	m_list->setSelectionMode(QAbstractItemView::NoSelection);
	m_list->setIconSize({18, 18});

	for (const auto& computer : computers)
	{
		Row row;
		row.computer = computer;
		row.item = new QTreeWidgetItem(m_list, {computer->computerName()});
		row.item->setToolTip(0, computer->computer().location());
		m_rows.append(row);
	}

	m_note->setProperty("kind", QStringLiteral("muted"));
	m_note->setWordWrap(true);

	body()->addWidget(m_stats);
	body()->addWidget(m_bar);
	body()->addWidget(m_list, 1);
	body()->addWidget(m_note);

	m_stop->setObjectName(QStringLiteral("stopCollect"));
	m_retry->setObjectName(QStringLiteral("retryCollect"));
	addFooterButton(m_stop);
	addFooterButton(m_retry);

	// «Открыть папку» не проверяет связь с ПК и не срабатывает от Enter
	actionButton()->disconnect(this);
	actionButton()->setAutoDefault(false);
	connect(actionButton(), &QPushButton::clicked, this, [this]() {
		if (m_controller)
		{
			QDesktopServices::openUrl(QUrl::fromLocalFile(m_controller->outputDirectory()));
		}
	});
	connect(m_stop, &QPushButton::clicked, this, [this]() {
		if (m_controller)
		{
			m_stopped = true;
			m_controller->stop();
		}
	});
	connect(m_retry, &QPushButton::clicked, this, &FileCollectProgressDialog::retry);
	connect(m_controller, &FileCollectController::finished, this, &FileCollectProgressDialog::showResult);
	connect(&m_timer, &QTimer::timeout, this, &FileCollectProgressDialog::refresh);
	m_timer.setInterval(250);
}



void FileCollectProgressDialog::start()
{
	run(computers());
}



void FileCollectProgressDialog::run(const ComputerControlInterfaceList& computers)
{
	if (m_controller == nullptr)
	{
		return;
	}

	for (auto& row : m_rows)
	{
		row.active = computers.contains(row.computer);
		if (row.active)
		{
			row.earlierFiles = row.files;
			row.earlierBytes = row.bytes;
			row.failed = false;
			row.finished = false;
			row.progress = 0;
			row.problems.clear();
			qDeleteAll(row.item->takeChildren());
		}
	}

	m_stopped = false;
	m_running = true;
	setResult({});
	m_earlierDuration += m_duration;
	m_duration = 0;
	m_samples.clear();
	m_elapsed.start();

	setHeading(QStringLiteral("Идёт сбор файлов"));
	cancelButton()->setText(QStringLiteral("Скрыть окно"));
	m_stop->show();
	m_retry->hide();
	// Esc и «Скрыть окно» не прерывают сбор
	cancelled = [this]() {
		if (m_running)
		{
			hide();
			return true;
		}
		return false;
	};
	m_note->setText(QStringLiteral("Окно можно скрыть: сбор продолжится, а по окончании окно вернётся. "
								   "Вернуть его раньше — снова «Собрать файлы»."));

	cancelButton()->setFocus(Qt::OtherFocusReason);
	m_controller->start();
	m_timer.start();
	refresh();
}



void FileCollectProgressDialog::retry()
{
	const auto computers = failedComputers();
	if (m_controller == nullptr || computers.isEmpty())
	{
		return;
	}

	m_controller->setInterfaces(computers);
	if (m_controller->collections().isEmpty())
	{
		m_note->setText(QStringLiteral("Эти ПК по-прежнему недоступны или на них никто не вошёл."));
		return;
	}
	run(computers);
}



void FileCollectProgressDialog::setResult(const QString& result)
{
	m_bar->setProperty("result", result);
	m_bar->style()->unpolish(m_bar);
	m_bar->style()->polish(m_bar);
}



ComputerControlInterfaceList FileCollectProgressDialog::failedComputers() const
{
	ComputerControlInterfaceList computers;
	for (const auto& row : m_rows)
	{
		if (row.failed)
		{
			computers.append(row.computer);
		}
	}
	return computers;
}



void FileCollectProgressDialog::updateRow(Row& row)
{
	const auto collection = m_controller->collections().constFind(row.computer);
	if (collection == m_controller->collections().constEnd())
	{
		row.finished = true;
		row.failed = true;
		row.progress = 100;
		row.status = row.computer->state() == ComputerControlInterface::State::Connected
						 ? QStringLiteral("Ошибка: никто не вошёл в систему")
						 : QStringLiteral("Нет подключения");
		return;
	}

	row.files = row.earlierFiles + collection->receivedFiles;
	row.bytes = row.earlierBytes + collection->receivedBytes;
	row.skipped = collection->filteredFiles;
	row.existing = collection->existingFiles;
	row.progress = collection->progress();
	row.finished = collection->isEnded();

	row.problems.clear();
	const auto notCollected = collection->files.size();
	for (int i = 0; i < notCollected; ++i)
	{
		if (collection->isFailedFile(i))
		{
			row.problems.append(collection->files[i] + QStringLiteral(" — ") + collection->notCollectedReason(i));
		}
	}

	if (collection->isCancelled())
	{
		row.failed = true;
		row.progress = 100;
		row.status = m_stopped ? QStringLiteral("Отменено") :
					 collection->cancelReason.startsWith(QStringLiteral("Связь"))
						 ? QStringLiteral("Нет подключения: связь прервана")
						 : QStringLiteral("Ошибка: %1").arg(collection->cancelReason);
	}
	else if (collection->state == FileCollection::State::Finished)
	{
		row.failed = row.problems.isEmpty() == false;
		row.progress = 100;
		row.status = row.failed ? QStringLiteral("Ошибка: не получено файлов: %1").arg(row.problems.size()) :
					 row.files > 0 ? QStringLiteral("Завершено") :
					 row.existing > 0 ? QStringLiteral("Завершено: файлы уже были") :
										QStringLiteral("Файлы не найдены");
	}
	else if (collection->state == FileCollection::State::Initializing)
	{
		row.status = QStringLiteral("Поиск файлов…");
	}
	else
	{
		row.status = QStringLiteral("Передача файлов: %1 из %2")
						 .arg(std::min(collection->processedFilesCount + 1, int(collection->files.size())))
						 .arg(collection->files.size());
	}
}



void FileCollectProgressDialog::refresh()
{
	if (m_controller == nullptr)
	{
		return;
	}
	if (m_running)
	{
		m_duration = m_elapsed.elapsed();
	}

	int finished = 0;
	int files = 0;
	qint64 bytes = 0;
	qint64 progress = 0;
	for (auto& row : m_rows)
	{
		if (row.active)
		{
			updateRow(row);
		}

		const auto color = row.failed ? MapTheme::ErrorText : row.finished ? MapTheme::SuccessText : MapTheme::TextPrimary;
		// значок и слова: состояние читается и без цвета
		row.item->setIcon(1, MapTheme::icon(row.failed ? Icon::Info : row.finished ? Icon::Shield : Icon::Refresh,
										  row.failed || row.finished ? color : MapTheme::PrimaryText));
		row.item->setText(1, row.status);
		row.item->setForeground(1, color);
		row.item->setToolTip(1, row.status);
		QStringList received{QStringLiteral("%1 · %2").arg(row.files).arg(sizeText(row.bytes))};
		if (row.skipped > 0)
		{
			received.append(QStringLiteral("отсеяно %1").arg(row.skipped));
		}
		row.item->setText(2, received.join(QStringLiteral(", ")));
		row.item->setToolTip(2, QStringLiteral("Получено файлов: %1\nНе прошли отбор: %2\nУже были: %3")
									.arg(row.files).arg(row.skipped).arg(row.existing));
		if (row.problems.size() != row.item->childCount())
		{
			qDeleteAll(row.item->takeChildren());
			for (const auto& problem : std::as_const(row.problems))
			{
				auto child = new QTreeWidgetItem(row.item, {QString(), problem});
				child->setToolTip(1, problem);
			}
			row.item->setExpanded(true);
		}

		finished += row.finished ? 1 : 0;
		files += row.files;
		bytes += row.bytes;
		progress += row.finished ? 100 : row.progress;
	}

	const auto value = m_rows.isEmpty() ? 0 : int(progress * 10 / m_rows.size());
	if (m_animation->endValue().toInt() != value || m_animation->endValue().isValid() == false)
	{
		m_animation->stop();
		m_animation->setStartValue(m_bar->value() < 0 ? 0 : m_bar->value());
		m_animation->setEndValue(value);
		m_animation->start();
	}

	QStringList stats{QStringLiteral("Обработано ПК: %1 из %2").arg(finished).arg(m_rows.size()),
					  QStringLiteral("файлов: %1").arg(files),
					  sizeText(bytes)};
	if (m_running)
	{
		// скорость за последние три секунды; оставшееся время не показываем: размеры заранее неизвестны
		m_samples.append({m_elapsed.elapsed(), m_controller->transferredBytes()});
		while (m_samples.size() > 12)
		{
			m_samples.removeFirst();
		}
		const auto time = m_samples.last().first - m_samples.first().first;
		if (time > 0 && m_samples.last().second > m_samples.first().second)
		{
			stats.append(sizeText((m_samples.last().second - m_samples.first().second) * 1000 / time) + QStringLiteral("/с"));
		}
		stats.append(QStringLiteral("прошло %1").arg(durationText(m_duration)));
	}
	else
	{
		stats.append(QStringLiteral("за %1").arg(durationText(m_earlierDuration + m_duration)));
	}
	m_stats->setText(stats.join(QStringLiteral(" · ")));
}



void FileCollectProgressDialog::showResult()
{
	if (m_running == false)
	{
		return;
	}
	m_duration = m_elapsed.elapsed();
	m_running = false;
	m_timer.stop();
	refresh();

	const auto failed = failedComputers().size();
	int files = 0;
	for (const auto& row : std::as_const(m_rows))
	{
		files += row.files;
	}

	// успех объявляется, только если обработаны все
	setHeading(m_stopped ? QStringLiteral("Сбор отменён") :
			   failed > 0 ? QStringLiteral("Собраны не все файлы") :
			   files == 0 ? QStringLiteral("Файлы не найдены") : QStringLiteral("Файлы собраны"));
	m_note->setText(failed > 0 ? QStringLiteral("Успешно: %1 ПК, с ошибками: %2. Причины — в списке.")
									 .arg(m_rows.size() - failed).arg(failed) :
					files == 0 ? QStringLiteral("В выбранной папке нет подходящих файлов или её нет на этих ПК.") :
								 QStringLiteral("Все выбранные ПК обработаны."));
	m_stop->hide();
	setResult(failed > 0 ? QStringLiteral("error") : m_stopped || files == 0 ? QString() : QStringLiteral("success"));
	m_retry->setVisible(failed > 0);
	m_retry->setText(QStringLiteral("Повторить для %1 ПК").arg(failed));
	cancelButton()->setText(QStringLiteral("Закрыть"));

	if (isVisible() == false)
	{
		show();
		raise();
	}
}
