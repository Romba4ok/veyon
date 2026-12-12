// SPDX-License-Identifier: GPL-2.0-or-later
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollBar>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "TaskWindows.h"

#ifdef Q_OS_WIN
#include <windows.h>
#endif


TaskWindow::TaskWindow(MapTheme::Icon icon, const QString& title, const QString& subtitle, QWidget* parent) :
	QDialog(parent, Qt::Window),
	m_body(new QVBoxLayout),
	m_footer(new QHBoxLayout),
	m_summary(new QLabel),
	m_close(new QPushButton(QStringLiteral("Скрыть окно")))
{
	setWindowTitle(title);
	// то же имя, что у окон команд: общая таблица стилей рисует их одинаково
	setObjectName(QStringLiteral("commandDialog"));
	auto font = this->font();
	font.setFamilies({QStringLiteral("Inter"), QStringLiteral("Segoe UI")});
	setFont(font);
	setPalette(MapTheme::palette());
	setStyleSheet(MapTheme::styleSheet() + MapTheme::resolve(QStringLiteral(R"(
QTreeWidget, QPlainTextEdit { background: @Surface; border: 1px solid @Border; border-radius: 10px; }
QTreeWidget::item { padding: 6px 4px; }
QTreeWidget::item:selected { background: @Neutral; color: @TextPrimary; }
QHeaderView::section { background: @Neutral; border: none; padding: 8px; font-weight: 600; }
QPlainTextEdit { font-family: Consolas; font-size: 13px; padding: 8px; }
QProgressBar { background: @Neutral; border: none; border-radius: 5px; min-height: 10px; max-height: 10px; }
QProgressBar::chunk { background: @Primary; border-radius: 5px; }
)")));

	auto layout = new QVBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(0);

	auto headerFrame = new MapTheme::HeaderBand;
	headerFrame->setObjectName(QStringLiteral("commandHeader"));
	auto header = new QHBoxLayout(headerFrame);
	header->setContentsMargins(20, 16, 20, 6);
	header->setSpacing(12);
	auto picture = new QLabel;
	picture->setPixmap(MapTheme::icon(icon, MapTheme::PrimaryText).pixmap(20, 20));
	picture->setFixedSize(40, 40);
	picture->setAlignment(Qt::AlignCenter);
	picture->setObjectName(QStringLiteral("headerIcon"));
	header->addWidget(picture);
	auto identity = new QVBoxLayout;
	identity->setSpacing(2);
	auto heading = new QLabel(title);
	heading->setProperty("kind", QStringLiteral("heading"));
	identity->addWidget(heading);
	auto target = new QLabel(subtitle);
	target->setTextFormat(Qt::PlainText);
	target->setWordWrap(true);
	target->setProperty("kind", QStringLiteral("muted"));
	identity->addWidget(target);
	header->addLayout(identity, 1);
	layout->addWidget(headerFrame);

	m_body->setSpacing(10);
	m_body->setContentsMargins(20, 12, 20, 12);
	layout->addLayout(m_body, 1);

	auto footerFrame = new QFrame;
	footerFrame->setObjectName(QStringLiteral("commandFooter"));
	footerFrame->setLayout(m_footer);
	m_footer->setContentsMargins(20, 10, 20, 12);
	m_footer->setSpacing(8);
	m_summary->setWordWrap(true);
	m_footer->addWidget(m_summary, 1);
	m_close->setObjectName(QStringLiteral("cancelCommand"));
	m_close->setProperty("kind", QStringLiteral("cancel"));
	m_close->setAutoDefault(false);
	m_close->setCursor(Qt::PointingHandCursor);
	m_close->setMinimumWidth(124);
	m_footer->addWidget(m_close);
	layout->addWidget(footerFrame);
	connect(m_close, &QPushButton::clicked, this, &QDialog::reject);
}



void TaskWindow::hideConsole(QProcess& process)
{
#ifdef Q_OS_WIN
	process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* arguments) {
		arguments->flags = (arguments->flags & ~DWORD(CREATE_NEW_CONSOLE)) | CREATE_NO_WINDOW;
	});
#else
	Q_UNUSED(process)
#endif
}



