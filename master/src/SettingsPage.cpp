// SPDX-License-Identifier: GPL-2.0-or-later

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QProcess>
#include <QProgressDialog>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QSettings>
#include <QSignalBlocker>
#include <QSlider>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QThread>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include "AdminCredential.h"
#include "MasterAboutDialog.h"
#include "ComputerControlListModel.h"
#include "ComputersPage.h"
#include "Filesystem.h"
#include "MapData.h"
#include "MapTheme.h"
#include "MapWidget.h"
#include "NetworkObjectDirectory.h"
#include "NetworkObjectDirectoryManager.h"
#include "PlanFile.h"
#include "PlatformCoreFunctions.h"
#include "PlatformPluginInterface.h"
#include "SettingsPage.h"
#include "UserConfig.h"
#include "VeyonConfiguration.h"
#include "FeatureManager.h"
#include "VeyonMaster.h"

#ifdef Q_OS_WIN
#include <windows.h>
#include <shellapi.h>
#endif


using MapTheme::Icon;


namespace
{

// переключатель вместо квадратика: это тот же QCheckBox, клавиатура и экранный диктор работают
class Switch : public QCheckBox
{
public:
	using QCheckBox::QCheckBox;

	QSize sizeHint() const override
	{
		return {fontMetrics().horizontalAdvance(text()) + 80, 40};
	}

	QSize minimumSizeHint() const override
	{
		return sizeHint();
	}

protected:
	bool hitButton(const QPoint& pos) const override
	{
		return rect().contains(pos);
	}

	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing);
		p.setPen(isEnabled() ? MapTheme::TextPrimary : MapTheme::Disabled);
		p.drawText(rect(), Qt::AlignLeft | Qt::AlignVCenter, text());

		const QRectF track(width() - 46, (height() - 24) / 2.0, 44, 24);
		p.setPen(hasFocus() ? QPen(MapTheme::PrimaryText, 2) : QPen(Qt::NoPen));
		m_knob = m_knob < 0 ? isChecked() : m_knob;
		const auto on = MapTheme::ease(m_knob, isChecked(), this);
		p.setBrush(isEnabled() == false ? MapTheme::BorderStrong : isChecked() ? MapTheme::PrimaryPressed : MapTheme::Offline);
		p.drawRoundedRect(track, 12, 12);
		p.setPen(Qt::NoPen);
		p.setBrush(MapTheme::Surface);
		p.drawEllipse(QPointF(track.left() + 12 + (track.width() - 24) * on, track.center().y()), 9, 9);
	}

private:
	double m_knob = -1;
};


// заголовок раздела; у сворачиваемого и у «О программе» справа стрелка, вся строка — кнопка
class SectionHeader : public QPushButton
{
public:
	SectionHeader(Icon icon, const QString& title) :
		QPushButton(title),
		m_icon(icon)
	{
		setCursor(Qt::PointingHandCursor);
		setAutoDefault(false);
	}

	QSize sizeHint() const override
	{
		return {420, 48};
	}

	QSize minimumSizeHint() const override
	{
		return sizeHint();
	}

protected:
	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing);
		if (hasFocus() || underMouse())
		{
			p.setPen(hasFocus() ? QPen(MapTheme::PrimaryPressed, 2) : QPen(Qt::NoPen));
			p.setBrush(underMouse() ? MapTheme::Neutral : MapTheme::Surface);
			p.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), 16, 16);
		}
		MapTheme::paintIcon(p, m_icon, {8, (height() - 24) / 2.0, 24, 24}, MapTheme::TextSecondary);
		p.setFont(MapTheme::headingFont(this->font(), 18));
		p.setPen(MapTheme::TextPrimary);
		p.drawText(rect().adjusted(40, 0, -40, 0), Qt::AlignLeft | Qt::AlignVCenter, text());
		MapTheme::paintIcon(p, isChecked() ? Icon::ChevronDown : Icon::ChevronRight,
							{width() - 34.0, (height() - 24) / 2.0, 24, 24}, MapTheme::TextSecondary);
	}

private:
	Icon m_icon;
};


// строка списка: подпись слева, действие справа
QHBoxLayout* line(const QString& caption, QWidget* action)
{
	auto row = new QHBoxLayout;
	row->setSpacing(16);
	auto label = new QLabel(caption);
	label->setWordWrap(true);
	row->addWidget(label, 1);
	row->addWidget(action);
	return row;
}


QLabel* text(const QString& content, const char* kind = nullptr)
{
	auto label = new QLabel(content);
	label->setWordWrap(true);
	if (kind)
	{
		label->setProperty("kind", QLatin1String(kind));
	}
	return label;
}


QFrame* separator()
{
	auto line = new QFrame;
	line->setProperty("kind", QStringLiteral("separator"));
	return line;
}


