// SPDX-License-Identifier: GPL-2.0-or-later
#include <QCoreApplication>
#include <QCheckBox>
#include <QDesktopServices>
#include <QDateTime>
#include <QHBoxLayout>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QHostInfo>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QNetworkInterface>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QSettings>
#include <QSystemTrayIcon>
#include <QUrl>
#include <QVBoxLayout>

#include "VeyonConfiguration.h"
#include "FeatureManager.h"
#include "Filesystem.h"
#include "ComputerControlInterface.h"
#include "BlockDialog.h"
#include "CommandDialog.h"
#include "ConfiguratorTheme.h"
#include "ExamGuard.h"
#include "FeatureWorkerManager.h"
#include "HostAddress.h"
#include "BuiltinFeatures.h"
#include "AndroidDevicesPage.h"
#include "LabPlugin.h"
#include <QHostAddress>
#include "PlatformCoreFunctions.h"
#include "LockWidget.h"
#include "ScreenCastView.h"
#include "ScreenCastProtocol.h"
#include "SystemTrayIcon.h"
#include "LessonBlock.h"
#include "ProgramPicker.h"
#include "ManagementAccess.h"
#include "OwnComputers.h"
#include "PlatformPluginInterface.h"
#include "Recorder.h"
#include "TaskWindows.h"
#include "VeyonMasterInterface.h"
#include "VeyonServerInterface.h"
#include "VeyonWorkerInterface.h"

#ifdef Q_OS_WIN
#include <windows.h>
#endif


// преподаватель повторяет команду раз в HeartbeatMs; без неё ученический ПК сам выходит из режима
static constexpr int ExamHeartbeatMs = 10 * 1000;
static constexpr int ExamTimeoutMs = 3 * 60 * 1000;
static constexpr int ExamStartGraceSeconds = 20;
static constexpr int ExamNamesShown = 5;
static constexpr int ExamMaximumSites = 20;


// сайты из сообщения: список, а от Master прежней версии — один адрес
static QList<QUrl> examSites(const QStringList& sites, const QString& single)
{
	QList<QUrl> result;
	for (const auto& site : sites.isEmpty() ? QStringList{single} : sites)
	{
		if (site.isEmpty() == false)
		{
			result.append(QUrl(site));
		}
	}
	return result;
}


static Feature labFeature(const QString& name, const char* uid, const QString& title,
						  const QString& description, const QString& icon,
						  Feature::Flags components = Feature::Flag::Master)
{
	return Feature(name, Feature::Flags(Feature::Flag::Action) | components, Feature::Uid(QLatin1String(uid)),
				   Feature::Uid(), title, {}, description, icon);
}