InstallWindow::InstallWindow(const QString& title, const QStringList& hosts, const QStringList& names, QWidget* parent) :
	TaskWindow(MapTheme::Icon::Download, title,
			   QStringLiteral("Компьютеров: %1 · одновременно до 10").arg(hosts.size()), parent),
	m_table(new QTreeWidget),
	m_progress(new QProgressBar),
	m_details(new QLabel),
	m_timer(new QTimer(this))
{
	resize(760, 640);
	m_progress->setRange(0, static_cast<int>(hosts.size()));
	m_progress->setValue(0);
	m_progress->setTextVisible(false);
	m_body->addWidget(m_progress);

	m_table->setObjectName(QStringLiteral("installTable"));
	m_table->setColumnCount(2);
	m_table->setHeaderLabels({QStringLiteral("Компьютер"), QStringLiteral("Состояние")});
	m_table->setRootIsDecorated(false);
	m_table->setUniformRowHeights(true);
	m_table->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
	m_table->header()->setStretchLastSection(true);
	for (qsizetype i = 0; i < hosts.size(); ++i)
	{
		auto row = new QTreeWidgetItem(m_table, {names.value(i, hosts[i]), QStringLiteral("В очереди")});
		row->setForeground(1, MapTheme::TextSecondary);
		row->setData(0, Qt::UserRole, QStringLiteral("queued"));
		m_rows.insert(hosts[i], row);
	}
	m_body->addWidget(m_table, 1);

	// полный текст ошибки выбранной строки
	m_details->setObjectName(QStringLiteral("installDetails"));
	m_details->setProperty("kind", QStringLiteral("muted"));
	m_details->setTextFormat(Qt::PlainText);
	m_details->setWordWrap(true);
	m_details->setTextInteractionFlags(Qt::TextSelectableByMouse);
	m_details->hide();
	m_body->addWidget(m_details);
	connect(m_table, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* row) {
		const auto text = row ? row->toolTip(1) : QString();
		m_details->setText(text);
		m_details->setVisible(!text.isEmpty());
	});

	connect(m_timer, &QTimer::timeout, this, [this]() { poll(); });
	refresh();
}



InstallWindow::~InstallWindow()
{
#ifdef Q_OS_WIN
	if (m_process)
	{
		CloseHandle(m_process);
	}
#endif
}



bool InstallWindow::start(const QStringList& arguments, const QString& statusFile)
{
	m_statusFile = statusFile;
	QFile::remove(statusFile);

	QProcess process;
	process.setProgram(QStringLiteral("powershell.exe"));
	process.setArguments(arguments);
	hideConsole(process);
	qint64 pid = 0;
	if (process.startDetached(&pid) == false)
	{
		return false;
	}
#ifdef Q_OS_WIN
	m_process = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
#endif
	m_timer->start(500);
	return true;
}



bool InstallWindow::isRunning() const
{
#ifdef Q_OS_WIN
	return m_process && WaitForSingleObject(m_process, 0) == WAIT_TIMEOUT;
#else
	return false;
#endif
}



void InstallWindow::poll()
{
	// сначала состояние процесса, потом файл: строки, записанные перед выходом, не потеряются
	const auto running = isRunning();

	QFile file(m_statusFile);
	if (file.open(QIODevice::ReadOnly) && file.seek(m_read))
	{
		const auto added = file.readAll();
		// недописанную строку оставляем до следующего раза
		const auto complete = added.left(added.lastIndexOf('\n') + 1);
		m_read += complete.size();
		const auto lines = complete.split('\n');
		for (const auto& line : lines)
		{
			const auto parts = QString::fromUtf8(line).remove(QChar(0xFEFF)).trimmed().split(QLatin1Char('\t'));
			if (parts.size() >= 2)
			{
				apply(parts[0], parts[1], parts.value(2));
			}
		}
	}

	if (m_finished == false && running == false)
	{
		finish(QStringLiteral("Установка прервалась, не дойдя до конца."));
	}
}



void InstallWindow::apply(const QString& host, const QString& state, const QString& text)
{
	if (host == QStringLiteral("*"))
	{
		finish(state == QStringLiteral("error") ? text : QString());
		return;
	}
	const auto row = m_rows.value(host);
	if (row == nullptr)
	{
		return;
	}
	row->setData(0, Qt::UserRole, state);
	if (state == QStringLiteral("run"))
	{
		row->setText(1, text);
		row->setForeground(1, MapTheme::PrimaryText);
	}
	else
	{
		const auto failed = state == QStringLiteral("error");
		row->setText(1, text);
		row->setToolTip(1, failed ? text : QString());
		row->setForeground(1, failed ? MapTheme::ErrorText
									 : state == QStringLiteral("ok") ? MapTheme::SuccessText : MapTheme::TextSecondary);
	}
	refresh();
}