template<class Button = QPushButton>
Button* button(const QString& caption, const char* name)
{
	auto item = new Button(caption);
	item->setObjectName(QLatin1String(name));
	item->setCursor(Qt::PointingHandCursor);
	item->setIconSize({20, 20});
	item->setMinimumWidth(260);
	item->setAutoDefault(false);
	return item;
}


qint64 folderSize(const QString& folder)
{
	qint64 size = 0;
	QDirIterator it(folder, QDir::Files, QDirIterator::Subdirectories);
	while (it.hasNext())
	{
		size += it.nextFileInfo().size();
	}
	return size;
}


QString sizeText(qint64 bytes)
{
	return bytes < 1024 * 1024 * 1024 ? QStringLiteral("%1 МБ").arg(bytes / 1024.0 / 1024.0, 0, 'f', 1)
									  : QStringLiteral("%1 ГБ").arg(bytes / 1024.0 / 1024.0 / 1024.0, 0, 'f', 1);
}


// запуск от имени администратора с ожиданием результата; false — не запущено (например, отказ в UAC)
bool runElevated(const QString& program, const QString& parameters, int& exitCode)
{
#ifdef Q_OS_WIN
	const auto file = QDir::toNativeSeparators(program).toStdWString();
	const auto arguments = parameters.toStdWString();

	SHELLEXECUTEINFOW info{};
	info.cbSize = sizeof(info);
	info.fMask = SEE_MASK_NOCLOSEPROCESS;
	info.lpVerb = L"runas";
	info.lpFile = file.c_str();
	info.lpParameters = arguments.c_str();
	info.nShow = SW_HIDE;

	if (ShellExecuteExW(&info) == FALSE || info.hProcess == nullptr)
	{
		return false;
	}

	while (WaitForSingleObject(info.hProcess, 50) == WAIT_TIMEOUT)
	{
		QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
	}

	DWORD code = 1;
	GetExitCodeProcess(info.hProcess, &code);
	CloseHandle(info.hProcess);
	exitCode = int(code);
	return true;
#else
	Q_UNUSED(program)
	Q_UNUSED(parameters)
	Q_UNUSED(exitCode)
	return false;
#endif
}

}



SettingsPage::SettingsPage(MapData& data, MapWidget& map, QWidget* controls, QWidget* parent) :
	QWidget(parent),
	m_data(data),
	m_map(map),
	m_recordingsFolder(QStandardPaths::writableLocation(QStandardPaths::MoviesLocation) + QStringLiteral("/Veyon-записи"))
{
	setObjectName(QStringLiteral("settingsPage"));
	setAttribute(Qt::WA_StyledBackground);

	auto layout = new QVBoxLayout(this);
	layout->setContentsMargins(24, 24, 8, 0);
	layout->setSpacing(16);

	auto title = new QLabel(QStringLiteral("Настройки"));
	title->setProperty("kind", QStringLiteral("title"));
	layout->addWidget(title);

	auto content = new QWidget;
	content->setObjectName(QStringLiteral("settingsContent"));
	content->setAttribute(Qt::WA_StyledBackground);
	auto list = new QVBoxLayout(content);
	list->setContentsMargins(0, 0, 16, 16);
	list->setSpacing(8);

	const auto add = [list](QWidget* widget) {
		list->addWidget(widget);
		list->addWidget(separator());
	};
	add(createMonitoring(controls));
	add(createAdministration());
	add(createList());
	add(createPlans());
	// разделы наших дополнений — только если они установлены
	if (hasFeature("LabRecord"))
	{
		add(createRecordings());
	}
	if (hasFeature("LabExam"))
	{
		add(createExam());
	}
	if (hasFeature("LabInstall") && m_data.isAdministrator())
	{
		add(createInstall());
	}
	list->addWidget(createAbout());
	list->addStretch();

	auto scroll = new QScrollArea;
	scroll->setObjectName(QStringLiteral("settingsScroll"));
	scroll->setFrameShape(QFrame::NoFrame);
	scroll->setWidgetResizable(true);
	scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	scroll->setWidget(content);
	layout->addWidget(scroll, 1);

	refresh();
}



bool SettingsPage::hasFeature(const char* name) const
{
	for (const auto& feature : m_data.master().features())
	{
		if (feature.name() == QLatin1String(name))
		{
			return true;
		}
	}
	return false;
}



std::pair<QWidget*, QVBoxLayout*> SettingsPage::section(int icon, const QString& heading, const char* name) const
{
	auto widget = new QWidget;
	auto outer = new QVBoxLayout(widget);
	outer->setContentsMargins(0, 0, 0, 0);
	outer->setSpacing(4);

	auto body = new QWidget;
	auto rows = new QVBoxLayout(body);
	rows->setContentsMargins(40, 0, 8, 16);
	rows->setSpacing(8);

	if (name)
	{
		auto header = new SectionHeader(Icon(icon), heading);
		header->setObjectName(QLatin1String(name));
		header->setCheckable(true);
		outer->addWidget(header);
		body->hide();
		connect(header, &QPushButton::toggled, body, &QWidget::setVisible);
	}
	else
	{
		auto header = new QHBoxLayout;
		header->setContentsMargins(8, 8, 0, 8);
		header->setSpacing(8);
		auto picture = new QLabel;
		picture->setPixmap(MapTheme::icon(Icon(icon)).pixmap(32, 32));
		header->addWidget(picture);
		header->addWidget(text(heading, "heading"), 1);
		outer->addLayout(header);
	}
	outer->addWidget(body);
	return {widget, rows};
}