LabPlugin::LabPlugin(QObject* parent) :
	QObject(parent),
	m_examFeature(labFeature(QStringLiteral("LabExam"), "8c2c7a4e-33a4-4a8f-9b53-0a2f4a8f6c04",
							 QStringLiteral("Экзамен"),
							 QStringLiteral("Открыть сайт экзамена на весь экран, запретить переключение и включить запись"),
							 QStringLiteral(":/file-finished.png"), Feature::Flag::AllComponents)),
	m_recordFeature(labFeature(QStringLiteral("LabRecord"), "8c2c7a4e-33a4-4a8f-9b53-0a2f4a8f6c01",
							   QStringLiteral("Запись экранов"),
							   QStringLiteral("Записывать видео экранов выбранных компьютеров на этот ПК"),
							   QStringLiteral(":/camera-photo.png"))),
	m_updateFeature(labFeature(QStringLiteral("LabUpdate"), "8c2c7a4e-33a4-4a8f-9b53-0a2f4a8f6c02",
							   QStringLiteral("Обновить Veyon"),
							   QStringLiteral("Установить новую версию Veyon на выбранные компьютеры"),
							   QStringLiteral(":/system-reboot.png"))),
	m_installFeature(labFeature(QStringLiteral("LabInstall"), "8c2c7a4e-33a4-4a8f-9b53-0a2f4a8f6c03",
								QStringLiteral("Установить программу"),
								QStringLiteral("Установить программу на выбранные компьютеры от имени админа"),
								QStringLiteral(":/distribute-files.png"))),
	m_consoleFeature(labFeature(QStringLiteral("LabConsole"), "8c2c7a4e-33a4-4a8f-9b53-0a2f4a8f6c05",
								QStringLiteral("Командная строка"),
								QStringLiteral("Выполнять команды на выбранных компьютерах"),
								QStringLiteral(":/distribute-files.png"))),
	m_blockFeature(labFeature(QStringLiteral("LabBlock"), "8c2c7a4e-33a4-4a8f-9b53-0a2f4a8f6c06",
							  QStringLiteral("Блокировка"),
							  QStringLiteral("Закрыть на уроке выбранные сайты и программы"),
							  QStringLiteral(":/file-finished.png"), Feature::Flag::AllComponents)),
	m_castFeature(QStringLiteral("LabScreenCast"), Feature::Flags(Feature::Flag::Meta) | Feature::Flag::AllComponents, ScreenCast::featureUid(),
				  Feature::Uid(), QStringLiteral("Трансляция экрана преподавателя"), {}, {}, {}),
	m_features({m_examFeature, m_recordFeature, m_updateFeature, m_installFeature, m_consoleFeature, m_blockFeature, m_castFeature})
{
	// Configurator в цветах нашего Master; после запуска: VeyonCore задаёт свои стили позже загрузки плагинов
	if (VeyonCore::component() == VeyonCore::Component::Configurator)
	{
		QTimer::singleShot(0, this, []() { ConfiguratorTheme::apply(); });
	}
	// после перезагрузки посреди экзамена политика не должна остаться; преподаватель повторит команду сам
	// значок службы в трее живёт не в сервере, а в рабочем процессе сеанса (veyon-worker): подменяем его на значок колледжа
	// и дописываем «CCU» в подсказку; сервер время от времени ставит подсказку заново — поэтому проверка повторяется
	if (VeyonCore::component() == VeyonCore::Component::Worker)
	{
		auto tray = new QTimer(this);
		connect(tray, &QTimer::timeout, this, []() {
			static const QIcon logo(QStringLiteral(":/brand/logo.png"));
			const auto icons = VeyonCore::builtinFeatures().systemTrayIcon().findChildren<QSystemTrayIcon*>();
			for (auto icon : icons)
			{
				if (icon->toolTip().isEmpty() == false && icon->toolTip().contains(QStringLiteral("CCU")) == false)
				{
					icon->setIcon(logo);
					icon->setToolTip(QString(icon->toolTip()).replace(QStringLiteral("Veyon"), QStringLiteral("Veyon CCU")));
				}
			}
		});
		tray->start(3000);
	}
	if (VeyonCore::component() == VeyonCore::Component::Server)
	{
		ExamGuard::clearPolicy();
		ManagementAccess::expire();
		// блокировка урока переживает перезагрузку; снимается по сроку или кнопкой
		m_block = new LessonBlock(QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE"), this);
		m_block->restore();
		auto expiry = new QTimer(this);
		connect(expiry, &QTimer::timeout, this, []() { ManagementAccess::expire(); });
		expiry->start(60 * 60 * 1000);
	}
}



LabPlugin::~LabPlugin()
{
	stopRecording();
}



// Свой ПК преподавателя убирается без поиска имён в сети (master/src/OwnComputers.h)
static void removeTeacherComputers(ComputerControlInterfaceList& computers)
{
	removeOwnComputers(computers);
}



static bool openInstallPanel(VeyonMasterInterface& master, const ComputerControlInterfaceList& computers, const QString& installer, bool update);



bool LabPlugin::startFeature(VeyonMasterInterface& master, const Feature& feature,
							 const ComputerControlInterfaceList& computerControlInterfaces)
{
	if (hasFeature(feature.uid()) == false)
	{
		return false;
	}

	// компьютер преподавателя не записываем и не переустанавливаем из-под самого себя
	auto computers = computerControlInterfaces;
	removeTeacherComputers(computers);

	if (feature.uid() == m_examFeature.uid())
	{
		startExam(master, computers);
	}
	else if (feature.uid() == m_blockFeature.uid())
	{
		showBlock(master, computers);
	}
	else if (feature.uid() == m_recordFeature.uid())
	{
		startRecording(master, computers);
	}
	else if (feature.uid() == m_consoleFeature.uid())
	{
		console(master, computers);
	}
	else
	{
		// установка и обновление идут через временную общую папку в «Панели управления»: установщик на ПК не копируется.
		// Прежний путь (копия по WinRM) остаётся только если панели нет
		const auto update = feature.uid() == m_updateFeature.uid();
		// LAB_UPDATE_WINRM=1: один раз поставить новый плагин на ПК, где его ещё нет (они не умеют брать установщик из папки)
		if (qEnvironmentVariableIntValue("LAB_UPDATE_WINRM") == 1)
		{
			install(master, computers, update);
			return true;
		}
		QString installer;
		if (update)
		{
			installer = QFileDialog::getOpenFileName(master.mainWindow(), m_updateFeature.displayName(),
													 QStandardPaths::writableLocation(QStandardPaths::DownloadLocation),
													 QStringLiteral("Установщик Veyon (veyon-*setup.exe)"));
			if (installer.isEmpty())
			{
				return true;
			}
		}
		if (openInstallPanel(master, computers, installer, update) == false)
		{
			install(master, computers, update);
		}
	}

	return true;
}



// «Панель управления» на вкладке «Установить программу» (для обновления Veyon — с выбранным установщиком)
static bool openInstallPanel(VeyonMasterInterface& master, const ComputerControlInterfaceList& computers, const QString& installer, bool update)
{
	const auto features = VeyonCore::featureManager().features();
	for (const auto& feature : features)
	{
		if (feature.name() == QStringLiteral("RemoteSettings"))
		{
			QCoreApplication::instance()->setProperty("labPanelStart", update ? QStringLiteral("update") : QStringLiteral("install"));
			QCoreApplication::instance()->setProperty("labPanelInstaller", installer);
			VeyonCore::featureManager().startFeature(master, feature, computers);
			return true;
		}
	}
	return false;
}



// окно «идёт …»: не мешает работать, закрытие его только прячет
static CommandDialog* statusWindow(VeyonMasterInterface& master, MapTheme::Icon icon, const QString& title,
								   const QString& stopText, const ComputerControlInterfaceList& computers)
{
	auto dialog = new CommandDialog(icon, title, stopText, master, computers);
	dialog->setWindowModality(Qt::NonModal);
	dialog->cancelButton()->setText(QStringLiteral("Скрыть окно"));
	// остановка только по явному нажатию: ни Enter по умолчанию, ни проверка связи тут не нужны
	dialog->actionButton()->disconnect(dialog);
	dialog->actionButton()->setDefault(false);
	dialog->actionButton()->setAutoDefault(false);
	return dialog;
}



void LabPlugin::startExam(VeyonMasterInterface& master, const ComputerControlInterfaceList& computers)
{
	if (m_examDialog)
	{
		m_examDialog->show();
		m_examDialog->raise();
		return;
	}

	const auto title = m_examFeature.displayName();
	if (computers.isEmpty())
	{
		QMessageBox::information(master.mainWindow(), title, QStringLiteral("Нет компьютеров."));
		return;
	}

	// адрес переживает перезапуск; тот же файл правят «Настройки» изменённого Veyon Master
	QSettings settings(VeyonCore::filesystem().expandPath(VeyonCore::config().userConfigurationDirectory()) +
						   QStringLiteral("/Lab.ini"), QSettings::IniFormat);
	// ExamUrl — один адрес, его правят «Настройки»; весь список лежит рядом и действует, пока первый адрес тот же
	const auto first = settings.value(QStringLiteral("ExamUrl"), m_examSites.value(0)).toString();
	auto saved = settings.value(QStringLiteral("ExamSiteList")).toStringList();
	if (saved.value(0) != first)
	{
		saved = first.isEmpty() ? QStringList{} : QStringList{first};
	}

	CommandDialog dialog(MapTheme::Icon::Shield, QStringLiteral("Запустить экзамен"), QStringLiteral("Запустить экзамен"),
						 master, computers);
	// две колонки: сайты и программы, в обеих отмечают нужное
	dialog.setMinimumWidth(920);
	auto columns = new QHBoxLayout;
	columns->setSpacing(16);
	auto siteColumn = new QVBoxLayout;
	auto programColumn = new QVBoxLayout;
	siteColumn->setSpacing(8);
	programColumn->setSpacing(8);
	columns->addLayout(siteColumn, 1);
	columns->addLayout(programColumn, 1);
	dialog.body()->addLayout(columns);

	const auto historyKey = QStringLiteral("ExamSites");
	auto label = new QLabel(QStringLiteral("Сайты"));
	label->setProperty("kind", QStringLiteral("subheading"));
	auto forget = new QPushButton(QStringLiteral("Очистить недавние"));
	forget->setObjectName(QStringLiteral("recentClear"));
	forget->setProperty("kind", QStringLiteral("link"));
	forget->setAutoDefault(false);
	forget->setCursor(Qt::PointingHandCursor);
	siteColumn->addWidget(label);

	// тот же список с галочками, что и у программ, но спрашивать компьютеры не о чем
	auto address = new ProgramPicker(ComputerControlInterfaceList{});
	address->setObjectName(QStringLiteral("sitePicker"));
	auto error = static_cast<QLabel*>(nullptr);
	address->setCheckable([&error](const QString& typed) {
		static const QRegularExpression spaces(QStringLiteral("\\s+"));
		QStringList result;
		const auto parts = typed.split(spaces, Qt::SkipEmptyParts);
		for (const auto& part : parts)
		{
			const auto url = QUrl::fromUserInput(part);
			if (ExamGuard::isAllowedUrl(url) == false)
			{
				CommandDialog::showError(error, QStringLiteral("Нужен адрес сайта, например https://example.com, а не «%1»")
													.arg(part.left(60)));
				return QStringList{};
			}
			result.append(url.toString());
		}
		return result;
	});
	auto siteInput = address->findChild<QLineEdit*>(QStringLiteral("programSearch"));
	siteInput->setObjectName(QStringLiteral("commandValue"));
	siteInput->setPlaceholderText(QStringLiteral("Впишите адрес и нажмите Enter"));
	address->findChild<QListWidget*>(QStringLiteral("programList"))->setObjectName(QStringLiteral("siteList"));
	address->findChild<QLabel*>(QStringLiteral("programStatus"))->setText({});
	address->findChild<QLabel*>(QStringLiteral("programStatus"))->setObjectName(QStringLiteral("siteStatus"));
	address->findChild<QLabel*>(QStringLiteral("siteStatus"))->hide();
	address->setChosen(saved);
	address->offer(CommandHistory::read(*master.userConfigurationObject(), historyKey));
	label->setBuddy(siteInput);
	siteColumn->addWidget(address);
	// ниже списка: кнопка, созданная раньше поля, забрала бы себе первый Tab
	siteColumn->addWidget(forget, 0, Qt::AlignLeft);
	siteColumn->addStretch();
	QObject::connect(forget, &QPushButton::clicked, &dialog, [&master, address, historyKey]() {
		CommandHistory::clear(*master.userConfigurationObject(), historyKey);
		address->forget();
	});

	auto programsLabel = new QLabel(QStringLiteral("Программы"));
	programsLabel->setProperty("kind", QStringLiteral("subheading"));
	programColumn->addWidget(programsLabel);
	auto programs = new ProgramPicker(computers);
	programs->setObjectName(QStringLiteral("examPrograms"));
	programs->setCheckable([](const QString& typed) { return QStringList{typed}; });
	programs->setChosen(settings.value(QStringLiteral("ExamPrograms")).toString()
							.split(QLatin1Char('\n'), Qt::SkipEmptyParts));
	programsLabel->setBuddy(programs->findChild<QLineEdit*>(QStringLiteral("programSearch")));
	programColumn->addWidget(programs);
	programColumn->addStretch();

	error = dialog.addError(dialog.body(), "commandError");
	CommandDialog::markField(error, siteInput);
	connect(siteInput, &QLineEdit::textChanged, error, &QWidget::hide);
	auto hint = new QLabel(computers.size() == 1 ? QStringLiteral("На этом ПК откроется режим экзамена и начнётся запись экрана.")
												 : QStringLiteral("На этих ПК откроется режим экзамена и начнётся запись экранов."));
	hint->setProperty("kind", QStringLiteral("muted"));
	dialog.body()->addWidget(hint);
	const auto summary = dialog.summary();
	const auto count = [summary, address, programs]() {
		summary->setText(QStringLiteral("Выбрано: сайтов %1, программ %2")
							 .arg(address->chosen().size()).arg(programs->chosen().size()));
	};
	address->changed = [count, error]() {
		error->hide();
		count();
	};
	programs->changed = address->changed;
	count();

	QStringList sites;
	dialog.validate = [&sites, address, programs, &error]() {
		CommandDialog::showError(error, {});
		if (address->commit() == false || programs->commit() == false)
		{
			return false;
		}
		sites.clear();
		QString problem;
		const auto chosen = address->chosen();
		for (const auto& line : chosen)
		{
			const auto url = QUrl::fromUserInput(line);
			if (ExamGuard::isAllowedUrl(url) == false)
			{
				problem = QStringLiteral("Нужен адрес сайта, например https://example.com, а не «%1»").arg(line.left(60));
				break;
			}
			if (sites.contains(url.toString()) == false)
			{
				sites.append(url.toString());
			}
		}
		if (problem.isEmpty() && sites.size() > ExamMaximumSites)
		{
			problem = QStringLiteral("Не больше %1 сайтов").arg(ExamMaximumSites);
		}
		else if (problem.isEmpty() && sites.isEmpty() && programs->chosen().isEmpty())
		{
			problem = QStringLiteral("Укажите сайт или программу");
		}
		CommandDialog::showError(error, problem);
		return problem.isEmpty();
	};
	if (dialog.exec() != QDialog::Accepted)
	{
		return;
	}
	// с конца, чтобы первый сайт оказался в недавних сверху
	for (auto site = sites.crbegin(); site != sites.crend(); ++site)
	{
		CommandHistory::add(*master.userConfigurationObject(), historyKey, *site);
	}

	m_examSites = sites;
	m_examPrograms = programs->chosen();
	settings.setValue(QStringLiteral("ExamUrl"), m_examSites.value(0));
	settings.setValue(QStringLiteral("ExamSiteList"), m_examSites);
	settings.setValue(QStringLiteral("ExamPrograms"), m_examPrograms.join(QLatin1Char('\n')));
	m_examComputers = computers;

	auto status = statusWindow(master, MapTheme::Icon::Shield, QStringLiteral("Идёт экзамен"),
							   QStringLiteral("Закончить экзамен"), computers);
	m_examDialog = status;
	// таймер, «запись включена» и сколько ПК на связи
	auto clockRow = new QHBoxLayout;
	auto clock = new QLabel(QStringLiteral("00:00:00"));
	clock->setObjectName(QStringLiteral("examClock"));
	clock->setStyleSheet(QStringLiteral("font-family: Manrope; font-size: 40px; font-weight: 800;"));
	auto recording = new QLabel(QStringLiteral("Запись включена"));
	recording->setProperty("kind", QStringLiteral("online"));
	clockRow->addWidget(clock);
	clockRow->addWidget(recording, 0, Qt::AlignVCenter);
	clockRow->addStretch();
	status->body()->addLayout(clockRow);
	QStringList names;
	for (const auto& program : std::as_const(m_examPrograms))
	{
		names.append(QDir::fromNativeSeparators(program).section(QLatin1Char('/'), -1));
	}
	auto shown = m_examSites;
	if (names.isEmpty() == false)
	{
		shown.append(QStringLiteral("Программы: ") + names.join(QStringLiteral(", ")));
	}
	auto site = new QLabel(shown.join(QLatin1Char('\n')));
	site->setTextFormat(Qt::PlainText);
	site->setWordWrap(true);
	status->body()->addWidget(site);
	auto online = new QLabel;
	online->setObjectName(QStringLiteral("examOnline"));
	online->setProperty("kind", QStringLiteral("subheading"));
	status->body()->addWidget(online);
	// где режим действительно открылся, сообщает сам ПК: без lab.dll команда молча пропадает
	auto opened = new QLabel;
	opened->setObjectName(QStringLiteral("examOpened"));
	status->body()->addWidget(opened);
	auto missing = new QLabel;
	missing->setObjectName(QStringLiteral("examMissing"));
	missing->setProperty("kind", QStringLiteral("error"));
	missing->setTextFormat(Qt::PlainText);
	missing->setWordWrap(true);
	missing->hide();
	status->body()->addWidget(missing);
	auto hide = new QLabel(QStringLiteral("Окно можно скрыть, экзамен продолжится. Не закрывайте Veyon Master, пока идёт запись."));
	hide->setProperty("kind", QStringLiteral("muted"));
	hide->setWordWrap(true);
	status->body()->addWidget(hide);
	auto since = QDateTime::currentDateTime();
	auto refresh = [status, clock, online, opened, missing, since, computers, feature = m_examFeature.uid()]() {
		const auto seconds = since.secsTo(QDateTime::currentDateTime());
		clock->setText(QStringLiteral("%1:%2:%3").arg(seconds / 3600, 2, 10, QLatin1Char('0'))
						   .arg(seconds / 60 % 60, 2, 10, QLatin1Char('0')).arg(seconds % 60, 2, 10, QLatin1Char('0')));
		int connected = 0;
		int active = 0;
		QStringList failed;
		for (const auto& computer : computers)
		{
			if (computer->state() != ComputerControlInterface::State::Connected)
			{
				continue;
			}
			++connected;
			if (computer->activeFeatures().contains(feature))
			{
				++active;
			}
			else
			{
				failed.append(computer->computerName());
			}
		}
		online->setText(QStringLiteral("На связи: %1 из %2").arg(connected).arg(computers.size()));
		opened->setText(QStringLiteral("Режим экзамена открыт: %1 из %2").arg(active).arg(computers.size()));

		// первые секунды ПК ещё запускают режим
		const auto warn = seconds >= ExamStartGraceSeconds && failed.isEmpty() == false;
		if (warn)
		{
			const auto more = failed.size() - ExamNamesShown;
			missing->setText(QStringLiteral("Экзамен не открылся: %1%2. Проверьте, что там вошёл ученик и установлен lab.dll.")
								 .arg(failed.mid(0, ExamNamesShown).join(QStringLiteral(", ")),
									  more > 0 ? QStringLiteral(" и ещё %1").arg(more) : QString()));
		}
		if (missing->isHidden() == warn)
		{
			missing->setVisible(warn);
			status->adjustSize();
		}
	};
	auto tick = new QTimer(status);
	connect(tick, &QTimer::timeout, status, refresh);
	tick->start(1000);
	refresh();
	status->actionButton()->setProperty("kind", QStringLiteral("destructive"));
	connect(status->actionButton(), &QPushButton::clicked, this, [this]() { stopExam(); });

	const auto send = [this]() {
		sendFeatureMessage(FeatureMessage{m_examFeature.uid(), FeatureCommand::StartExam}
							   .addArgument(Argument::Url, m_examSites.value(0))
							   .addArgument(Argument::Sites, m_examSites)
							   .addArgument(Argument::Programs, m_examPrograms),
						   m_examComputers);
	};
	// повтор возвращает режим на ПК, который перезагрузили или где завершили процесс
	auto heartbeat = new QTimer(m_examDialog);
	connect(heartbeat, &QTimer::timeout, this, send);
	heartbeat->start(ExamHeartbeatMs);
	send();

	connect(&master, &VeyonMasterInterface::computerControlListModelAboutToReset, m_examDialog, [this]() { stopExam(); });

	startRecording(master, computers, false);
	m_examDialog->show();
}



void LabPlugin::stopExam()
{
	if (m_examDialog == nullptr)
	{
		return;
	}

	sendFeatureMessage(FeatureMessage{m_examFeature.uid(), FeatureCommand::StopExam}, m_examComputers);
	m_examComputers.clear();
	m_examDialog->hide();
	m_examDialog->deleteLater();
	m_examDialog = nullptr;
	stopRecording();
}



void LabPlugin::showBlock(VeyonMasterInterface& master, const ComputerControlInterfaceList& computers)
{
	if (computers.isEmpty())
	{
		QMessageBox::information(master.mainWindow(), m_blockFeature.displayName(), QStringLiteral("Нет компьютеров."));
		return;
	}
	delete m_blockDialog;
	m_blockDialog = new BlockDialog(master, computers);
	m_blockDialog->setAttribute(Qt::WA_DeleteOnClose);
	m_blockDialog->block = [this, computers](const QStringList& sites, const QStringList& programs, int minutes, bool close) {
		blockLesson(computers, sites, programs, minutes, close);
	};
	m_blockDialog->unblock = [this, computers]() { unblockLesson(computers); };
	m_blockDialog->show();
}



void LabPlugin::blockLesson(const ComputerControlInterfaceList& computers, const QStringList& sites,
							const QStringList& programs, int minutes, bool closeBrowsers)
{
	sendFeatureMessage(FeatureMessage{m_blockFeature.uid(), FeatureCommand::Block}
						   .addArgument(Argument::Sites, sites)
						   .addArgument(Argument::Programs, programs)
						   .addArgument(Argument::Minutes, minutes)
						   .addArgument(Argument::CloseBrowsers, closeBrowsers),
					   computers);
}



void LabPlugin::unblockLesson(const ComputerControlInterfaceList& computers)
{
	sendFeatureMessage(FeatureMessage{m_blockFeature.uid(), FeatureCommand::Unblock}, computers);
}



void LabPlugin::listPrograms(const ComputerControlInterfaceList& computers)
{
	sendFeatureMessage(FeatureMessage{m_blockFeature.uid(), FeatureCommand::ListPrograms}, computers);
}



bool LabPlugin::handleFeatureMessage(ComputerControlInterface::Pointer computerControlInterface,
									 const FeatureMessage& message)
{
	if (message.featureUid() != m_blockFeature.uid())
	{
		return false;
	}
	const auto host = computerControlInterface->computer().hostName();
	if (message.command<FeatureCommand>() == FeatureCommand::Programs)
	{
		Q_EMIT programsListed(host, message.argument(Argument::Programs).toStringList());
	}
	else if (message.command<FeatureCommand>() == FeatureCommand::BlockStatus && m_blockDialog)
	{
		m_blockDialog->answered(host, message.argument(Argument::Blocked).toBool());
	}
	return true;
}



void LabPlugin::allowManagement(const ComputerControlInterfaceList& computers, const std::function<void()>& next)
{
	QStringList addresses;
	const auto all = QNetworkInterface::allAddresses();
	for (const auto& address : all)
	{
		if (address.protocol() == QAbstractSocket::IPv4Protocol && !address.isLoopback() && !address.isLinkLocal())
		{
			addresses.append(address.toString());
		}
	}
	sendFeatureMessage(FeatureMessage{m_consoleFeature.uid(), FeatureCommand::AllowManagement}
						   .addArgument(Argument::Addresses, addresses), computers);
	// сообщение уходит из очереди соединения, а правило на ученическом ПК появляется не мгновенно
	QTimer::singleShot(2000, this, next);
}



bool LabPlugin::handleFeatureMessage(VeyonServerInterface& server, const MessageContext& messageContext,
									 const FeatureMessage& message)
{
	if (message.featureUid() == m_consoleFeature.uid() &&
		message.command<FeatureCommand>() == FeatureCommand::AllowManagement)
	{
		// адрес, с которого преподаватель подключён; если это не IPv4 — адреса, которые он назвал сам
		bool ipv4 = false;
		const auto socket = qobject_cast<QAbstractSocket*>(messageContext.ioDevice());
		const auto peer = socket ? socket->peerAddress().toIPv4Address(&ipv4) : 0;
		ManagementAccess::allow(ipv4 ? QStringList{QHostAddress(peer).toString()}
									 : ManagementAccess::sameNetwork(message.argument(Argument::Addresses).toStringList()));
		return true;
	}

	if (message.featureUid() == m_blockFeature.uid())
	{
		const auto command = message.command<FeatureCommand>();
		if (command == FeatureCommand::ListPrograms)
		{
			server.sendFeatureMessageReply(messageContext, FeatureMessage{m_blockFeature.uid(), FeatureCommand::Programs}
															   .addArgument(Argument::Programs, installedPrograms()));
		}
		else if (m_block && (command == FeatureCommand::Block || command == FeatureCommand::Unblock))
		{
			if (command == FeatureCommand::Block)
			{
				m_block->apply(message.argument(Argument::Sites).toStringList(),
							   message.argument(Argument::Programs).toStringList(),
							   message.argument(Argument::Minutes).toInt());
				if (message.argument(Argument::CloseBrowsers).toBool())
				{
					LessonBlock::closeBrowsers();
				}
			}
			else
			{
				m_block->clear();
			}
			server.sendFeatureMessageReply(messageContext,
										   FeatureMessage{m_blockFeature.uid(), FeatureCommand::BlockStatus}
											   .addArgument(Argument::Blocked, command == FeatureCommand::Block));
		}
		return true;
	}

	if (message.featureUid() == m_castFeature.uid())
	{
		// окно нужно в сеансе ученика; без вошедшего пользователя показывать некому
		if (message.command<int>() == ScreenCast::Start && VeyonCore::platform().sessionFunctions().currentSessionHasUser())
		{
			server.featureWorkerManager().sendMessageToUnmanagedSessionWorker(message);
		}
		else if (message.command<int>() == ScreenCast::SourceStart && VeyonCore::platform().sessionFunctions().currentSessionHasUser())
		{
			server.featureWorkerManager().sendMessageToUnmanagedSessionWorker(message);
		}
		else if ((message.command<int>() == ScreenCast::Stop || message.command<int>() == ScreenCast::SourceStop) &&
				 server.featureWorkerManager().isWorkerRunning(m_castFeature.uid()))
		{
			server.featureWorkerManager().sendMessageToUnmanagedSessionWorker(message);
		}
		return true;
	}

	if (message.featureUid() != m_examFeature.uid())
	{
		return false;
	}

	// политика браузера ставится здесь, с правами системы, до запуска браузера; без повторов команды
	// от преподавателя она сама снимается, как и режим экзамена на ПК
	if (message.command<FeatureCommand>() == FeatureCommand::StopExam)
	{
		ExamGuard::clearPolicy();
		// экзамен убрал и список запрещённых сайтов урока — вернуть его
		m_block->restore();
		delete m_policyTimeout;
		m_policyTimeout = nullptr;
	}
	else if (const auto sites = examSites(message.argument(Argument::Sites).toStringList(),
										  message.argument(Argument::Url).toString());
			 sites.isEmpty() == false && std::all_of(sites.begin(), sites.end(), ExamGuard::isAllowedUrl))
	{
		ExamGuard::applyPolicy(sites);
		// applyPolicy начинает с чистого списка: запрещённые на уроке сайты добавляются снова
		m_block->restore();
		if (m_policyTimeout == nullptr)
		{
			m_policyTimeout = new QTimer(this);
			m_policyTimeout->setSingleShot(true);
			connect(m_policyTimeout, &QTimer::timeout, this, [this]() {
				ExamGuard::clearPolicy();
				m_block->restore();
			});
		}
		m_policyTimeout->start(ExamTimeoutMs);
	}

	// обработчик работает с правами ученика: браузер нельзя запускать от имени системы
	if (VeyonCore::platform().sessionFunctions().currentSessionHasUser())
	{
		server.featureWorkerManager().sendMessageToUnmanagedSessionWorker(message);
	}

	return true;
}



// адреса ПК преподавателя из команды: только IPv4, сначала - из своей подсети /24
static QStringList castHosts(const FeatureMessage& message)
{
	QStringList hosts;
	for (const auto& host : message.argument(ScreenCast::Hosts).toStringList())
	{
		if (QHostAddress(host).protocol() == QAbstractSocket::IPv4Protocol)
		{
			hosts.append(host);
		}
	}
	// у ПК преподавателя бывает несколько адресов (VirtualBox и т. п.): сначала - из своей подсети /24
	QSet<quint32> own;
	for (const auto& address : QNetworkInterface::allAddresses())
	{
		if (address.protocol() == QAbstractSocket::IPv4Protocol && address.isLoopback() == false)
		{
			own.insert(address.toIPv4Address() >> 8);
		}
	}
	std::stable_sort(hosts.begin(), hosts.end(), [&own](const QString& a, const QString& b) {
		return own.contains(QHostAddress(a).toIPv4Address() >> 8) && own.contains(QHostAddress(b).toIPv4Address() >> 8) == false;
	});
	return hosts;
}



// Повтор той же команды (Master шлёт её раз в 10 с) окно не трогает; новый ключ - новый показ
void LabPlugin::startCast(const FeatureMessage& message)
{
	const auto token = message.argument(ScreenCast::Token).toString();
	static const QRegularExpression hex32(QStringLiteral("^[0-9a-f]{32}$"));
	if (hex32.match(token).hasMatch() == false)
	{
		return;
	}
	if (m_castWindow && token == m_castToken)
	{
		return;
	}
	stopCast(false);
	m_castToken = token;
	const auto fullscreen = message.argument(ScreenCast::Fullscreen).toBool();
	const auto hosts = castHosts(message);
	ScreenCastView* view = nullptr;
	if (fullscreen)
	{
		// как штатная «Демонстрация»: окно на весь экран, ввод заблокирован, пока идёт показ
		auto lock = new LockWidget(LockWidget::NoBackground);
		lock->setWindowTitle(QStringLiteral("Экран преподавателя"));
		auto layout = new QVBoxLayout(lock);
		layout->setContentsMargins(0, 0, 0, 0);
		view = new ScreenCastView(hosts, message.argument(ScreenCast::Port).toInt(), token, true, lock);
		layout->addWidget(view);
		m_castWindow = lock;
	}
	else
	{
		view = new ScreenCastView(hosts, message.argument(ScreenCast::Port).toInt(), token, false);
		view->setWindowIcon(QIcon(QStringLiteral(":/brand/logo.png")));
		view->show();
		m_castWindow = view;
	}
	m_castWindow->setAttribute(Qt::WA_DeleteOnClose);
	// поток кончился (преподаватель остановил, связи нет) - окно закрывается, блокировка снимается
	connect(view, &ScreenCastView::finished, this, [this]() { stopCast(); }, Qt::QueuedConnection);
	// ученик закрыл окно (только в оконном режиме) - показ на этом ПК кончился
	connect(m_castWindow, &QObject::destroyed, this, [this]() {
		if (m_castWindow == nullptr)
		{
			quitIfIdle();
		}
	});
	VeyonCore::platform().coreFunctions().raiseWindow(m_castWindow, fullscreen);
	VeyonCore::platform().coreFunctions().disableScreenSaver();
	view->start();
}



void LabPlugin::stopCast(bool quit)
{
	if (m_castWindow)
	{
		auto window = m_castWindow.data();
		m_castWindow = nullptr;
		VeyonCore::platform().coreFunctions().restoreScreenSaverSettings();
		delete window; // ScreenCastView ждёт свой поток приёма в деструкторе
	}
	m_castToken.clear();
	if (quit)
	{
		quitIfIdle();
	}
}



// рабочий процесс этой функции больше не нужен: нет ни окна показа, ни передачи своего экрана
void LabPlugin::quitIfIdle()
{
	QTimer::singleShot(0, qApp, [this]() {
		if (m_castWindow == nullptr && (m_source == nullptr || m_source->running() == false))
		{
			QCoreApplication::quit();
		}
	});
}



// Повтор той же команды (раз в 10 с) передачу не трогает; новый ключ - заново
void LabPlugin::startSource(const FeatureMessage& message)
{
	const auto token = message.argument(ScreenCast::RelayToken).toString();
	static const QRegularExpression hex32(QStringLiteral("^[0-9a-f]{32}$"));
	if (hex32.match(token).hasMatch() == false)
	{
		return;
	}
	if (m_source && m_source->running() && m_source->token() == token)
	{
		return;
	}
	stopSource(false);
	m_source = std::make_unique<ScreenCastSource>(castHosts(message), message.argument(ScreenCast::Port).toInt(), token);
	// показ сняли, а Master молчит - передача остановилась сама
	m_source->onFinished = [this]() { QMetaObject::invokeMethod(this, [this]() { stopSource(); }, Qt::QueuedConnection); };
	m_source->start();
}



void LabPlugin::stopSource(bool quit)
{
	if (m_source)
	{
		auto source = std::move(m_source);
		source->stop();
	}
	if (quit)
	{
		quitIfIdle();
	}
}



bool LabPlugin::handleFeatureMessage(VeyonWorkerInterface& worker, const FeatureMessage& message)
{
	Q_UNUSED(worker)

	if (message.featureUid() == m_castFeature.uid())
	{
		switch (message.command<int>())
		{
		case ScreenCast::Start:
			startCast(message);
			break;
		case ScreenCast::SourceStart:
			startSource(message);
			break;
		case ScreenCast::SourceStop:
			stopSource();
			break;
		default:
			stopCast();
			break;
		}
		return true;
	}

	if (message.featureUid() != m_examFeature.uid())
	{
		return false;
	}

	const auto quit = [this]() {
		delete m_guard;
		m_guard = nullptr;
		QCoreApplication::quit();
	};

	if (message.command<FeatureCommand>() == FeatureCommand::StopExam)
	{
		quit();
		return true;
	}

	if (m_guard == nullptr)
	{
		m_guard = new ExamGuard(this);
		m_examTimeout = new QTimer(m_guard);
		m_examTimeout->setSingleShot(true);
		connect(m_examTimeout, &QTimer::timeout, this, quit, Qt::QueuedConnection);
	}

	if (m_guard->start(examSites(message.argument(Argument::Sites).toStringList(),
								 message.argument(Argument::Url).toString()),
					   message.argument(Argument::Programs).toStringList()) == false)
	{
		// без браузера режима нет: обработчик завершается, и преподаватель видит этот ПК среди не открывших
		vCritical() << "failed to start exam mode";
		quit();
		return true;
	}
	m_examTimeout->start(ExamTimeoutMs);

	return true;
}



void LabPlugin::startRecording(VeyonMasterInterface& master, const ComputerControlInterfaceList& computers, bool ask)
{
	if (m_recorder)
	{
		if (m_recordingDialog)
		{
			m_recordingDialog->show();
			m_recordingDialog->raise();
		}
		return;
	}

	if (computers.isEmpty())
	{
		QMessageBox::information(master.mainWindow(), m_recordFeature.displayName(), QStringLiteral("Нет компьютеров для записи."));
		return;
	}

	auto ffmpeg = QCoreApplication::applicationDirPath() + QStringLiteral("/ffmpeg.exe");
	if (QFile::exists(ffmpeg) == false)
	{
		ffmpeg = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
	}

	if (ffmpeg.isEmpty())
	{
		QMessageBox::critical(master.mainWindow(), m_recordFeature.displayName(),
							  QStringLiteral("Запись не начата: нет ffmpeg.exe в папке Veyon."));
		return;
	}

	// качество и папка запоминаются; перед началом видно, сколько места займёт час записи
	QSettings settings(QStringLiteral("Veyon CCU"), QStringLiteral("record"));
	// LAB_RECORDINGS_DIR - папка для проверок (mapcheck): выбор не сохраняется
	const auto forced = qEnvironmentVariable("LAB_RECORDINGS_DIR");
	auto root = forced.isEmpty() ? settings.value(QStringLiteral("folder")).toString() : forced;
	if (root.isEmpty())
	{
		root = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation) + QStringLiteral("/Veyon-записи");
	}
	CommandDialog dialog(MapTheme::Icon::Camera, m_recordFeature.displayName(), QStringLiteral("Начать запись"), master, computers);
	auto qualityBox = new MapTheme::ComboBox;
	qualityBox->setObjectName(QStringLiteral("recordQuality"));
	qualityBox->setAccessibleName(QStringLiteral("Качество записи"));
	for (const auto& q : Recorder::Qualities)
	{
		qualityBox->addItem(QString::fromUtf8(q.title), QString::fromLatin1(q.key));
	}
	qualityBox->setCurrentIndex(std::max(0, qualityBox->findData(settings.value(QStringLiteral("quality"), QStringLiteral("normal")))));
	dialog.body()->addWidget(qualityBox);
	auto folderRow = new QHBoxLayout;
	auto folderLabel = new QLabel;
	folderLabel->setObjectName(QStringLiteral("recordFolder"));
	folderLabel->setWordWrap(true);
	auto folderButton = new QPushButton(QStringLiteral("Изменить папку…"));
	folderButton->setAutoDefault(false);
	folderRow->addWidget(folderLabel, 1);
	folderRow->addWidget(folderButton);
	dialog.body()->addLayout(folderRow);
	auto space = new QLabel;
	space->setObjectName(QStringLiteral("recordSpace"));
	space->setWordWrap(true);
	dialog.body()->addWidget(space);
	const int count = int(computers.size());
	const auto refresh = [&]() {
		folderLabel->setText(QStringLiteral("Папка: %1").arg(QDir::toNativeSeparators(root)));
		const auto& q = Recorder::quality(qualityBox->currentData().toString());
		const double perHour = double(q.mbPerHour) * count / 1024.0;
		QDir().mkpath(root);
		const QStorageInfo disk(root);
		const double freeGb = disk.isValid() ? double(disk.bytesAvailable()) / (1024.0 * 1024 * 1024) : -1;
		auto text = QStringLiteral("Час записи %1 ПК займёт примерно %2 ГБ.").arg(count).arg(perHour, 0, 'f', perHour < 10 ? 1 : 0);
		if (freeGb >= 0)
		{
			text += QStringLiteral(" Свободно на диске: %1 ГБ").arg(freeGb, 0, 'f', freeGb < 10 ? 1 : 0);
			if (freeGb < perHour * 1.5)
			{
				text += QStringLiteral(" — мало, хватит примерно на %1 мин. Выберите «Экономно» или другую папку.").arg(int(std::max(0.0, freeGb - 0.5) / perHour * 60));
				space->setProperty("kind", QStringLiteral("error"));
			}
			else
			{
				text += QStringLiteral(".");
				space->setProperty("kind", QStringLiteral("muted"));
			}
		}
		space->setText(text);
		space->style()->unpolish(space);
		space->style()->polish(space);
	};
	refresh();
	connect(qualityBox, &QComboBox::currentIndexChanged, &dialog, refresh);
	connect(folderButton, &QPushButton::clicked, &dialog, [&]() {
		const auto chosen = QFileDialog::getExistingDirectory(&dialog, QStringLiteral("Папка для записей"), root);
		if (chosen.isEmpty() == false)
		{
			root = chosen;
			refresh();
		}
	});
	auto openRoot = new QPushButton(QStringLiteral("Открыть папку записей"));
	openRoot->setObjectName(QStringLiteral("recordOpenFolder"));
	openRoot->setAutoDefault(false);
	dialog.addFooterButton(openRoot);
	connect(openRoot, &QPushButton::clicked, &dialog, [&]() {
		QDir().mkpath(root);
		QDesktopServices::openUrl(QUrl::fromLocalFile(root));
	});
	auto note = new QLabel(QStringLiteral("На время записи экраны ПК передаются в полном качестве, как в удалённом просмотре: "
										  "сеть и этот ПК загружены сильнее. Запись остановится сама, если на диске останется меньше 1 ГБ."));
	note->setWordWrap(true);
	note->setProperty("kind", QStringLiteral("muted"));
	dialog.body()->addWidget(note);
	if (ask && dialog.exec() != QDialog::Accepted)
	{
		return;
	}
	if (forced.isEmpty())
	{
		settings.setValue(QStringLiteral("quality"), qualityBox->currentData());
		settings.setValue(QStringLiteral("folder"), root);
	}

	const auto folder = root + QLatin1Char('/') + QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd_HH-mm-ss"));
	if (QDir().mkpath(folder) == false)
	{
		QMessageBox::critical(master.mainWindow(), m_recordFeature.displayName(),
							  QStringLiteral("Запись не начата: не удалось создать %1").arg(QDir::toNativeSeparators(folder)));
		return;
	}

	m_recorder = new Recorder(ffmpeg, folder, this, Recorder::quality(qualityBox->currentData().toString()));
	for (const auto& computer : computers)
	{
		// живой режим, как в удалённом просмотре: в мониторинге картинка обновляется раз в секунду, видео вышло бы рывками.
		// Другие окна (просмотр, демонстрация) могут вернуть прежний режим - поэтому проверка на каждом кадре
		const auto source = [computer]() {
			if (computer->updateMode() != ComputerControlInterface::UpdateMode::Live)
			{
				computer->setUpdateMode(ComputerControlInterface::UpdateMode::Live);
			}
			return computer->framebuffer();
		};
		m_recorded.append(computer);
		if (m_recorder->add(computer->computerName(), source) == false)
		{
			QMessageBox::critical(master.mainWindow(), m_recordFeature.displayName(),
								  QStringLiteral("Запись не начата: ffmpeg не запускается."));
			stopRecording();
			return;
		}
	}
	m_recorder->start();

	auto status = statusWindow(master, MapTheme::Icon::Camera, QStringLiteral("Идёт запись экранов"),
							   QStringLiteral("Остановить запись"), computers);
	m_recordingDialog = status;
	auto label = new QLabel(status);
	label->setWordWrap(true);
	auto openButton = new QPushButton(QStringLiteral("Открыть папку записи"), status);
	openButton->setAutoDefault(false);
	status->body()->addWidget(label);
	status->addFooterButton(openButton);

	const auto updateLabel = [this, label]() {
		if (m_recorder == nullptr)
		{
			return;
		}
		auto text = QStringLiteral("● Записываются компьютеры: %1\nОкно можно закрыть, запись продолжится.").arg(m_recorder->count());
		const QStorageInfo disk(m_recorder->folder());
		qint64 written = 0;
		for (const auto& file : QDir(m_recorder->folder()).entryInfoList({QStringLiteral("*.mp4")}, QDir::Files))
		{
			written += file.size();
		}
		text += QStringLiteral("\nЗаписано: %1 МБ · свободно на диске: %2 ГБ").arg(written / (1024 * 1024))
					.arg(double(disk.bytesAvailable()) / (1024.0 * 1024 * 1024), 0, 'f', 1);
		if (disk.isValid() && disk.bytesAvailable() < qint64(1024) * 1024 * 1024)
		{
			// диск почти полон: остановить, пока файлы ещё читаемы и Windows не встала
			const auto folder = m_recorder->folder();
			stopRecording();
			QMessageBox::warning(nullptr, m_recordFeature.displayName(),
								 QStringLiteral("Запись остановлена: на диске осталось меньше 1 ГБ.\nВидео сохранены в %1").arg(QDir::toNativeSeparators(folder)));
			return;
		}
		const auto failed = m_recorder->failed();
		if (failed.isEmpty() == false)
		{
			text += QStringLiteral("\n\nОШИБКА, не пишутся: ") + failed.join(QStringLiteral(", "));
			m_recordingDialog->show();
		}
		label->setText(text);
	};
	updateLabel();

	auto timer = new QTimer(m_recordingDialog);
	connect(timer, &QTimer::timeout, m_recordingDialog, updateLabel);
	timer->start(2000);

	connect(openButton, &QPushButton::clicked, m_recorder, [folder]() { QDesktopServices::openUrl(QUrl::fromLocalFile(folder)); });
	connect(status->actionButton(), &QPushButton::clicked, this, [this]() { stopRecording(); });

	// при смене списка компьютеров старые подключения пропадают
	connect(&master, &VeyonMasterInterface::computerControlListModelAboutToReset, m_recorder, [this]() { stopRecording(); });
	connect(qApp, &QCoreApplication::aboutToQuit, m_recorder, [this]() { stopRecording(); });

	m_recordingDialog->show();
}