void InstallWindow::refresh()
{
	int done = 0;
	int failed = 0;
	for (auto row : std::as_const(m_rows))
	{
		const auto state = row->data(0, Qt::UserRole).toString();
		done += state != QStringLiteral("queued") && state != QStringLiteral("run") ? 1 : 0;
		failed += state == QStringLiteral("error") ? 1 : 0;
	}
	m_progress->setValue(done);
	m_summary->setText(QStringLiteral("Готово %1 из %2%3")
						   .arg(done).arg(m_rows.size())
						   .arg(failed ? QStringLiteral(" · с ошибкой: %1").arg(failed) : QString()));
}



void InstallWindow::finish(const QString& problem)
{
	if (m_finished)
	{
		return;
	}
	m_finished = true;
	m_timer->stop();
	for (auto row : std::as_const(m_rows))
	{
		const auto state = row->data(0, Qt::UserRole).toString();
		if (state == QStringLiteral("queued") || state == QStringLiteral("run"))
		{
			row->setData(0, Qt::UserRole, QStringLiteral("error"));
			row->setText(1, QStringLiteral("Не выполнено"));
			row->setForeground(1, MapTheme::ErrorText);
		}
	}
	refresh();
	if (problem.isEmpty() == false)
	{
		m_details->setText(problem);
		m_details->show();
	}
	m_close->setText(QStringLiteral("Закрыть"));
	setAttribute(Qt::WA_DeleteOnClose);
	// окно могли скрыть — о результате нужно сообщить
	show();
	raise();
}



ConsoleWindow::ConsoleWindow(const QString& title, const QString& subtitle, QWidget* parent) :
	TaskWindow(MapTheme::Icon::Window, title, subtitle, parent),
	m_output(new QPlainTextEdit),
	m_input(new QLineEdit),
	m_run(new QPushButton(QStringLiteral("Выполнить")))
{
	resize(860, 640);
	m_close->setText(QStringLiteral("Закрыть"));

	m_output->setObjectName(QStringLiteral("consoleOutput"));
	m_output->setReadOnly(true);
	m_output->setMaximumBlockCount(5000);
	m_body->addWidget(m_output, 1);

	auto line = new QHBoxLayout;
	line->setSpacing(8);
	m_input->setObjectName(QStringLiteral("commandValue"));
	m_input->setPlaceholderText(QStringLiteral("Команда cmd, например ipconfig — Enter выполняет на всех выбранных ПК"));
	m_input->installEventFilter(this);
	line->addWidget(m_input, 1);
	m_run->setObjectName(QStringLiteral("runCommand"));
	m_run->setProperty("kind", QStringLiteral("primary"));
	m_run->setAutoDefault(false);
	m_run->setCursor(Qt::PointingHandCursor);
	line->addWidget(m_run);
	m_body->addLayout(line);

	connect(m_run, &QPushButton::clicked, this, [this]() { send(); });
	connect(m_input, &QLineEdit::returnPressed, this, [this]() { send(); });
	setReady(false);
	m_summary->setText(QStringLiteral("Запускается…"));
}



bool ConsoleWindow::start(const QStringList& arguments)
{
	m_process.setProgram(QStringLiteral("powershell.exe"));
	// команды передаются файлом: из канала ввода, который создаёт Qt, PowerShell не читает
	m_commandFile = QDir::temp().filePath(QStringLiteral("veyon-lab-command-%1.txt").arg(QDateTime::currentMSecsSinceEpoch()));
	m_process.setArguments(arguments + QStringList{QStringLiteral("-CommandFile"), QDir::toNativeSeparators(m_commandFile),
												   QStringLiteral("-ParentId"),
												   QString::number(QCoreApplication::applicationPid())});
	m_process.setProcessChannelMode(QProcess::MergedChannels);
	hideConsole(m_process);
	connect(&m_process, &QProcess::readyReadStandardOutput, this, [this]() { read(); });
	connect(&m_process, &QProcess::finished, this, [this]() {
		QFile::remove(m_commandFile);
		read();
		setReady(false);
		m_summary->setText(QStringLiteral("Сеанс закончен"));
		if (isVisible() == false)
		{
			deleteLater();
		}
	});
	m_process.start();
	return m_process.waitForStarted(5000);
}