QWidget* SettingsPage::createMonitoring(QWidget* controls)
{
	// управляет теми же элементами, что и раздел «Компьютеры»,
	// поэтому значения сразу применяются, сохраняются и совпадают на обоих экранах
	const auto [widget, rows] = section(int(Icon::Monitor), QStringLiteral("Мониторинг"));

	auto originalSize = controls->findChild<QSlider*>(QStringLiteral("gridSizeSlider"));
	auto automatic = controls->findChild<QToolButton*>(QStringLiteral("autoAdjustComputerIconSizeButton"));

	auto sizeRow = new QHBoxLayout;
	sizeRow->setSpacing(24);
	sizeRow->addWidget(new QLabel(QStringLiteral("Размер миниатюр")), 1);
	auto sizeValue = new QLabel;
	sizeValue->setObjectName(QStringLiteral("settingsSizeValue"));
	sizeRow->addWidget(sizeValue);
	auto slider = new QSlider(Qt::Horizontal);
	slider->setObjectName(QStringLiteral("settingsSize"));
	slider->setAccessibleName(QStringLiteral("Размер миниатюр"));
	slider->setRange(ComputersPage::MinimumCardSize, ComputersPage::MaximumCardSize);
	slider->setSingleStep(10);
	slider->setFixedWidth(360);
	sizeRow->addWidget(slider);
	rows->addLayout(sizeRow);

	const auto showSize = [slider, sizeValue](int size) {
		const QSignalBlocker blocker(slider);
		slider->setValue(size);
		sizeValue->setText(QStringLiteral("%1 пкс").arg(size));
	};
	showSize(originalSize->value());
	connect(originalSize, &QSlider::valueChanged, slider, showSize);
	connect(slider, &QSlider::valueChanged, originalSize, &QSlider::setValue);

	const auto addSwitch = [controls, rows = rows](const QString& caption, const char* name, const char* target) {
		auto item = new Switch(caption);
		item->setObjectName(QLatin1String(name));
		item->setCursor(Qt::PointingHandCursor);
		auto original = controls->findChild<QToolButton*>(QLatin1String(target));
		item->setChecked(original->isChecked());
		connect(item, &QCheckBox::toggled, original, &QAbstractButton::setChecked);
		connect(original, &QAbstractButton::toggled, item, &QCheckBox::setChecked);
		rows->addWidget(separator());
		rows->addWidget(item);
	};
	addSwitch(QStringLiteral("Автоматический размер"), "settingsAutoSize", "autoAdjustComputerIconSizeButton");
	slider->setDisabled(automatic->isChecked());
	connect(automatic, &QAbstractButton::toggled, slider, &QWidget::setDisabled);
	addSwitch(QStringLiteral("Только включённые ПК"), "settingsPoweredOn", "filterPoweredOnComputersButton");
	addSwitch(QStringLiteral("Только ПК с вошедшими пользователями"), "settingsWithUsers", "filterComputersWithLoggedOnUsersButton");

	return widget;
}