void LabPlugin::stopRecording()
{
	if (m_recorder)
	{
		m_recorder->stop();
		m_recorder->deleteLater();
		m_recorder = nullptr;
		for (const auto& computer : std::as_const(m_recorded))
		{
			if (computer->updateMode() == ComputerControlInterface::UpdateMode::Live)
			{
				computer->setUpdateMode(ComputerControlInterface::UpdateMode::Monitoring);
			}
		}
		m_recorded.clear();
	}
	if (m_recordingDialog)
	{
		m_recordingDialog->hide();
		m_recordingDialog->deleteLater();
		m_recordingDialog = nullptr;
	}
}



// копирует скрипт из ресурсов и список компьютеров во временные файлы и возвращает аргументы PowerShell;
// пустой список — не получилось
static QStringList scriptArguments(QWidget* window, const QString& title, const QString& name, const QStringList& hosts,
								   const QStringList& parameters)
{
	const auto script = QDir::temp().filePath(QStringLiteral("veyon-lab-") + name);
	// свой файл на каждый запуск: второй запуск не должен подменить список первому
	const auto list = QDir::temp().filePath(QStringLiteral("veyon-lab-computers-%1.txt")
												.arg(QDateTime::currentMSecsSinceEpoch()));
	QFile::remove(script);
	QFile listFile(list);
	// общий файл обоих сценариев: они берут его из своей папки
	const auto trust = QDir::temp().filePath(QStringLiteral("lab-trust.ps1"));
	QFile::remove(trust);
	if (QFile::copy(QStringLiteral(":/") + name, script) == false ||
		QFile::copy(QStringLiteral(":/lab-trust.ps1"), trust) == false ||
		listFile.open(QIODevice::WriteOnly) == false)
	{
		QMessageBox::critical(window, title, QStringLiteral("Не удалось записать временные файлы."));
		return {};
	}
	// копии из ресурсов только для чтения, без этого их не получится заменить в следующий раз
	QFile::setPermissions(script, QFile::ReadOwner | QFile::WriteOwner);
	QFile::setPermissions(trust, QFile::ReadOwner | QFile::WriteOwner);
	listFile.write(hosts.join(QLatin1Char('\n')).toUtf8());
	listFile.close();

	return QStringList{QStringLiteral("-NoProfile"), QStringLiteral("-ExecutionPolicy"), QStringLiteral("Bypass"),
					   QStringLiteral("-File"), script, QStringLiteral("-ComputersFile"), list} + parameters;
}