void ConsoleWindow::reject()
{
	setAttribute(Qt::WA_DeleteOnClose, m_process.state() == QProcess::NotRunning);
	// скрипт сам закроет сеансы на компьютерах; окно удалится, когда он выйдет
	if (m_process.state() == QProcess::Running)
	{
		write(QStringLiteral("exit"));
	}
	QDialog::reject();
}



void ConsoleWindow::read()
{
	m_buffer += m_process.readAllStandardOutput();
	for (auto end = m_buffer.indexOf('\n'); end >= 0; end = m_buffer.indexOf('\n'))
	{
		const auto line = m_buffer.left(end).trimmed();
		m_buffer.remove(0, end + 1);
		if (line.startsWith('@') == false)
		{
			// сообщения самого PowerShell
			if (line.isEmpty() == false)
			{
				append(QString::fromUtf8(line), MapTheme::TextSecondary);
			}
			continue;
		}

		const auto message = QJsonDocument::fromJson(QByteArray::fromBase64(line.mid(1))).object();
		if (message.contains(QLatin1String("ready")))
		{
			setReady(true);
			m_summary->setText(message.value(QLatin1String("ready")).toString());
			continue;
		}
		const auto computer = message.value(QLatin1String("pc")).toString();
		const auto error = message.value(QLatin1String("error")).toBool();
		if (computer != QStringLiteral("*"))
		{
			append(computer, error ? MapTheme::ErrorText : MapTheme::PrimaryText, true);
		}
		const auto text = message.value(QLatin1String("text")).toString();
		if (text.isEmpty() == false)
		{
			append(text, error ? MapTheme::ErrorText : MapTheme::TextPrimary);
		}
	}
}



void ConsoleWindow::send()
{
	const auto command = m_input->text().trimmed();
	if (m_ready == false || command.isEmpty())
	{
		return;
	}
	append(QStringLiteral("› ") + command, MapTheme::TextSecondary, true);
	m_history.removeAll(command);
	m_history.append(command);
	m_historyIndex = static_cast<int>(m_history.size());
	m_input->clear();
	setReady(false);
	m_summary->setText(QStringLiteral("Выполняется…"));
	write(command);
}



void ConsoleWindow::write(const QString& command)
{
	// целиком за один раз: скрипт не должен увидеть половину команды
	QSaveFile file(m_commandFile);
	if (file.open(QIODevice::WriteOnly))
	{
		// в base64, чтобы русские буквы не зависели от кодировки
		file.write(command.toUtf8().toBase64());
		file.commit();
	}
}



void ConsoleWindow::setReady(bool ready)
{
	m_ready = ready;
	m_run->setEnabled(ready);
}



void ConsoleWindow::append(const QString& text, const QColor& color, bool bold)
{
	QTextCharFormat format;
	format.setForeground(color);
	format.setFontWeight(bold ? QFont::Bold : QFont::Normal);
	auto cursor = m_output->textCursor();
	cursor.movePosition(QTextCursor::End);
	if (m_output->document()->isEmpty() == false)
	{
		cursor.insertBlock();
	}
	cursor.insertText(QString(text).remove(QLatin1Char('\r')), format);
	m_output->verticalScrollBar()->setValue(m_output->verticalScrollBar()->maximum());
}



// стрелки вверх и вниз листают набранные команды
bool ConsoleWindow::eventFilter(QObject* watched, QEvent* event)
{
	if (watched == m_input && event->type() == QEvent::KeyPress && m_history.isEmpty() == false)
	{
		const auto key = static_cast<QKeyEvent*>(event)->key();
		if (key == Qt::Key_Up || key == Qt::Key_Down)
		{
			const auto size = static_cast<int>(m_history.size());
			m_historyIndex = qBound(0, m_historyIndex + (key == Qt::Key_Up ? -1 : 1), size);
			m_input->setText(m_historyIndex < size ? m_history[m_historyIndex] : QString());
			return true;
		}
	}
	return TaskWindow::eventFilter(watched, event);
}