QWidget* SettingsPage::createAdministration()
{
	const auto [widget, rows] = section(int(Icon::Shield), QStringLiteral("Администрирование"));

	auto restricted = new QWidget;
	restricted->setObjectName(QStringLiteral("configuratorBlock"));
	auto restrictedRows = new QVBoxLayout(restricted);
	restrictedRows->setContentsMargins(0, 0, 0, 0);
	restrictedRows->setSpacing(12);
	auto configurator = button(QStringLiteral("Открыть Configurator"), "openConfigurator");
	configurator->setAccessibleName(QStringLiteral("Открыть Veyon Configurator"));
	configurator->setToolTip(QStringLiteral("Откроется отдельное приложение Veyon Configurator"));
	MapTheme::setPicture(configurator, Icon::External);
	restrictedRows->addLayout(line(QStringLiteral("Компьютеры и права доступа"), configurator));
	restrictedRows->addWidget(separator());
	// преподавателю это ни к чему, поэтому здесь, а не на панели команд
	const auto addCommand = [this, restrictedRows](const QString& feature, const QString& caption, const QString& text,
												   const char* name, Icon icon) {
		if (hasFeature(feature.toLatin1().constData()) == false)
		{
			return;
		}
		auto open = button(text, name);
		open->setToolTip(QStringLiteral("На компьютерах, отмеченных на странице «Компьютеры»"));
		MapTheme::setPicture(open, icon);
		restrictedRows->addLayout(line(caption, open));
		restrictedRows->addWidget(separator());
		connect(open, &QPushButton::clicked, this, [this, feature, caption]() {
			const auto computers = m_data.master().selectedComputerControlInterfaces();
			if (computers.isEmpty())
			{
				QMessageBox::information(this, caption, QStringLiteral("Сначала отметьте компьютеры на странице «Компьютеры»."));
				return;
			}
			for (const auto& item : m_data.master().features())
			{
				if (item.name() == feature)
				{
					VeyonCore::featureManager().startFeature(m_data.master(), item, computers);
					return;
				}
			}
		});
	};
	addCommand(QStringLiteral("LabUpdate"), QStringLiteral("Veyon на выбранных компьютерах"),
			   QStringLiteral("Обновить Veyon…"), "updateVeyon", Icon::Refresh);
	addCommand(QStringLiteral("LabConsole"), QStringLiteral("Командная строка выбранных компьютеров"),
			   QStringLiteral("Командная строка…"), "openConsole", Icon::Window);
	rows->addWidget(restricted);
	restricted->setVisible(m_data.isAdministrator());
	connect(configurator, &QPushButton::clicked, this, [this]() {
		const auto program = QDir::toNativeSeparators(QCoreApplication::applicationDirPath() + QStringLiteral("/veyon-configurator.exe"));
		if (VeyonCore::platform().coreFunctions().runProgramAsAdmin(program, {}) == false)
		{
			QMessageBox::warning(this, QStringLiteral("Настройки"), QStringLiteral("Не удалось запустить Veyon Configurator."));
		}
	});

	auto reload = button(QStringLiteral("Обновить"), "reloadComputers");
	reload->setAccessibleName(QStringLiteral("Обновить список компьютеров"));
	MapTheme::setPicture(reload, Icon::Refresh);
	rows->addLayout(line(QStringLiteral("Список компьютеров"), reload));
	connect(reload, &QPushButton::clicked, this, &SettingsPage::reloadComputers);

	return widget;
}



QWidget* SettingsPage::createList()
{
	const auto [widget, rows] = section(int(Icon::Folder), QStringLiteral("Импорт и экспорт CSV"), "sectionList");

	auto exportButton = button<MapTheme::MenuButton>(QStringLiteral("Экспорт в CSV      "), "exportCsv");
	auto menu = new QMenu(exportButton);
	menu->addAction(QStringLiteral("Все компьютеры…"), this, [this]() { exportComputers(false); });
	menu->addAction(QStringLiteral("Только те, что сейчас в сети…"), this, [this]() { exportComputers(true); });
	exportButton->setMenu(menu);
	rows->addLayout(line(QStringLiteral("Сохранить список компьютеров в файл"), exportButton));

	if (m_data.isAdministrator())
	{
		rows->addWidget(separator());
		auto importButton = button(QStringLiteral("Импорт из CSV…"), "importCsv");
		connect(importButton, &QPushButton::clicked, this, &SettingsPage::importComputers);
		const auto directory = VeyonCore::config().networkObjectDirectoryPlugin();
		const auto external = directory.isNull() == false && directory != QUuid(QStringLiteral("14bacaaa-ebe5-449c-b881-5b382f952571"));
		importButton->setEnabled(external == false);
		rows->addLayout(line(external ? QStringLiteral("Импорт недоступен: список берётся не из самого Veyon.")
									  : QStringLiteral("Добавить из файла. Столбцы: Кабинет; Имя; Адрес; MAC."), importButton));
	}

	return widget;
}



void SettingsPage::reloadComputers()
{
	VeyonCore::networkObjectDirectoryManager().configuredDirectory()->update();
	m_data.master().computerControlListModel().reload();
}



std::optional<QList<ComputerCsv::Row>> SettingsPage::collectComputers(bool onlineOnly, int timeoutMs)
{
	const auto locations = m_data.locations();
	ComputerList computers;
	for (const auto& location : locations)
	{
		computers += location.computers;
	}

	// статус и пользователя знают только открытые соединения
	m_data.watch(computers, false);

	QProgressDialog progress(QStringLiteral("Проверяю, какие компьютеры в сети…"), QStringLiteral("Отмена"), 0, 0, this);
	progress.setWindowTitle(QStringLiteral("Экспорт"));
	progress.setWindowModality(Qt::WindowModal);
	progress.setMinimumDuration(500);
	progress.setValue(0);

	QElapsedTimer timer;
	timer.start();
	while (timer.elapsed() < timeoutMs)
	{
		QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
		QThread::msleep(20);
		if (progress.wasCanceled())
		{
			m_data.watch({}, false);
			return std::nullopt;
		}

		const auto pending = std::any_of(computers.cbegin(), computers.cend(), [this](const Computer& computer) {
			const auto state = m_data.state(computer.networkObjectUid());
			return state == ComputerControlInterface::State::None || state == ComputerControlInterface::State::Disconnected ||
				   state == ComputerControlInterface::State::Connecting;
		});
		// после подключения имя пользователя приходит отдельным ответом
		if (pending == false && timer.elapsed() > std::min(timeoutMs, 2000))
		{
			break;
		}
	}
	progress.reset();

	QList<ComputerCsv::Row> rows;
	for (const auto& computer : std::as_const(computers))
	{
		const auto uid = computer.networkObjectUid();
		const auto state = m_data.state(uid);
		if (onlineOnly && state != ComputerControlInterface::State::Connected)
		{
			continue;
		}
		const auto connection = m_data.controlInterface(uid);
		const auto user = connection.isNull() ? QString() :
						  connection->userFullName().isEmpty() ? connection->userLoginName() : connection->userFullName();
		rows.append({computer.location(), computer.displayName(), computer.hostName(), computer.macAddress(),
					 MapData::stateText(state), user});
	}

	m_data.watch({}, false);

	return rows;
}