void LabPlugin::console(VeyonMasterInterface& master, const ComputerControlInterfaceList& computers)
{
	const auto title = m_consoleFeature.displayName();
	QStringList hosts;
	for (const auto& computer : computers)
	{
		hosts.append(computer->computer().hostName());
	}
	if (hosts.isEmpty())
	{
		QMessageBox::information(master.mainWindow(), title, QStringLiteral("Нет компьютеров."));
		return;
	}

	CommandDialog dialog(MapTheme::Icon::Window, title, QStringLiteral("Открыть"), master, computers);
	// идёт по WinRM и нужна в том числе там, где Veyon не отвечает
	dialog.needsConnection = false;
	auto as = new MapTheme::ComboBox;
	as->setObjectName(QStringLiteral("consoleUser"));
	as->setAccessibleName(QStringLiteral("От чьего имени выполнять"));
	as->addItem(QStringLiteral("От имени администратора"), QStringLiteral("admin"));
	as->addItem(QStringLiteral("От имени вошедшего пользователя"), QStringLiteral("user"));
	dialog.body()->addWidget(as);
	auto hint = new QLabel(QStringLiteral("Откроется окно командной строки: команды выполняются сразу на всех выбранных ПК. "
										  "Нужен пароль админа из «Настроек»."));
	hint->setWordWrap(true);
	hint->setProperty("kind", QStringLiteral("muted"));
	dialog.body()->addWidget(hint);
	if (dialog.exec() != QDialog::Accepted)
	{
		return;
	}
	const auto window = master.mainWindow();
	const auto parameters = QStringList{QStringLiteral("-As"), as->currentData().toString()};
	const auto subtitle = QStringLiteral("%1 · %2").arg(as->currentText(), CommandDialog::targetText(computers, false));
	allowManagement(computers, [window, title, subtitle, hosts, parameters]() {
		const auto arguments = scriptArguments(window, title, QStringLiteral("console.ps1"), hosts,
											   parameters);
		if (arguments.isEmpty())
		{
			return;
		}
		auto console = new ConsoleWindow(title, subtitle, window);
		console->show();
		if (console->start(arguments) == false)
		{
			console->deleteLater();
			QMessageBox::critical(window, title, QStringLiteral("Не удалось запустить PowerShell."));
		}
	});
}