void SettingsPage::exportComputers(bool onlineOnly)
{
	const auto title = QStringLiteral("Экспорт в CSV");
	const auto path = QFileDialog::getSaveFileName(
		this, title,
		QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) +
			QStringLiteral("/computers-%1.csv").arg(QDate::currentDate().toString(Qt::ISODate)),
		QStringLiteral("CSV (*.csv)"));
	if (path.isEmpty())
	{
		return;
	}

	const auto rows = collectComputers(onlineOnly, 8000);
	if (rows.has_value() == false)
	{
		return;
	}
	if (rows->isEmpty())
	{
		QMessageBox::information(this, title, onlineOnly ? QStringLiteral("Сейчас нет компьютеров в сети, файл не создан.")
														 : QStringLiteral("В списке нет компьютеров."));
		return;
	}

	QSaveFile file(path);
	if (file.open(QIODevice::WriteOnly) == false || file.write(ComputerCsv::write(*rows)) < 0 || file.commit() == false)
	{
		QMessageBox::warning(this, title, QStringLiteral("Не удалось записать файл."));
		return;
	}
	QMessageBox::information(this, title, QStringLiteral("Сохранено компьютеров: %1").arg(rows->size()));
}



QString SettingsPage::importParameters(const QString& file)
{
	return QStringLiteral("networkobjects import \"%1\" format \"%location%;%name%;%host%;%mac%\"")
		.arg(QDir::toNativeSeparators(file));
}



void SettingsPage::importComputers()
{
	const auto title = QStringLiteral("Импорт из CSV");
	const auto path = QFileDialog::getOpenFileName(this, title,
												   QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation),
												   QStringLiteral("CSV (*.csv *.txt)"));
	if (path.isEmpty())
	{
		return;
	}

	QFile input(path);
	if (input.open(QIODevice::ReadOnly) == false)
	{
		QMessageBox::warning(this, title, QStringLiteral("Не удалось открыть файл."));
		return;
	}
	const auto parsed = ComputerCsv::parse(input.readAll());
	if (parsed.errors.isEmpty() == false)
	{
		QMessageBox::warning(this, title, QStringLiteral("Файл не импортирован:\n\n") +
							 parsed.errors.mid(0, 10).join(QLatin1Char('\n')) +
							 (parsed.errors.size() > 10 ? QStringLiteral("\n… и ещё %1").arg(parsed.errors.size() - 10) : QString()));
		return;
	}

	VeyonCore::config().reloadFromStore();
	const auto comparison = ComputerCsv::compare(
		parsed.rows,
		VeyonCore::config().value(QStringLiteral("NetworkObjects"), QStringLiteral("BuiltinDirectory"), QVariant()).toJsonArray());

	if (comparison.fresh.isEmpty())
	{
		QMessageBox::information(this, title, QStringLiteral("Все компьютеры из файла уже есть в списке."));
		return;
	}

	auto question = QStringLiteral("Добавить компьютеров: %1?\nУже есть в списке: %2.")
						.arg(comparison.fresh.size()).arg(comparison.existing);
	if (comparison.changed > 0)
	{
		question += QStringLiteral("\n\nУ %1 из них имя уже занято в этом кабинете записью с другим адресом или MAC — "
								   "появятся вторые записи. Старые удаляются в Veyon Configurator.").arg(comparison.changed);
	}
	question += QStringLiteral("\n\nWindows попросит подтверждение администратора.");
	if (QMessageBox::question(this, title, question) != QMessageBox::Yes)
	{
		return;
	}

	QTemporaryFile prepared(QDir::tempPath() + QStringLiteral("/veyon-import-XXXXXX.csv"));
	if (prepared.open() == false || prepared.write(ComputerCsv::toVeyonFormat(comparison.fresh)) < 0)
	{
		QMessageBox::warning(this, title, QStringLiteral("Не удалось записать временный файл."));
		return;
	}
	prepared.close();

	int exitCode = 1;
	if (runElevated(QCoreApplication::applicationDirPath() + QStringLiteral("/veyon-cli.exe"),
					importParameters(prepared.fileName()), exitCode) == false)
	{
		QMessageBox::information(this, title, QStringLiteral("Импорт отменён, список не изменён."));
		return;
	}
	if (exitCode != 0)
	{
		QMessageBox::warning(this, title, QStringLiteral("Veyon не смог импортировать файл (код %1).").arg(exitCode));
		return;
	}

	reloadComputers();

	// код 0 от veyon-cli ещё не значит, что компьютеры в списке: сверяем с тем, что Veyon записал
	VeyonCore::config().reloadFromStore();
	const auto after = ComputerCsv::compare(
		parsed.rows,
		VeyonCore::config().value(QStringLiteral("NetworkObjects"), QStringLiteral("BuiltinDirectory"), QVariant()).toJsonArray());
	const auto added = comparison.fresh.size() - after.fresh.size();
	if (added <= 0)
	{
		QMessageBox::warning(this, title, QStringLiteral("Veyon завершил импорт без ошибок, но новых компьютеров в списке нет. "
														  "Список не изменён."));
		return;
	}
	QMessageBox::information(this, title, after.fresh.isEmpty()
		? QStringLiteral("Добавлено компьютеров: %1").arg(added)
		: QStringLiteral("Добавлено компьютеров: %1 из %2. Остальные Veyon не записал.").arg(added).arg(comparison.fresh.size()));
}