void LabPlugin::install(VeyonMasterInterface& master, const ComputerControlInterfaceList& computers, bool updateVeyon)
{
	const auto title = updateVeyon ? m_updateFeature.displayName() : m_installFeature.displayName();
	const auto window = master.mainWindow();

	QStringList hosts;
	QStringList names;
	for (const auto& computer : computers)
	{
		hosts.append(computer->computer().hostName());
		names.append(computer->computerName());
	}
	if (hosts.isEmpty())
	{
		QMessageBox::information(window, title, QStringLiteral("Нет компьютеров."));
		return;
	}

	const auto installer = QFileDialog::getOpenFileName(window, title, QStandardPaths::writableLocation(QStandardPaths::DownloadLocation),
														updateVeyon ? QStringLiteral("Установщик Veyon (veyon-*setup.exe)")
																	: QStringLiteral("Установщики (*.exe *.msi)"));
	if (installer.isEmpty())
	{
		return;
	}

	// официальный установщик Veyon очищает папку plugins, поэтому наши модули кладутся после него;
	// у своего установщика (veyon-lab-…) они внутри
	const auto own = updateVeyon && QFileInfo(installer).fileName().startsWith(QStringLiteral("veyon-lab-"), Qt::CaseInsensitive);
	const auto pluginDirectory = QDir::toNativeSeparators(QCoreApplication::applicationDirPath() + QStringLiteral("/plugins/"));
	QStringList plugins{pluginDirectory + QStringLiteral("lab.dll")};
	if (QFile::exists(pluginDirectory + QStringLiteral("filebrowser.dll")))
	{
		plugins.append(pluginDirectory + QStringLiteral("filebrowser.dll"));
	}
	if (QFile::exists(pluginDirectory + QStringLiteral("remotesettings.dll")))
	{
		plugins.append(pluginDirectory + QStringLiteral("remotesettings.dll"));
	}

	auto arguments = own ? QStringLiteral("/S /UPDATEONLY") : QStringLiteral("/S");

	CommandDialog dialog(updateVeyon ? MapTheme::Icon::Refresh : MapTheme::Icon::Download, title,
						 updateVeyon ? QStringLiteral("Обновить") : QStringLiteral("Установить"), master, computers);
	// установка идёт по WinRM и нужна в том числе там, где Veyon не отвечает
	dialog.needsConnection = false;
	auto file = new QLabel(QStringLiteral("Установщик: %1").arg(QFileInfo(installer).fileName()));
	file->setObjectName(QStringLiteral("installerName"));
	file->setTextFormat(Qt::PlainText);
	file->setWordWrap(true);
	dialog.body()->addWidget(file);
	QLineEdit* key = nullptr;
	if (updateVeyon == false && installer.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive))
	{
		auto label = new QLabel(QStringLiteral("Ключ тихой установки"));
		label->setObjectName(QStringLiteral("keyLabel"));
		label->setProperty("kind", QStringLiteral("subheading"));
		key = new QLineEdit(arguments);
		key->setObjectName(QStringLiteral("commandValue"));
		label->setBuddy(key);
		dialog.body()->addWidget(label);
		dialog.body()->addWidget(key);
	}
	// Inno Setup умеет записать ответы окна установки (/SAVEINF) и повторить их без окон (/LOADINF)
	QCheckBox* record = nullptr;
	QComboBox* sample = nullptr;
	if (key)
	{
		QFile setup(installer);
		if (setup.open(QIODevice::ReadOnly) && setup.read(2 * 1024 * 1024).contains("JR.Inno.Setup"))
		{
			record = new MapTheme::CheckBox(QStringLiteral("Пройти окно установки самому и повторить на выбранных"));
			record->setObjectName(QStringLiteral("recordInstall"));
			// ключ /S такой установщик не понимает: окно открылось бы на ученическом ПК невидимым и ждало вечно
			key->setText(QStringLiteral("/VERYSILENT /SUPPRESSMSGBOXES /NORESTART"));
			dialog.body()->addWidget(record);
			// окно открывается на одном из учеников, а не здесь: на этом ПК программа не появится
			auto where = new QWidget;
			auto rows = new QVBoxLayout(where);
			rows->setContentsMargins(0, 0, 0, 0);
			auto sampleLabel = new QLabel(QStringLiteral("ПК-образец: на нём откроется окно установщика"));
			sampleLabel->setProperty("kind", QStringLiteral("subheading"));
			sample = new QComboBox;
			sample->setObjectName(QStringLiteral("samplePc"));
			for (const auto& computer : computers)
			{
				if (computer->state() == ComputerControlInterface::State::Connected)
				{
					sample->addItem(computer->computerName(), computer->computer().hostName());
				}
			}
			sampleLabel->setBuddy(sample);
			auto note = new QLabel(QStringLiteral("Вы увидите его окно и пройдёте установку сами: пути, галочки и прочее. "
												  "Остальные повторят то же без окон. Берите ПК, за которым никто не сидит."));
			note->setWordWrap(true);
			note->setProperty("kind", QStringLiteral("muted"));
			rows->addWidget(sampleLabel);
			rows->addWidget(sample);
			rows->addWidget(note);
			dialog.body()->addWidget(where);
			QObject::connect(record, &QCheckBox::toggled, where, &QWidget::setVisible);
			const auto keyLabel = dialog.findChild<QLabel*>(QStringLiteral("keyLabel"));
			QObject::connect(record, &QCheckBox::toggled, &dialog, [key, keyLabel](bool on) {
				key->setVisible(on == false);
				keyLabel->setVisible(on == false);
			});
			record->setChecked(true);
		}
	}
	auto hint = new QLabel(updateVeyon ? QStringLiteral("Обновится только там, где Veyon уже стоит; приложение преподавателя появится "
														"только там, где оно было. Ход покажет отдельное окно.")
										: QStringLiteral("Ход установки покажет отдельное окно."));
	hint->setWordWrap(true);
	hint->setProperty("kind", QStringLiteral("muted"));
	dialog.body()->addWidget(hint);
	dialog.validate = [record, sample, title, &dialog]() {
		if (record && record->isChecked() && sample->count() == 0)
		{
			QMessageBox::information(&dialog, title, QStringLiteral("Нет ни одного ПК в сети, чтобы пройти на нём установку."));
			return false;
		}
		return true;
	};
	if (dialog.exec() != QDialog::Accepted)
	{
		return;
	}
	if (key)
	{
		arguments = key->text();
	}
	ComputerControlInterfaceList sampleComputer;

	QStringList command{QStringLiteral("-Installer"), QDir::toNativeSeparators(installer)};
	if (record && record->isChecked())
	{
		const auto host = sample->currentData().toString();
		command << QStringLiteral("-Record") << QStringLiteral("-Sample") << host;
		for (const auto& computer : computers)
		{
			if (computer->computer().hostName() == host)
			{
				sampleComputer = {computer};
			}
		}
	}
	else if (arguments.trimmed().isEmpty() == false)
	{
		command << QStringLiteral("-Arguments") << arguments.trimmed();
	}
	if (updateVeyon)
	{
		command << QStringLiteral("-UpdateVeyon");
		if (own == false)
		{
			command << QStringLiteral("-Plugin") << plugins.join(QLatin1Char(';'))
					<< QStringLiteral("-PluginVersion") << VeyonCore::versionString();
		}
	}

	const auto masterInterface = &master;
	allowManagement(computers, [window, title, hosts, names, command, masterInterface, sampleComputer]() {
		const auto status = QDir::temp().filePath(QStringLiteral("veyon-lab-status-%1.tsv")
													  .arg(QDateTime::currentMSecsSinceEpoch()));
		const auto arguments = scriptArguments(window, title, QStringLiteral("install.ps1"), hosts,
											   command + QStringList{QStringLiteral("-StatusFile"),
																	 QDir::toNativeSeparators(status)});
		if (arguments.isEmpty())
		{
			return;
		}
		auto progress = new InstallWindow(title, hosts, names, window);
		if (progress->start(arguments, status) == false)
		{
			delete progress;
			QMessageBox::critical(window, title, QStringLiteral("Не удалось запустить PowerShell."));
			return;
		}
		progress->show();
		// окно ПК-образца: в нём и проходят установку
		const auto features = VeyonCore::featureManager().features();
		for (const auto& feature : features)
		{
			if (sampleComputer.isEmpty() == false && feature.name() == QStringLiteral("RemoteControl"))
			{
				VeyonCore::featureManager().startFeature(*masterInterface, feature, sampleComputer);
				break;
			}
		}
	});
}



ConfigurationPage* LabPlugin::createConfigurationPage()
{
	return new AndroidDevicesPage;
}