QWidget* SettingsPage::createPlans()
{
	const auto [widget, rows] = section(int(Icon::Rooms), QStringLiteral("Схемы этажей"), "sectionPlans");

	auto save = button(QStringLiteral("Сохранить в файл…"), "savePlans");
	rows->addLayout(line(QStringLiteral("Все этажи, подложки и расстановки ПК одним файлом"), save));
	connect(save, &QPushButton::clicked, this, [this]() {
		const auto path = QFileDialog::getSaveFileName(
			this, QStringLiteral("Сохранить схемы"),
			QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) + QStringLiteral("/Схемы кабинетов.veyonmap"),
			QStringLiteral("Схемы Veyon (*.veyonmap)"));
		if (path.isEmpty() == false && savePlans(path) == false)
		{
			QMessageBox::warning(this, QStringLiteral("Схемы"), QStringLiteral("Не удалось записать файл."));
		}
	});

	// карта нужна и преподавателю: по ней видно, где какой ПК стоит
	auto load = button(QStringLiteral("Загрузить из файла…"), "loadPlans");
	rows->addWidget(separator());
	rows->addLayout(line(QStringLiteral("Заменить схемы из файла"), load));
	connect(load, &QPushButton::clicked, this, [this]() {
		const auto title = QStringLiteral("Загрузить схемы");
		const auto path = QFileDialog::getOpenFileName(this, title,
													   QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation),
													   QStringLiteral("Схемы Veyon (*.veyonmap)"));
		if (path.isEmpty() ||
			MapTheme::confirmDestructive(this, title,
				QStringLiteral("Заменить все схемы этажей и расстановки на этом компьютере?\n"
							   "Копия нынешних сохранится в папке FloorPlans."),
				QStringLiteral("Заменить схемы")) == false)
		{
			return;
		}

		int unmatched = 0;
		QString error;
		if (loadPlans(path, unmatched, error) == false)
		{
			QMessageBox::warning(this, title, error);
			return;
		}
		QMessageBox::information(this, title, unmatched == 0 ? QStringLiteral("Схемы загружены.") :
			QStringLiteral("Схемы загружены. Не найдено в списке этого компьютера кабинетов и ПК: %1.").arg(unmatched));
	});

	return widget;
}



bool SettingsPage::savePlans(const QString& path)
{
	const auto plan = FloorPlan::fromJson(m_data.master().userConfig().floorPlan());
	QSaveFile file(path);
	return file.open(QIODevice::WriteOnly) &&
		file.write(PlanFile::pack(plan, [this](const QString& name) { return m_map.background(name); }, m_data.locations())) > 0 &&
		file.commit();
}



bool SettingsPage::loadPlans(const QString& path, int& unmatched, QString& error)
{
	QFile file(path);
	if (file.open(QIODevice::ReadOnly) == false)
	{
		error = QStringLiteral("Не удалось открыть файл.");
		return false;
	}

	FloorPlan plan;
	if (PlanFile::unpack(file.readAll(), m_data.locations(), m_map.backgroundDirectory(), plan, unmatched, error) == false)
	{
		return false;
	}

	auto& config = m_data.master().userConfig();
	if (config.isStoreWritable() == false)
	{
		error = QStringLiteral("Нет доступа на запись в файл настроек.");
		return false;
	}

	// без копии прежних схем ничего не заменяем
	if (FloorPlan::fromJson(config.floorPlan()).floors.isEmpty() == false)
	{
		const auto backup = m_map.backgroundDirectory() +
			QStringLiteral("backup-%1.veyonmap").arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd_HH-mm-ss")));
		if (QDir().mkpath(m_map.backgroundDirectory()) == false || savePlans(backup) == false)
		{
			error = QStringLiteral("Не удалось сохранить копию нынешних схем, ничего не изменено.");
			return false;
		}
	}

	config.setFloorPlan(plan.toJson());
	config.flushStore();
	m_map.reload();
	return true;
}



QWidget* SettingsPage::createRecordings()
{
	const auto [widget, rows] = section(int(Icon::Play), QStringLiteral("Записи экранов"), "sectionRecordings");

	m_recordingsInfo = text({});
	m_recordingsInfo->setObjectName(QStringLiteral("recordingsInfo"));
	auto open = button(QStringLiteral("Открыть папку"), "openRecordings");
	auto first = new QHBoxLayout;
	first->addWidget(m_recordingsInfo, 1);
	first->addWidget(open);
	rows->addLayout(first);
	connect(open, &QPushButton::clicked, this, [this]() {
		if (QDir().mkpath(m_recordingsFolder) == false ||
			QDesktopServices::openUrl(QUrl::fromLocalFile(m_recordingsFolder)) == false)
		{
			QMessageBox::warning(this, QStringLiteral("Записи"), QStringLiteral("Не удалось открыть папку."));
		}
	});

	rows->addWidget(separator());
	auto row = new QHBoxLayout;
	row->setSpacing(12);
	m_recordingsAge = new MapTheme::ComboBox;
	m_recordingsAge->setObjectName(QStringLiteral("recordingsAge"));
	m_recordingsAge->setAccessibleName(QStringLiteral("Возраст записей для удаления"));
	for (const int days : {7, 30, 90})
	{
		m_recordingsAge->addItem(QStringLiteral("Старше %1 дней").arg(days), days);
	}
	m_recordingsAge->setCurrentIndex(1);
	m_recordingsAge->setMinimumWidth(210);
	auto remove = button(QStringLiteral("Удалить…"), "deleteRecordings");
	remove->setProperty("kind", QStringLiteral("danger"));
	remove->setMinimumWidth(130);
	row->addWidget(new QLabel(QStringLiteral("Удалить старые записи")), 1);
	row->addWidget(m_recordingsAge);
	row->addWidget(remove);
	rows->addLayout(row);
	connect(remove, &QPushButton::clicked, this, &SettingsPage::deleteOldRecordings);

	return widget;
}



void SettingsPage::setRecordingsFolder(const QString& folder)
{
	m_recordingsFolder = folder;
	refresh();
}



QStringList SettingsPage::oldRecordings(int days) const
{
	const auto limit = QDateTime::currentDateTime().addDays(-days);
	QStringList old;
	const auto folders = QDir(m_recordingsFolder).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks, QDir::Name);
	for (const auto& folder : folders)
	{
		// только папки, названные записью экранов: чужие файлы здесь не трогаем
		const auto started = QDateTime::fromString(folder.fileName(), QStringLiteral("yyyy-MM-dd_HH-mm-ss"));
		if (started.isValid() && started < limit)
		{
			old.append(folder.absoluteFilePath());
		}
	}
	return old;
}



void SettingsPage::deleteOldRecordings()
{
	const auto title = QStringLiteral("Удаление записей");
	const auto days = m_recordingsAge->currentData().toInt();
	const auto old = oldRecordings(days);
	if (old.isEmpty())
	{
		QMessageBox::information(this, title, QStringLiteral("Записей старше %1 дней нет.").arg(days));
		return;
	}

	qint64 size = 0;
	for (const auto& folder : old)
	{
		size += folderSize(folder);
	}
	if (MapTheme::confirmDestructive(this, title,
		QStringLiteral("Переместить в корзину записи старше %1 дней: %2 (%3)?").arg(days).arg(old.size()).arg(sizeText(size)),
		QStringLiteral("Переместить в корзину")) == false)
	{
		return;
	}

	int failed = 0;
	for (const auto& folder : old)
	{
		failed += QFile::moveToTrash(folder) ? 0 : 1;
	}
	if (failed > 0)
	{
		QMessageBox::warning(this, title, QStringLiteral("Не удалось переместить в корзину: %1. Удалите их вручную.").arg(failed));
	}
	refresh();
}



QString SettingsPage::labSettingsFile()
{
	// этот же файл читает окно «Экзамен» в lab/plugin
	return VeyonCore::filesystem().expandPath(VeyonCore::config().userConfigurationDirectory()) + QStringLiteral("/Lab.ini");
}



QWidget* SettingsPage::createExam()
{
	const auto [widget, rows] = section(int(Icon::External), QStringLiteral("Экзамен"), "sectionExam");
	rows->addWidget(text(QStringLiteral("Адрес сайта, который подставляется в окне «Экзамен»."), "muted"));

	m_examUrl = new QLineEdit;
	m_examUrl->setObjectName(QStringLiteral("examUrl"));
	m_examUrl->setAccessibleName(QStringLiteral("Адрес сайта экзамена"));
	m_examUrl->setPlaceholderText(QStringLiteral("https://…"));
	rows->addWidget(m_examUrl);

	auto wrong = text(QStringLiteral("Это не адрес сайта, не сохранён."), "muted");
	wrong->setObjectName(QStringLiteral("examUrlError"));
	wrong->hide();
	rows->addWidget(wrong);

	connect(m_examUrl, &QLineEdit::editingFinished, this, [this, wrong]() {
		const auto input = m_examUrl->text().trimmed();
		const auto url = QUrl::fromUserInput(input);
		const auto valid = input.isEmpty() ||
			((url.scheme() == QStringLiteral("http") || url.scheme() == QStringLiteral("https")) && url.host().isEmpty() == false);
		wrong->setVisible(valid == false);
		if (valid)
		{
			QSettings settings(labSettingsFile(), QSettings::IniFormat);
			settings.setValue(QStringLiteral("ExamUrl"), input.isEmpty() ? QString() : url.toString());
		}
	});

	return widget;
}



QWidget* SettingsPage::createInstall()
{
	const auto [widget, rows] = section(int(Icon::Lock), QStringLiteral("Установка программ"), "sectionInstall");

	m_passwordState = text({});
	m_passwordState->setObjectName(QStringLiteral("passwordState"));
	rows->addWidget(m_passwordState);

	m_adminUser = new QLineEdit;
	m_adminUser->setObjectName(QStringLiteral("adminUser"));
	m_adminUser->setAccessibleName(QStringLiteral("Имя админа на ученических ПК"));
	m_adminUser->setMaximumWidth(160);
	m_adminPassword = new QLineEdit;
	m_adminPassword->setObjectName(QStringLiteral("adminPassword"));
	m_adminPassword->setAccessibleName(QStringLiteral("Общий пароль админа"));
	m_adminPassword->setPlaceholderText(QStringLiteral("Общий пароль админа"));
	m_adminPassword->setEchoMode(QLineEdit::Password);
	auto save = button(QStringLiteral("Сохранить"), "changePassword");

	auto fields = new QHBoxLayout;
	fields->addWidget(m_adminUser);
	fields->addWidget(m_adminPassword, 1);
	fields->addWidget(save);
	rows->addLayout(fields);
	rows->addWidget(text(QStringLiteral("Подставляется при установке программ и в окне удалённого доступа "
										"(«Инструменты» → «Пароль админа»). Хранится зашифрованным "
										"только для вашей учётной записи."), "muted"));

	const auto store = [this]() {
		const auto user = m_adminUser->text().trimmed();
		const auto password = m_adminPassword->text();
		if (user.isEmpty() || password.isEmpty())
		{
			m_passwordState->setText(QStringLiteral("Введите имя админа и пароль."));
		}
		else if (AdminCredential::save(user, password))
		{
			m_adminPassword->clear();
			refresh();
		}
		else
		{
			QMessageBox::warning(this, QStringLiteral("Пароль"),
								 QStringLiteral("Не удалось сохранить %1").arg(QDir::toNativeSeparators(AdminCredential::filePath())));
		}
	};
	connect(save, &QPushButton::clicked, this, store);
	connect(m_adminPassword, &QLineEdit::returnPressed, this, store);

	return widget;
}



QWidget* SettingsPage::createAbout()
{
	auto about = new SectionHeader(Icon::Info, QStringLiteral("О программе"));
	about->setObjectName(QStringLiteral("about"));
	connect(about, &QPushButton::clicked, this, [this]() { MasterAboutDialog(this).exec(); });
	return about;
}



void SettingsPage::refresh()
{
	if (m_recordingsInfo)
	{
		const auto count = QDir(m_recordingsFolder).entryList(QDir::Dirs | QDir::NoDotAndDotDot).size();
		m_recordingsInfo->setText(count == 0 ? QStringLiteral("Записей пока нет.")
											 : QStringLiteral("Записей: %1, занимают %2.").arg(count).arg(sizeText(folderSize(m_recordingsFolder))));
	}

	if (m_examUrl && m_examUrl->hasFocus() == false)
	{
		m_examUrl->setText(QSettings(labSettingsFile(), QSettings::IniFormat).value(QStringLiteral("ExamUrl")).toString());
	}

	if (m_passwordState)
	{
		const QFileInfo file(AdminCredential::filePath());
		m_passwordState->setText(AdminCredential::password().isEmpty()
									 ? QStringLiteral("Пароль ещё не задан.")
									 : QStringLiteral("Пароль сохранён %1.").arg(file.lastModified().toString(QStringLiteral("dd.MM.yyyy"))));
		if (m_adminUser->hasFocus() == false)
		{
			m_adminUser->setText(AdminCredential::userName());
		}
	}
}
