// Проверка карты кабинетов на настоящих классах Veyon Master.
// Запускать из папки с официальным Veyon 4.11.6:
//   mapcheck create  <папка настроек> <картинка плана> <папка снимков>
//   mapcheck castsource <папка> - <папка снимков>   (окно «Что показывать»; нужен caspian-host, его window.url в %APPDATA%)
//   mapcheck restore <папка настроек> -               <папка снимков>   (отдельным запуском)
//   mapcheck template <папка настроек> -              <папка снимков>   (другой ПК: схемы из шаблона)
// Каталог компьютеров задаётся только в памяти, реестр и настройки пользователя не меняются.
//   mapcheck demo    <пустая папка>   -              -                 (окно на экране, для показа)
//   mapcheck viewer  <пустая папка>   -              <папка снимков>   (окно удалённого просмотра)
//   mapcheck collect <пустая папка>   -              <папка снимков>   (сбор файлов целиком)
//   mapcheck panel   <пустая папка>   <ответы>       <папка снимков>   («Панель управления» по разделам;
//     в папке ответов файлы <раздел>.json — вывод plugins/remotesettings/agent.ps1, снимаются только разделы)
//   mapcheck live    <пустая папка>   -              -                 (настоящая служба Veyon этого ПК как
//     ученический ПК-04: проверяет «Файлы ПК» по сети и оставляет окна на экране, пока не закрыт Master;
//     с «check» вместо последнего прочерка окна не показываются, проверяется ответ панели, и программа выходит)
//   mapcheck room    <пустая папка>   <схема.json>   <папка снимков>   (редактор расстановки и вид кабинета
//     по копии настоящей схемы: кабинет берётся тот, где компьютеров больше всего)
//   mapcheck boards  <пустая папка>   -              <папка снимков>   («Android-устройства»: две ненастоящие доски
//     на 127.0.0.1 и 127.0.0.2, порт UDP 41235 должен быть свободен)
//   mapcheck files   <пустая папка>   -              <папка снимков>   («Файлы ПК»: обмен через настоящие
//     сообщения Veyon, но без сети: «ученик» — это папка на этом же компьютере)
// Статусы и миниатюры подставные (DemoData); адреса 192.0.2.x никуда не ведут.
// В режиме viewer соединение настоящее: с тестовым VNC-сервером на этом же компьютере.
// Все режимы, кроме demo, ждут новые plugins/remoteaccess.dll и filebrowser.dll рядом с копией Veyon.

#include <QTemporaryDir>
#include <QRandomGenerator>
#include <QDateTime>
#include <QTableWidget>
#include <QStringConverter>
#include "SharedPlan.h"
#include "ProgramPicker.h"
#include "FeatureMessage.h"
#include "AndroidDevices.h"
#include "AndroidDevicesPage.h"
#include "CastSourcePicker.h"
#include "FileBrowserDialog.h"
#include "FileOps.h"
#include <QApplication>
#include <QBuffer>
#include <QDirIterator>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpinBox>
#include <QPainter>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>
#include <QtEndian>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QInputDialog>
#include <QPlainTextEdit>
#include <QToolButton>
#include <QTextEdit>
#include <QKeyEvent>
#include <QSettings>
#include <QAbstractItemView>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QSlider>
#include <QStackedWidget>
#include <QJsonArray>
#include <QJsonObject>
#include <QLineEdit>
#include <QListWidget>
#include <QTabWidget>
#include <QRadioButton>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QHostInfo>
#include <QProcess>
#include <QPushButton>

#include <cstdio>

#include "AdminCredential.h"
#include "../../plugins/filetransfer/CollectOptions.h"
#include "CommandBar.h"
#include "CommandDialog.h"
#include "ComputerControlListModel.h"
#include "ComputerCsv.h"
#include "VncViewWidget.h"
#include "ComputerMonitoringWidget.h"
#include "ComputersPage.h"
#include "FeatureManager.h"
#include "PluginManager.h"
#include "FeatureMessage.h"
#include "FloorCanvas.h"
#include "MainWindow.h"
#include "MapData.h"
#include "MapTheme.h"
#include "MapWidget.h"
#include "PasswordDialog.h"
#include "MasterShell.h"
#include "RoomCanvas.h"
#include "SettingsPage.h"
#include "StartFeature.h"
#include "UserConfig.h"
#include "VeyonConfiguration.h"
#include "VeyonMaster.h"
#include "VeyonWorkerInterface.h"


static int failures = 0;

static void check(bool ok, const char* what)
{
	std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
	std::fflush(stdout);
	failures += ok ? 0 : 1;
}


static QUuid fixedUid(int number)
{
	return QUuid(QStringLiteral("00000000-0000-4000-8000-%1").arg(number, 12, 10, QLatin1Char('0')));
}


// два кабинета: в 604 восемь компьютеров, в 605 один
// кабинет из присланной схемы: те же места, компьютеры подставные
static QUuid definePlanRoom(const FloorPlan& plan)
{
	QUuid location;
	for (auto it = plan.rooms.constBegin(); it != plan.rooms.constEnd(); ++it)
	{
		if (location.isNull() || it->computers.size() > plan.rooms.value(location).computers.size())
		{
			location = it.key();
		}
	}
	QString number = QStringLiteral("605");
	for (const auto& floor : plan.floors)
	{
		for (const auto& room : floor.rooms)
		{
			if (room.location == location)
			{
				number = room.number;
			}
		}
	}
	QJsonArray objects{QJsonObject{{QStringLiteral("Type"), 2}, {QStringLiteral("Uid"), location.toString()},
								   {QStringLiteral("Name"), QStringLiteral("Кабинет %1").arg(number)}}};
	const auto uids = plan.rooms.value(location).computers.keys();
	for (int i = 0; i < uids.size(); ++i)
	{
		objects.append(QJsonObject{{QStringLiteral("Type"), 3}, {QStringLiteral("Uid"), uids.at(i).toString()},
								   {QStringLiteral("Name"), QStringLiteral("%1-pk-%2").arg(number).arg(i + 1)},
								   {QStringLiteral("HostAddress"), QStringLiteral("192.0.2.%1").arg(i + 1)},
								   {QStringLiteral("ParentUid"), location.toString()}});
	}
	VeyonCore::config().setValue(QStringLiteral("NetworkObjects"), objects, QStringLiteral("BuiltinDirectory"));
	return location;
}


static void defineComputers(int demoPort = 0)
{
	QJsonArray objects;
	const auto add = [&objects](int type, QUuid uid, const QString& name, const QString& host, QUuid parent) {
		QJsonObject object{{QStringLiteral("Type"), type}, {QStringLiteral("Uid"), uid.toString()}, {QStringLiteral("Name"), name}};
		if (parent.isNull() == false)
		{
			object[QStringLiteral("ParentUid")] = parent.toString();
			object[QStringLiteral("HostAddress")] = host;
		}
		objects.append(object);
	};

	add(2, fixedUid(604), QStringLiteral("Кабинет 604"), {}, {});
	add(2, fixedUid(605), QStringLiteral("Кабинет 605"), {}, {});
	for (int i = 1; i <= 8; ++i)
	{
		add(3, fixedUid(i), QStringLiteral("ПК-0%1").arg(i), i == 4 && demoPort ? QStringLiteral("127.0.0.1:%1").arg(demoPort) : QStringLiteral("192.0.2.%1").arg(i),
			fixedUid(604));
	}
	add(3, fixedUid(20), QStringLiteral("ПК-20"), QStringLiteral("192.0.2.20"), fixedUid(605));

	VeyonCore::config().setValue(QStringLiteral("NetworkObjects"), objects, QStringLiteral("BuiltinDirectory"));
}


// этаж и кабинет, как на макетах
static QString demoPlan()
{
	FloorPlan plan;
	Floor floor;
	floor.name = QStringLiteral("6 этаж");
	const std::pair<int, QRectF> rooms[] = {
		{604, {420, 380, 340, 200}}, {605, {780, 380, 170, 200}},
		{601, {60, 100, 200, 180}}, {602, {280, 100, 200, 180}}, {603, {500, 100, 200, 180}}};
	for (const auto& [number, rect] : rooms)
	{
		floor.rooms.append({QString::number(number), number == 604 || number == 605 ? fixedUid(number) : QUuid(), rect});
	}
	plan.floors.append(floor);

	const QPointF places[] = {{110, 120}, {285, 120}, {460, 120}, {635, 120}, {810, 120}, {810, 300}, {810, 480}, {810, 660}};
	for (int i = 0; i < 8; ++i)
	{
		plan.rooms[fixedUid(604)].computers[fixedUid(i + 1)] = {places[i], 0};
	}
	return plan.toJson();
}


// ПК 1–6 и 20 «в сети»
class DemoData : public MapData
{
public:
	using MapData::MapData;

	bool teacher = false;

	bool isAdministrator() const override
	{
		return teacher == false;
	}

	static bool online(QUuid computer)
	{
		for (int i : {1, 2, 3, 4, 5, 6, 20})
		{
			if (computer == fixedUid(i))
			{
				return true;
			}
		}
		return false;
	}

	ComputerControlInterface::State state(QUuid computer) const override
	{
		return online(computer) ? ComputerControlInterface::State::Connected : ComputerControlInterface::State::HostOffline;
	}

	QImage screenImage(QUuid computer, const QImage&) const override
	{
		return thumbnail(computer);
	}

	QImage thumbnail(QUuid computer) const override
	{
		QImage image(320, 180, QImage::Format_RGB32);
		image.fill(QColor::fromHsv(int(qHash(computer) % 360), 90, 220));
		QPainter painter(&image);
		painter.fillRect(30, 25, 200, 120, Qt::white);
		painter.drawText(image.rect(), Qt::AlignCenter, QStringLiteral("тестовый экран"));
		return image;
	}
};


static void wait(int milliseconds)
{
	QElapsedTimer timer;
	timer.start();
	while (timer.elapsed() < milliseconds)
	{
		QApplication::processEvents(QEventLoop::AllEvents, 20);
	}
}


static void mouse(QWidget* widget, QEvent::Type type, QPointF position)
{
	const auto buttons = type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton;
	QMouseEvent event(type, position, widget->mapToGlobal(position), Qt::LeftButton, buttons, Qt::NoModifier);
	QApplication::sendEvent(widget, &event);
}


static void drag(QWidget* widget, QPointF from, QPointF to)
{
	mouse(widget, QEvent::MouseButtonPress, from);
	mouse(widget, QEvent::MouseMove, (from + to) / 2);
	mouse(widget, QEvent::MouseMove, to);
	mouse(widget, QEvent::MouseButtonRelease, to);
}


// ответить на модальное окно, которое откроется после следующего действия
static void answerDialog(const QString& file = {})
{
	QTimer::singleShot(300, qApp, [file]() {
		auto dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
		if (dialog == nullptr)
		{
			check(false, "ожидалось модальное окно");
			return;
		}
		if (auto fileDialog = qobject_cast<QFileDialog*>(dialog))
		{
			fileDialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))->setText(QDir::toNativeSeparators(file));
		}
		QMetaObject::invokeMethod(dialog, "accept");
	});
}


template<class T>
static T* find(QWidget* parent, const char* name)
{
	auto widget = parent->findChild<T*>(QLatin1String(name));
	if (widget == nullptr)
	{
		std::printf("FAIL  нет элемента %s\n", name);
		std::exit(1);
	}
	return widget;
}


static void click(QWidget* parent, const char* name)
{
	find<QPushButton>(parent, name)->click();
	wait(50);
}


template<class T>
static T* canvasOf(QWidget* page)
{
	return page->findChild<T*>();
}


static ComputerControlInterface::Pointer monitored(VeyonMaster& master, int number)
{
	for (const auto& controlInterface : master.computerControlListModel().computerControlInterfaces())
	{
		if (controlInterface->computer().networkObjectUid() == fixedUid(number))
		{
			return controlInterface;
		}
	}
	return {};
}


static void select(ComputerMonitoringWidget* view, std::initializer_list<int> numbers)
{
	view->clearSelection();
	for (int row = 0; row < view->model()->rowCount(); ++row)
	{
		const auto index = view->model()->index(row, 0);
		const auto controlInterface = index.data(ComputerControlListModel::ControlInterfaceRole).value<ComputerControlInterface::Pointer>();
		for (int number : numbers)
		{
			if (controlInterface->computer().networkObjectUid() == fixedUid(number))
			{
				view->selectionModel()->select(index, QItemSelectionModel::Select);
			}
		}
	}
	wait(100);
}


static QAction* findAction(QMenu* menu, const QString& name)
{
	const auto actions = menu->actions();
	for (auto action : actions)
	{
		if (action->objectName() == name)
		{
			return action;
		}
		if (action->menu())
		{
			if (auto found = findAction(action->menu(), name))
			{
				return found;
			}
		}
	}
	return nullptr;
}


// прочитать и закрыть отказом окно, которое откроет следующее действие
static QString rejectDialog(const std::function<void()>& action, const std::function<void(QDialog*)>& inspect = {})
{
	QString text;
	QTimer::singleShot(400, qApp, [&text, inspect]() {
		auto dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
		if (dialog == nullptr)
		{
			return;
		}
		if (inspect)
		{
			inspect(dialog);
		}
		if (auto box = qobject_cast<QMessageBox*>(dialog))
		{
			text = box->text();
			box->button(QMessageBox::No)->click();
			return;
		}
		const auto labels = dialog->findChildren<QLabel*>();
		for (auto item : labels)
		{
			text += item->text();
		}
		dialog->reject();
	});
	action();
	wait(600);
	return text;
}


static void checkSettingsPage(VeyonMaster& master, MainWindow* window, const std::function<void(const char*)>& shot)
{
	auto page = window->shell()->findChild<QWidget*>(QStringLiteral("settingsPage"));
	auto computers = window->shell()->computers();
	auto view = computers->findChild<ComputerMonitoringWidget*>();
	auto filtersMenu = find<QMenu>(computers, "filtersMenu");
	auto onlyPowered = findAction(filtersMenu, QStringLiteral("filterPoweredOn"));
	auto onlyUsers = findAction(filtersMenu, QStringLiteral("filterWithUsers"));
	auto onlyOffline = findAction(filtersMenu, QStringLiteral("filterOffline"));
	const auto filterText = [computers]() { return find<QPushButton>(computers, "computersFilters")->text(); };
	auto menuSlider = find<QSlider>(find<QMenu>(computers, "sizeMenu"), "sizeSlider");
	auto slider = find<QSlider>(page, "settingsSize");
	auto automatic = find<QCheckBox>(page, "settingsAutoSize");
	auto powered = find<QCheckBox>(page, "settingsPoweredOn");
	auto users = find<QCheckBox>(page, "settingsWithUsers");
	auto& config = master.userConfig();

	window->shell()->showSection(MasterShell::SettingsSection);
	wait(300);
	check(find<QWidget>(page, "configuratorBlock")->isVisibleTo(page), "администратор видит «Открыть Veyon Configurator»");

	slider->setValue(240);
	wait(300);
	check(view->iconSize().width() == 240 && config.monitoringScreenSize() == 240 && menuSlider->value() == 240 &&
		  find<QLabel>(page, "settingsSizeValue")->text() == QStringLiteral("240 пкс"),
		  "размер из «Настроек» применён, записан и виден в «Компьютерах»");
	menuSlider->setValue(180);
	check(slider->value() == 180, "размер из «Компьютеров» виден в «Настройках»");

	automatic->click();
	check(config.autoAdjustMonitoringIconSize() && slider->isEnabled() == false && menuSlider->isEnabled() == false,
		  "автоподбор записан и отключает оба регулятора");
	automatic->click();
	check(config.autoAdjustMonitoringIconSize() == false && slider->isEnabled() && menuSlider->isEnabled(),
		  "без автоподбора регуляторы снова доступны");

	powered->click();
	check(config.filterPoweredOnComputers() && onlyPowered->isChecked() && view->model()->rowCount() == 0,
		  "«только включённые» применяется и виден в фильтрах «Компьютеров»");
	users->click();
	check(config.filterComputersWithLoggedOnUsers() && onlyUsers->isChecked() && filterText().contains(QStringLiteral("· 2")),
		  "оба фильтра сразу, на кнопке «Фильтры» их число");
	powered->click();
	users->click();
	check(onlyPowered->isChecked() == false && onlyUsers->isChecked() == false && view->model()->rowCount() == 8,
		  "без фильтров видны все ПК");

	onlyPowered->trigger();
	check(powered->isChecked() && users->isChecked() == false, "фильтр из «Компьютеров» виден в «Настройках»");
	onlyUsers->trigger();
	check(users->isChecked() && powered->isChecked(), "второй фильтр добавляется к первому");
	onlyOffline->trigger();
	check(users->isChecked() == false && powered->isChecked() == false && view->model()->rowCount() == 8,
		  "«Не в сети» выключает оба переключателя");
	powered->click();
	check(onlyOffline->isChecked() == false && view->model()->rowCount() == 0, "включение фильтра отменяет «Не в сети»");
	powered->click();

	shot("08-settings");

	bool aboutShown = false;
	QTimer::singleShot(400, qApp, [&aboutShown]() {
		if (auto dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget()))
		{
			aboutShown = dialog->inherits("AboutDialog");
			dialog->reject();
		}
	});
	click(page, "about");
	wait(600);
	check(aboutShown, "«О программе» открывает AboutDialog");

	// новый компьютер в каталоге появляется после «Обновить список»
	const auto inRoom = [&master]() { return MapData(master).location(fixedUid(604)).computers.size(); };
	auto objects = VeyonCore::config().value(QStringLiteral("NetworkObjects"), QStringLiteral("BuiltinDirectory"), QVariant()).toJsonArray();
	objects.append(QJsonObject{{QStringLiteral("Type"), 3}, {QStringLiteral("Uid"), fixedUid(9).toString()},
							   {QStringLiteral("Name"), QStringLiteral("ПК-09")}, {QStringLiteral("HostAddress"), QStringLiteral("192.0.2.9")},
							   {QStringLiteral("ParentUid"), fixedUid(604).toString()}});
	VeyonCore::config().setValue(QStringLiteral("NetworkObjects"), objects, QStringLiteral("BuiltinDirectory"));
	check(inRoom() == 8, "до обновления в списке восемь ПК");
	click(page, "reloadComputers");
	wait(500);
	check(inRoom() == 9, "«Обновить список» перечитывает каталог");
	std::printf("      подключено после обновления: %d\n", master.computerControlListModel().rowCount());
	defineComputers();
	click(page, "reloadComputers");
	wait(500);
	check(inRoom() == 8 && master.computerControlListModel().rowCount() == 8, "прежний список восстановлен");
}


static void checkCsv()
{
	const auto parse = [](const QString& text) { return ComputerCsv::parse(text.toUtf8()); };

	auto parsed = parse(QStringLiteral("Кабинет;Имя;Адрес;MAC\r\n604;ПК-01;192.0.2.1;AA:BB:CC:DD:EE:01\r\n\r\n604;ПК-02;;\r\n"));
	check(parsed.errors.isEmpty() && parsed.rows.size() == 2 && parsed.rows[1].host == QStringLiteral("ПК-02"),
		  "CSV: заголовок пропущен, пустой адрес берётся из имени");
	parsed = parse(QStringLiteral("ip,name,room\n192.0.2.5,\"ПК, у окна\",605\n"));
	check(parsed.errors.isEmpty() && parsed.rows.value(0).location == QStringLiteral("605") &&
		  parsed.rows.value(0).name == QStringLiteral("ПК, у окна"), "CSV: другой порядок столбцов, запятые и кавычки");
	parsed = parse(QStringLiteral("604;ПК-01;192.0.2.1\n"));
	check(parsed.errors.isEmpty() && parsed.rows.size() == 1, "CSV: файл без заголовка");
	check(parse(QStringLiteral("604;ПК;192.0.2.1;12:34\n")).errors.size() == 1 &&
		  parse(QStringLiteral(";ПК;192.0.2.1;\n")).errors.size() == 1 &&
		  parse(QStringLiteral("604;\"a;b\";192.0.2.1;\n")).errors.size() == 1 &&
		  parse(QStringLiteral("Кабинет;Имя;Адрес\n")).errors.size() == 1 &&
		  ComputerCsv::parse(QByteArray(3 * 1024 * 1024, 'a')).errors.size() == 1,
		  "CSV: неверные MAC и кабинет, «;» в значении, пустой и огромный файл отклонены");

	const QList<ComputerCsv::Row> rows{{QStringLiteral("604"), QStringLiteral("=1+1"), QStringLiteral("192.0.2.1"), {},
										QStringLiteral("В сети"), QStringLiteral("Иванов; И.")}};
	const auto written = ComputerCsv::write(rows);
	check(written.startsWith("\xEF\xBB\xBF") && written.contains("'=1+1") && written.contains("\"") &&
		  ComputerCsv::parse(written).rows.value(0).name == QStringLiteral("=1+1"),
		  "CSV: экспорт открывается в Excel без формул и читается обратно");

	const auto directory = VeyonCore::config().value(QStringLiteral("NetworkObjects"), QStringLiteral("BuiltinDirectory"), QVariant()).toJsonArray();
	const auto comparison = ComputerCsv::compare(parse(QStringLiteral(
		"кабинет 604;ПК-01;192.0.2.1;\nкабинет 604;ПК-02;192.0.2.99;\nКабинет 700;ПК-70;192.0.2.70;\n")).rows, directory);
	check(comparison.existing == 1 && comparison.changed == 1 && comparison.fresh.size() == 2 &&
		  comparison.fresh[0].location == QStringLiteral("Кабинет 604"),
		  "CSV: уже имеющиеся не добавляются, изменённые названы, кабинет не раздваивается");
	check(SettingsPage::importParameters(QStringLiteral("C:/t/a b.csv")) ==
		  QStringLiteral("networkobjects import \"C:\\t\\a b.csv\" format \"%location%;%name%;%host%;%mac%\""),
		  "CSV: параметры veyon-cli");
}


static void checkSettingsFeatures(VeyonMaster& master, MainWindow* window, const QString& settings)
{
	auto page = window->shell()->settings();
	window->shell()->showSection(MasterShell::SettingsSection);
	wait(300);

	checkCsv();

	const auto all = page->collectComputers(false, 3000);
	const auto online = page->collectComputers(true, 3000);
	check(all && all->size() == 9 && online && online->size() == 7, "экспорт: все 9 ПК, в сети 7");
	check(all && all->value(0).location == QStringLiteral("Кабинет 604") && all->value(0).name == QStringLiteral("ПК-01") &&
		  all->value(0).host == QStringLiteral("192.0.2.1") && all->value(0).status == QStringLiteral("В сети"),
		  "экспорт: кабинет, имя, адрес, статус");

	// перенос схем
	const auto before = master.userConfig().floorPlan();
	const auto file = settings + QStringLiteral("/plans.veyonmap");
	check(page->savePlans(file), "схемы сохранены в файл");
	int unmatched = -1;
	QString error;
	SharedPlan::write(master.userConfig(), {});
	check(page->loadPlans(file, unmatched, error) && unmatched == 0, "схемы загружены из файла");
	auto loaded = FloorPlan::fromJson(master.userConfig().floorPlan());
	const auto original = FloorPlan::fromJson(before);
	check(loaded.floors.size() == original.floors.size() &&
		  loaded.rooms.value(fixedUid(604)).computers.size() == original.rooms.value(fixedUid(604)).computers.size() &&
		  loaded.floors.value(0).background != original.floors.value(0).background &&
		  window->shell()->map()->background(loaded.floors.value(0).background).isNull() == false,
		  "этажи, расстановка и подложка на месте");

	// другой компьютер: у кабинетов и ПК свои UID, но те же названия
	QFile saved(file);
	check(saved.open(QFile::ReadOnly), "файл схем читается");
	auto data = QString::fromUtf8(saved.readAll());
	saved.close();
	data.replace(fixedUid(604).toString(), fixedUid(904).toString()).replace(fixedUid(1).toString(), fixedUid(901).toString());
	QFile foreign(settings + QStringLiteral("/foreign.veyonmap"));
	check(foreign.open(QFile::WriteOnly), "чужой файл записан");
	foreign.write(data.toUtf8());
	foreign.close();
	check(page->loadPlans(foreign.fileName(), unmatched, error) && unmatched == 0, "схемы с другого ПК загружены");
	loaded = FloorPlan::fromJson(master.userConfig().floorPlan());
	check(loaded.rooms.value(fixedUid(604)).computers.contains(fixedUid(1)) &&
		  loaded.floors.value(0).rooms.value(0).location == fixedUid(604), "кабинет и ПК найдены по названиям");
	check(QDir(SharedPlan::imageDirectory()).entryList({QStringLiteral("backup-*.veyonmap")}).isEmpty() == false, // общая папка схем
		  "перед заменой сохранена копия прежних схем");

	QFile broken(settings + QStringLiteral("/broken.veyonmap"));
	check(broken.open(QFile::WriteOnly), "испорченный файл записан");
	broken.write("{\"format\":\"x\"}");
	broken.close();
	const auto kept = master.userConfig().floorPlan();
	check(page->loadPlans(broken.fileName(), unmatched, error) == false && master.userConfig().floorPlan() == kept,
		  "посторонний файл отклонён, схемы не тронуты");
	SharedPlan::write(master.userConfig(), before);
	master.userConfig().flushStore();
	window->shell()->map()->reload();

	// записи экранов
	const auto recordings = settings + QStringLiteral("/recordings");
	QDir().mkpath(recordings + QStringLiteral("/2020-01-01_10-00-00"));
	QDir().mkpath(recordings + QStringLiteral("/мои файлы"));
	QDir().mkpath(recordings + QLatin1Char('/') + QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd_HH-mm-ss")));
	page->setRecordingsFolder(recordings);
	const auto old = page->oldRecordings(30);
	check(old.size() == 1 && old.first().endsWith(QStringLiteral("2020-01-01_10-00-00")),
		  "к удалению только старые папки записей, чужие и свежие не трогаются");
	check(find<QLabel>(page, "recordingsInfo")->text().startsWith(QStringLiteral("Записей: 3")), "показано число записей");

	// сайт экзамена
	click(page, "sectionExam");
	auto url = find<QLineEdit>(page, "examUrl");
	url->setText(QStringLiteral("exam.example.com"));
	Q_EMIT url->editingFinished();
	const auto stored = []() {
		return QSettings(SettingsPage::labSettingsFile(), QSettings::IniFormat).value(QStringLiteral("ExamUrl")).toString();
	};
	check(stored() == QStringLiteral("http://exam.example.com"), "адрес экзамена сохранён");
	url->setText(QStringLiteral("file:///C:/windows"));
	Q_EMIT url->editingFinished();
	check(stored() == QStringLiteral("http://exam.example.com") && find<QLabel>(page, "examUrlError")->isVisibleTo(page),
		  "не адрес сайта не сохраняется");
	click(page, "sectionExam");
	window->shell()->showSection(MasterShell::ComputersSection);
	wait(500);
	QString proposed;
	QTimer::singleShot(400, qApp, [&proposed]() {
		if (auto dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget()))
		{
			auto picker = static_cast<ProgramPicker*>(find<QWidget>(dialog, "sitePicker"));
			proposed = picker ? picker->chosen().join(QLatin1Char('\n')) : QString();
			dialog->reject();
		}
	});
	for (const auto& feature : master.features())
	{
		if (feature.name() == QStringLiteral("LabExam"))
		{
			window->shell()->computers()->run(feature);
		}
	}
	wait(600);
	check(proposed == QStringLiteral("http://exam.example.com"), "окно «Экзамен» подставляет сохранённый адрес");

	window->shell()->showSection(MasterShell::SettingsSection);
	wait(300);
	const auto buttons = {"importCsv", "exportCsv", "savePlans", "loadPlans", "changePassword", "openRecordings", "deleteRecordings"};
	check(std::none_of(buttons.begin(), buttons.end(), [page](const char* name) {
		return find<QPushButton>(page, name)->isVisibleTo(page);
	}), "дополнительные функции сначала свёрнуты");
	for (const auto section : {"sectionList", "sectionPlans", "sectionRecordings", "sectionExam", "sectionInstall"})
	{
		click(page, section);
	}
	for (const auto name : buttons)
	{
		check(find<QPushButton>(page, name)->isVisibleTo(page), name);
	}

	// настоящий файл пароля пользователя не трогаем
	const auto appData = qgetenv("APPDATA");
	QTemporaryDir folder;
	qputenv("APPDATA", folder.path().toLocal8Bit());
	find<QLineEdit>(page, "adminPassword")->setText(QStringLiteral("Пароль_123"));
	click(page, "changePassword");
	check(AdminCredential::password() == QStringLiteral("Пароль_123") && AdminCredential::userName() == QStringLiteral("admin") &&
		  find<QLineEdit>(page, "adminPassword")->text().isEmpty(),
		  "общий пароль админа сохраняется из «Настроек» и читается обратно");
	qputenv("APPDATA", appData);
}


static const char* const Groups[] = {"groupLesson", "groupFiles", "groupPrograms", "groupPower", "groupSession", "groupTools"};


// заполнить меню групп и найти в них команду
// из collectcheck.h
static QDialog* collectWindow(const char* child);


static QAction* command(QWidget* page, const QString& name)
{
	for (const auto group : Groups)
	{
		auto menu = find<QMenu>(page, (QByteArray(group) + "Menu").constData());
		QMetaObject::invokeMethod(menu, "aboutToShow");
		if (auto action = findAction(menu, name))
		{
			return action;
		}
	}
	return nullptr;
}


static QStringList commandsOf(QWidget* page, const char* group)
{
	auto menu = find<QMenu>(page, (QByteArray(group) + "Menu").constData());
	QMetaObject::invokeMethod(menu, "aboutToShow");
	QStringList names;
	for (auto action : menu->actions())
	{
		if (action->isSeparator() == false)
		{
			names.append(action->objectName());
		}
	}
	return names;
}


// state() и имя пользователя компьютер получает только по сети, поэтому здесь подставляются напрямую
template<auto State, auto User>
struct Reach
{
	friend auto stateMember() { return State; }
	friend auto userMember() { return User; }
};
auto stateMember();
auto userMember();
template struct Reach<&ComputerControlInterface::m_state, &ComputerControlInterface::m_userLoginName>;


static void connectPc(const ComputerControlInterface::Pointer& computer, bool connected, const QString& user = {})
{
	(*computer).*stateMember() = connected ? ComputerControlInterface::State::Connected
										   : ComputerControlInterface::State::HostOffline;
	(*computer).*userMember() = user;
}


// выполняет step внутри окна команды, открытого action; окно потом закрывается по Esc
static void inDialog(QAction* action, const std::function<void(QDialog*)>& step)
{
	bool seen = false;
	QTimer::singleShot(400, qApp, [&seen, &step]() {
		auto dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
		if (dialog == nullptr || dialog->objectName() != QStringLiteral("commandDialog"))
		{
			return;
		}
		seen = true;
		step(dialog);
		if (dialog->isVisible())
		{
			QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
			QApplication::sendEvent(dialog, &escape);
		}
	});
	action->trigger();
	wait(900);
	check(seen && (QApplication::activeModalWidget() == nullptr), "окно команды открылось и закрылось");
}


static QString historyOf(VeyonMaster& master, const char* key)
{
	return CommandHistory::read(*master.userConfigurationObject(), QLatin1String(key)).join(QLatin1Char('|'));
}


static void checkHistory(VeyonMaster& master)
{
	auto& config = *master.userConfigurationObject();
	const auto key = QStringLiteral("SelfCheck");
	for (const auto value : {"a", "b", "c", "d", "e", "f", "b", " "})
	{
		CommandHistory::add(config, key, QLatin1String(value));
	}
	check(CommandHistory::read(config, key).join(QLatin1Char(' ')) == QStringLiteral("b f e d c"),
		  "история: без повторов, пять последних, пустое не пишется");
	CommandHistory::clear(config, key);
	for (const auto value : {"https://user:secret@example.com", "app.exe --password 123", "tool /pwd:1",
							 "net use \\\\pc\\share 123", "https://example.com/?token=abc", "пароль=123"})
	{
		CommandHistory::add(config, key, QString::fromUtf8(value));
	}
	check(CommandHistory::read(config, key).isEmpty(), "история: учётные данные не пишутся");
	CommandHistory::add(config, key, QStringLiteral("https://example.com/passage?id=1"));
	check(CommandHistory::read(config, key).size() == 1, "история: обычный адрес пишется");
	CommandHistory::clear(config, key);
}


// список программ в окне: ответ ПК подставляется, а выбор идёт щелчком мыши по строке
static void pickProgram(QWidget* dialog, const ComputerControlInterface::Pointer& computer)
{
	auto picker = dialog->inherits("ProgramPicker") ? dialog : find<QWidget>(dialog, "programPicker");
	const auto status = find<QLabel>(dialog, "programStatus")->text();
	check(status.startsWith(QStringLiteral("Собираю")), "список программ запрошен у компьютеров");
	QMetaObject::invokeMethod(picker, "receive", Q_ARG(QString, computer->computer().hostName()),
							  Q_ARG(QStringList, QStringList({QStringLiteral("Steam\tC:\\Program Files\\Steam\\steam.exe"),
															  QStringLiteral("Блокнот\tC:\\Windows\\System32\\notepad.exe")})));
	auto list = find<QListWidget>(dialog, "programList");
	check(list->count() == 2, "присланные программы в списке");
	find<QLineEdit>(dialog, "programSearch")->setText(QStringLiteral("ste"));
	// в выборе с отметками над найденным есть ещё строка «Добавить»
	check(list->findItems(QStringLiteral("Steam"), Qt::MatchStartsWith).size() == 1 &&
		  list->findItems(QStringLiteral("Блокнот"), Qt::MatchStartsWith).isEmpty(), "поиск по названию");
	wait(100);
	const auto point = QPointF(list->visualItemRect(list->item(list->count() - 1)).center());
	mouse(list->viewport(), QEvent::MouseButtonPress, point);
	mouse(list->viewport(), QEvent::MouseButtonRelease, point);
	wait(100);
}


static ProgramPicker* pickerOf(QWidget* dialog, const char* name)
{
	// окно из другой DLL: у неё свой метаобъект, и qobject_cast вернул бы пусто
	return static_cast<ProgramPicker*>(find<QWidget>(dialog, name));
}


// набранное в поле выбора добавляется по Enter
static void typeInto(QWidget* dialog, const char* field, const QString& text)
{
	auto input = find<QLineEdit>(dialog, field);
	input->setText(text);
	QKeyEvent press(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
	QApplication::sendEvent(input, &press);
}


static void checkBlockDialog(QWidget* page, const ComputerControlInterface::Pointer& pc,
							 const std::function<void(QDialog*, const char*)>& grab)
{
	click(page, "lessonBlock");
	wait(400);
	QDialog* dialog = nullptr;
	const auto widgets = qApp->topLevelWidgets();
	for (auto widget : widgets)
	{
		// главное окно тоже «содержит» поля своих диалогов, поэтому берутся только диалоги
		auto candidate = qobject_cast<QDialog*>(widget);
		if (candidate && candidate->isVisible() && candidate->findChild<QPlainTextEdit*>(QStringLiteral("blockSites")))
		{
			dialog = candidate;
		}
	}
	check(dialog != nullptr, "кнопка «Блокировка» открывает окно");
	if (dialog == nullptr)
	{
		return;
	}
	auto sites = find<QPlainTextEdit>(dialog, "blockSites");
	auto programs = find<QPlainTextEdit>(dialog, "blockPrograms");
	const auto error = find<QLabel>(dialog, "blockError");
	sites->clear();
	programs->clear();
	click(dialog, "runCommand");
	check(dialog->isVisible() && error->isVisibleTo(dialog), "пустую блокировку не отправить");
	programs->setPlainText(QStringLiteral("explorer.exe"));
	click(dialog, "runCommand");
	check(error->isVisibleTo(dialog) && error->text().contains(QStringLiteral("нельзя")), "проводник и Veyon закрыть нельзя");
	programs->clear();
	sites->setPlainText(QStringLiteral("youtube.com"));
	pickProgram(dialog, pc);
	check(programs->toPlainText() == QStringLiteral("steam.exe"), "щелчок по программе добавляет её в блокировку");
	grab(dialog, "dialog-block");
	click(dialog, "runCommand");
	wait(300);
	auto progress = find<QListWidget>(dialog, "blockProgress");
	check(progress->isVisibleTo(dialog) && progress->count() > 0, "после отправки виден ход по каждому ПК");
	grab(dialog, "dialog-block-progress");
	click(dialog, "cancelCommand");
	wait(300);
}


// ПК, чьи имена не находятся в сети (как кабинет колледжа из дома): команды не должны вешать окно
static void checkAbsentComputers(VeyonMaster& master)
{
	ComputerControlInterfaceList absent;
	for (int i = 1; i <= 12; ++i)
	{
		Computer computer;
		computer.setHostAddress(QStringLiteral("veyon-nopc-%1").arg(i));
		absent.append(ComputerControlInterface::Pointer::create(computer));
	}
	for (const auto name : {"LabBlock", "ScreenLock"})
	{
		for (const auto& feature : master.features())
		{
			if (feature.name() != QLatin1String(name))
			{
				continue;
			}
			QElapsedTimer timer;
			timer.start();
			startFeature(master, feature, absent);
			std::printf("      %s на 12 ненайденных ПК: %lld мс\n", name, static_cast<long long>(timer.elapsed()));
			check(timer.elapsed() < 2000, "команда ненайденным ПК не вешает окно");
			wait(200);
			const auto widgets = qApp->topLevelWidgets();
			for (auto widget : widgets)
			{
				if (qobject_cast<QDialog*>(widget) && widget->findChild<QPlainTextEdit*>(QStringLiteral("blockSites")))
				{
					widget->close();
				}
			}
		}
	}
}


static void checkDialogs(VeyonMaster& master, MainWindow* window, const QString& settings, const QString& shots)
{
	checkHistory(master);

	window->shell()->showSection(MasterShell::ComputersSection);
	wait(500);
	auto page = window->shell()->computers();
	auto view = page->findChild<ComputerMonitoringWidget*>();
	find<QComboBox>(page, "computersRoom")->setCurrentText(QStringLiteral("Кабинет 604"));
	find<QLineEdit>(page, "computersSearch")->clear();
	wait(300);
	select(view, {4});
	const auto pc = monitored(master, 4);
	check(pc.isNull() == false, "ПК-04 в списке");

	const auto grab = [&shots](QDialog* dialog, const char* name) {
		wait(150);
		dialog->grab().save(shots + QLatin1Char('/') + QLatin1String(name) + QStringLiteral(".png"));
	};
	const auto shown = [](QDialog* dialog, const char* name) {
		return find<QLabel>(dialog, name)->isVisibleTo(dialog);
	};
	const auto pickFirst = [](QListWidget* list) {
		QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
		list->setCurrentRow(0);
		QApplication::sendEvent(list, &enter);
	};

	auto website = command(page, QStringLiteral("OpenWebsite"));
	inDialog(website, [&](QDialog* dialog) {
		auto value = find<QLineEdit>(dialog, "commandValue");
		check(find<QLabel>(dialog, "target")->text().startsWith(QStringLiteral("ПК-04 · Кабинет 604")), "цель под заголовком");
		click(dialog, "runCommand");
		check(dialog->isVisible() && shown(dialog, "commandError"), "пустой адрес: ошибка у поля");
		value->setText(QStringLiteral("http://a b"));
		click(dialog, "runCommand");
		check(dialog->isVisible() && shown(dialog, "commandError"), "неверный адрес не отправляется");
		grab(dialog, "dialog-website-error");
		value->setText(QStringLiteral("https://cancelled.example.com"));
		click(dialog, "runCommand");
		check(dialog->isVisible() && shown(dialog, "targetError"), "ПК не в сети: команда не отправляется");
	});
	check(historyOf(master, "Websites").isEmpty(), "отменённое и неотправленное не попадает в историю");

	connectPc(pc, true);
	inDialog(website, [&](QDialog* dialog) {
		find<QLineEdit>(dialog, "commandValue")->setText(QStringLiteral("https://college.example.com"));
		click(dialog, "savePreset");
		click(dialog, "storePreset");
		check(shown(dialog, "presetError"), "запись без названия не сохраняется");
		find<QLineEdit>(dialog, "presetName")->setText(QStringLiteral("Сайт колледжа"));
		click(dialog, "storePreset");
		check(dialog->isVisible() && find<QListWidget>(dialog, "saved")->item(0)->text().startsWith(QStringLiteral("Сайт колледжа")),
			  "сайт сохранён в пресеты");
		click(dialog, "runCommand");
		check(dialog->isVisible() == false, "правильный адрес отправлен");
	});
	check(historyOf(master, "Websites") == QStringLiteral("https://college.example.com"), "отправленный сайт в истории");
	check(command(page, QStringLiteral("OpenWebsite")) != nullptr, "команда на месте после сохранения пресета");

	// с пресетом команда стала меню: окно открывается так же, как из пункта «свой сайт»
	QAction custom(window);
	QObject::connect(&custom, &QAction::triggered, window, [&master, window]() {
		for (const auto& feature : master.features())
		{
			if (feature.name() == QStringLiteral("OpenWebsite"))
			{
				window->shell()->computers()->run(feature);
				return;
			}
		}
	});
	inDialog(&custom, [&](QDialog* dialog) {
		auto value = find<QLineEdit>(dialog, "commandValue");
		pickFirst(find<QListWidget>(dialog, "recent"));
		check(dialog->isVisible() && value->text() == QStringLiteral("https://college.example.com"),
			  "запись из истории только заполняет поле");
		grab(dialog, "12-open-website");
		click(dialog, "savedTab");
		auto saved = find<QListWidget>(dialog, "saved");
		saved->setCurrentRow(0);
		QKeyEvent remove(QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier);
		QApplication::sendEvent(saved, &remove);
		check(saved->item(0)->text() == QStringLiteral("Пока пусто"), "Delete удаляет свою запись");
		click(dialog, "recentTab");
		click(dialog, "recentClear");
		check(find<QListWidget>(dialog, "recent")->item(0)->text() == QStringLiteral("Пока пусто"), "историю можно очистить");
	});
	check(historyOf(master, "Websites").isEmpty(), "очищенная история пуста");

	inDialog(command(page, QStringLiteral("StartApp")), [&](QDialog* dialog) {
		check(dialog->height() < 700 &&
			  find<QPushButton>(dialog, "recentClear")->isVisibleTo(dialog) == false,
			  "пустая история запуска занимает одну строку без лишних элементов");
		click(dialog, "runCommand");
		check(shown(dialog, "commandError"), "без приложений не запускается");
		typeInto(dialog, "programSearch", QStringLiteral("notepad.exe"));
		typeInto(dialog, "programSearch", QStringLiteral("calc.exe"));
		check(dialog->isVisible(), "Enter в поле добавляет приложение, а не запускает");
		grab(dialog, "13-start-app");
		click(dialog, "runCommand");
	});
	check(historyOf(master, "Applications") == QStringLiteral("notepad.exe\ncalc.exe"), "несколько приложений отмечены");

	inDialog(command(page, QStringLiteral("TextMessage")), [&](QDialog* dialog) {
		check(find<QLineEdit>(dialog, "messageTitle")->text().isEmpty() == false, "заголовок сообщения подставлен");
		click(dialog, "runCommand");
		check(dialog->isVisible() && shown(dialog, "commandError"), "пустое сообщение не отправляется");
		auto text = find<QTextEdit>(dialog, "commandValue");
		text->setPlainText(QStringLiteral("Сохраните работу"));
		click(dialog, "saveTemplate");
		QApplication::processEvents();
		const auto saveLink = find<QPushButton>(dialog, "saveTemplate");
		check(saveLink->height() >= saveLink->sizeHint().height(), "ссылка под шаблонами не сжата");
		text->clear();
		click(dialog, "messageTemplate");
		check(text->toPlainText() == QStringLiteral("Сохраните работу"), "шаблон подставляет текст");
		text->setPlainText(text->toPlainText() + QStringLiteral(" и закройте программы."));
		grab(dialog, "14-send-message");
		click(dialog, "runCommand");
		check(dialog->isVisible() == false, "сообщение отправлено");
	});
	inDialog(command(page, QStringLiteral("TextMessage")), [&](QDialog* dialog) {
		const auto chips = dialog->findChildren<QPushButton*>(QStringLiteral("messageTemplate"));
		check(chips.size() == 1, "сохранён только явно сохранённый шаблон");
		chips.value(0)->setFocus();
		QKeyEvent remove(QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier);
		QApplication::sendEvent(chips.value(0), &remove);
		wait(100);
		check(dialog->findChildren<QPushButton*>(QStringLiteral("messageTemplate")).isEmpty(), "шаблон можно удалить");
	});

	const auto file = settings + QStringLiteral("/Задание.txt");
	QFile source(file);
	check(source.open(QFile::WriteOnly) && source.write("test") == 4, "файл для раздачи создан");
	source.close();
	inDialog(command(page, QStringLiteral("DistributeFiles")), [&](QDialog* dialog) {
		click(dialog, "runCommand");
		check(shown(dialog, "filesError"), "без файлов передача не начинается");
		answerDialog(file);
		click(dialog, "addFiles");
		wait(600);
		check(dialog->findChildren<QPushButton*>(QStringLiteral("removeFile")).size() == 1, "файл добавлен, его можно убрать");
		find<QLineEdit>(dialog, "commandValue")->setText(QStringLiteral("Desktop/Задания"));
		click(dialog, "transferOptions");
		grab(dialog, "15-distribute-files");
		click(dialog, "runCommand");
		wait(1500);
		check(dialog->isVisible() && find<QLabel>(dialog, "transferState")->text() == QStringLiteral("Отправка завершена") &&
			  find<QPushButton>(dialog, "cancelCommand")->text() == QStringLiteral("Закрыть"), "ход передачи показан до конца");
		grab(dialog, "15-distribute-done");
	});
	check(historyOf(master, "DistributeFolders") == QStringLiteral("Desktop/Задания"), "папка раздачи в истории");

	inDialog(command(page, QStringLiteral("FileCollect")), [&](QDialog* dialog) {
		auto destination = find<QLineEdit>(dialog, "destination");
		auto run = find<QPushButton>(dialog, "runCommand");
		destination->clear();
		wait(500);
		check(run->isEnabled() == false && shown(dialog, "destinationError"), "без папки сохранения сбор не начинается");
		destination->setText(QDir::toNativeSeparators(settings + QStringLiteral("/собрано")));
		connectPc(pc, true);
		wait(1200);
		check(run->isEnabled() == false && find<QLabel>(dialog, "summary")->text().contains(QStringLiteral("вошедшего")),
			  "без вошедшего пользователя сбор не начинается");
		connectPc(pc, true, QStringLiteral("student"));
		click(dialog, "source1");
		wait(1200);
		check(run->isEnabled() && run->text() == QStringLiteral("Собрать файлы с 1 ПК"), "кнопка называет число ПК");
		grab(dialog, "16-collect-files");
		click(dialog, "collectOptions");
		wait(500);
		check(find<QLabel>(dialog, "preview")->font().family() == QStringLiteral("Consolas"), "свои стили окна сбора применились");
		grab(dialog, "16-collect-options");
		click(dialog, "runCommand");
		wait(300);
		auto progress = collectWindow("collections");
		check(progress != nullptr, "после запуска виден ход сбора");
		check(progress && progress->isModal() == false, "ход сбора не блокирует Master");
		grab(progress, "16-collect-running");
		click(progress, "stopCollect");
		wait(200);
		check(progress->windowTitle() == QStringLiteral("Сбор отменён"), "отмена останавливает сбор и оставляет список");
		grab(progress, "16-collect-cancelled");
		click(progress, "cancelCommand");
		wait(200);
	});
	check(historyOf(master, "CollectFolders") == QStringLiteral("Documents"), "исходная папка сбора в истории");

	inDialog(command(page, QStringLiteral("LabExam")), [&](QDialog* dialog) {
		auto sites = pickerOf(dialog, "sitePicker");
		sites->setChosen({});
		typeInto(dialog, "commandValue", QStringLiteral("file:///C:/windows"));
		check(dialog->isVisible() && shown(dialog, "commandError") && sites->chosen().isEmpty(), "экзамен: только адреса сайтов");
		typeInto(dialog, "commandValue", QStringLiteral("https://exam.example.com https://tests.example.org"));
		check(sites->chosen().size() == 2 && shown(dialog, "commandError") == false, "два сайта добавлены и отмечены");
		CommandHistory::add(*master.userConfigurationObject(), QStringLiteral("ExamSites"), QStringLiteral("https://test.example.com"));
		grab(dialog, "11-exam");
	});
	inDialog(command(page, QStringLiteral("LabExam")), [&](QDialog* dialog) {
		pickerOf(dialog, "sitePicker")->setChosen({});
		auto programs = pickerOf(dialog, "examPrograms");
		programs->setChosen({});
		programs->forget();
		click(dialog, "runCommand");
		check(dialog->isVisible() && shown(dialog, "commandError"), "экзамен без сайта и программ не начинается");
		pickProgram(programs, pc);
		check(programs->chosen() == QStringList{QStringLiteral("C:\\Program Files\\Steam\\steam.exe")}, "программа отмечена для экзамена");
		grab(dialog, "11-exam-programs");
	});
	inDialog(command(page, QStringLiteral("StartApp")), [&](QDialog* dialog) {
		auto value = pickerOf(dialog, "programPicker");
		pickProgram(dialog, pc);
		check(value && value->chosen() == QStringList{QStringLiteral("\"C:\\Program Files\\Steam\\steam.exe\"")},
			  "«Запустить приложение»: путь из списка в кавычках");
		grab(dialog, "dialog-app-programs");
	});
	checkBlockDialog(page, pc, grab);
	checkAbsentComputers(master);

	connectPc(pc, false);
	view->clearSelection();
}


// остальные окна: открываются в общей теме и закрываются без действия
static void checkOtherWindows(VeyonMaster& master, MainWindow* window, const QString& settings, const QString& shots)
{
	const auto capture = [&shots](const char* name, const char* what, const std::function<void()>& open) {
		bool seen = false;
		QTimer::singleShot(900, qApp, [&seen, &shots, name]() {
			if (auto dialog = QApplication::activeModalWidget())
			{
				seen = true;
				dialog->grab().save(shots + QLatin1Char('/') + QLatin1String(name) + QStringLiteral(".png"));
				qobject_cast<QDialog*>(dialog)->reject();
			}
		});
		open();
		wait(1300);
		check(seen && QApplication::activeModalWidget() == nullptr, what);
	};

	window->shell()->showSection(MasterShell::ComputersSection);
	wait(500);
	auto page = window->shell()->computers();
	auto view = page->findChild<ComputerMonitoringWidget*>();
	select(view, {4});

	capture("w-confirm", "окно подтверждения", [window]() {
		QMessageBox::question(window, QStringLiteral("Перезагрузка"), QStringLiteral("Действительно перезагрузить выбранные компьютеры?"));
	});
	capture("w-error", "окно ошибки", [window]() {
		QMessageBox::critical(window, QStringLiteral("Импорт схемы"), QStringLiteral("Не удалось открыть файл схемы."));
	});
	capture("w-password", "окно входа Veyon", [window]() { PasswordDialog(window).exec(); });
	capture("w-login", "окно входа пользователя", [page]() { command(page, QStringLiteral("UserLogin"))->trigger(); });
	// спрашивают всегда, хотя в настройках Veyon подтверждения по умолчанию выключены
	for (const auto& [name, what] : {std::pair{"Reboot", "перезагрузка спрашивает подтверждение"},
									 std::pair{"PowerDownNow", "выключение спрашивает подтверждение"},
									 std::pair{"UserLogoff", "выход из системы спрашивает подтверждение"}})
	{
		capture(("w-confirm-" + QByteArray(name)).constData(), what, [page, name = name]() {
			command(page, QLatin1String(name))->trigger();
		});
	}
	capture("w-powerdown", "окно выключения с задержкой", [page]() {
		QTimer::singleShot(300, qApp, []() {
			if (auto dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget()))
			{
				click(dialog, "confirmAction");
			}
		});
		command(page, QStringLiteral("PowerDownDelayed"))->trigger();
	});

	// установка: файл выбирается, но окно установки отменяется — PowerShell не запускается
	const auto installer = settings + QStringLiteral("/program-setup.exe");
	QFile file(installer);
	check(file.open(QFile::WriteOnly), "файл установщика создан");
	file.close();
	// «Установить программу» открывает «Панель управления» на вкладке установки из папки, а не копирует установщик
	command(page, QStringLiteral("LabInstall"))->trigger();
	wait(2000);
	if (const auto chooser = QApplication::activeModalWidget())
	{
		chooser->close();
		wait(300);
	}
	QWidget* installPanel = nullptr;
	for (auto widget : qApp->topLevelWidgets())
	{
		if (widget->objectName() == QStringLiteral("remoteSettings") && widget->isVisible())
		{
			installPanel = widget;
		}
	}
	check(installPanel != nullptr, "«Установить программу» открывает панель управления");
	if (installPanel)
	{
		check(installPanel->findChild<QPushButton*>(QStringLiteral("shareStart")) != nullptr,
			  "панель открыта на вкладке установки из папки");
		installPanel->close();
		wait(300);
	}

	// экзамен целиком; без ffmpeg в PATH запись не начнётся и в «Видео» ничего не появится
	const auto path = qgetenv("PATH");
	qputenv("PATH", "");
	connectPc(monitored(master, 4), true);
	const auto running = []() -> QDialog* {
		const auto widgets = QApplication::topLevelWidgets();
		for (auto widget : widgets)
		{
			if (widget->isVisible() && widget->windowTitle() == QStringLiteral("Идёт экзамен"))
			{
				return qobject_cast<QDialog*>(widget);
			}
		}
		return nullptr;
	};
	QTimer::singleShot(500, qApp, []() {
		if (auto dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget()))
		{
			pickerOf(dialog, "sitePicker")->setChosen({QStringLiteral("https://exam.example.com")});
			// следом откроется сообщение, что запись не начата
			QTimer::singleShot(500, qApp, []() {
				if (auto box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
				{
					box->accept();
				}
			});
			click(dialog, "runCommand");
		}
	});
	command(page, QStringLiteral("LabExam"))->trigger();
	wait(2000);
	auto exam = running();
	check(exam != nullptr && exam->isModal() == false, "экзамен запущен, окно не мешает работать");
	if (exam)
	{
		exam->grab().save(shots + QStringLiteral("/w-exam-running.png"));
		QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
		QApplication::sendEvent(exam, &enter);
		wait(200);
		check(running() == exam, "Enter не заканчивает экзамен");
		click(exam, "cancelCommand");
		command(page, QStringLiteral("LabExam"))->trigger();
		wait(300);
		check(running() == exam, "скрытое окно открывается снова, экзамен тот же");
		click(exam, "runCommand");
		wait(300);
		check(running() == nullptr, "«Закончить экзамен» заканчивает");
	}
	connectPc(monitored(master, 4), false);
	qputenv("PATH", path);

	view->clearSelection();
	for (const auto& [name, panel] : {std::pair{"w-screenshots", "screenshotsPanel"}, std::pair{"w-slideshow", "slideshowPanel"},
									  std::pair{"w-spotlight", "spotlightPanel"}})
	{
		click(page, panel);
		wait(500);
		window->grab().save(shots + QLatin1Char('/') + QLatin1String(name) + QStringLiteral(".png"));
		click(page, panel);
		wait(200);
	}
	auto manual = window->findChild<QToolButton*>(QStringLiteral("computerSelectPanelButton"));
	manual->toggle();
	wait(500);
	window->grab().save(shots + QStringLiteral("/w-select.png"));
	manual->toggle();
	wait(300);

	window->shell()->showSection(MasterShell::SettingsSection);
	wait(300);
	capture("w-about", "окно «О программе»", [window]() { click(window->shell()->settings(), "about"); });
}


// панель команд в открытом кабинете на карте
static void checkRoomCommands(VeyonMaster& master, MainWindow* window, const std::function<void(const char*)>& shot)
{
	auto map = window->shell()->map();
	window->shell()->showSection(MasterShell::MapSection);
	map->showRoom(fixedUid(604));
	wait(600);
	auto page = map->widget(MapWidget::RoomPage);
	const auto counter = [page]() { return find<QLabel>(page, "counter")->text(); };
	const auto target = [page](const QString& name) {
		QString text;
		if (auto action = command(page, name))
		{
			inDialog(action, [&text](QDialog* dialog) { text = find<QLabel>(dialog, "target")->text(); });
		}
		return text;
	};

	check(counter() == QStringLiteral("Все ПК кабинета: 8") && find<QPushButton>(page, "groupLesson")->isEnabled(),
		  "в кабинете есть панель команд на весь кабинет");
	check(target(QStringLiteral("TextMessage")).startsWith(QStringLiteral("Все показанные ПК: 8 · Кабинет 604")),
		  "без выбора команда идёт всему кабинету");
	canvasOf<RoomCanvas>(page)->selectComputer(fixedUid(4));
	map->showRoom(fixedUid(604), fixedUid(4));
	wait(400);
	check(counter() == QStringLiteral("Выбран 1 ПК") &&
		  target(QStringLiteral("TextMessage")).startsWith(QStringLiteral("ПК-04 · Кабинет 604")),
		  "выбранный на плане ПК получает команду один");
	shot("02-classroom");
	find<QCheckBox>(page, "selectAll")->click();
	wait(200);
	check(counter() == QStringLiteral("Выбрано 8 ПК") && canvasOf<RoomCanvas>(page)->selectedComputers().size() == 8 &&
		  find<QCheckBox>(page, "selectAll")->checkState() == Qt::Checked,
		  "отметка слева выбирает все ПК кабинета на плане");
	find<QCheckBox>(page, "selectAll")->click();
	wait(200);
	check(counter() == QStringLiteral("Все ПК кабинета: 8") && canvasOf<RoomCanvas>(page)->selectedComputers().isEmpty(),
		  "повторный щелчок по отметке снимает выбор на плане");

	// кабинет, которого нет в «Компьютерах»: соединение принадлежит карте
	map->showRoom(fixedUid(605));
	wait(600);
	check(counter() == QStringLiteral("Все ПК кабинета: 1") &&
		  master.computerControlListModel().computerControlInterfaces().size() == 8,
		  "кабинет на карте не меняет выбор в «Компьютерах»");
	check(target(QStringLiteral("TextMessage")).contains(QStringLiteral("ПК-20")), "команда идёт ПК этого кабинета");
	check(window->mapComputers().size() == 1 &&
		  window->mapComputers().value(0)->computer().networkObjectUid() == fixedUid(20),
		  "соединение, которому отправляли команду, удерживается");
	map->showOverview();
	wait(300);
}


static void checkComputersPage(VeyonMaster& master, MainWindow* window, const std::function<void(const char*)>& shot)
{
	auto page = window->shell()->computers();
	auto view = page->findChild<ComputerMonitoringWidget*>();
	const auto visible = [page](const char* name) { return find<QWidget>(page, name)->isVisibleTo(page); };
	const auto enabled = [page](const char* name) { return find<QWidget>(page, name)->isEnabled(); };
	const auto text = [page](const char* name) { return find<QLabel>(page, name)->text(); };
	auto rooms = find<QComboBox>(page, "computersRoom");
	auto search = find<QLineEdit>(page, "computersSearch");
	auto filtersMenu = find<QMenu>(page, "filtersMenu");
	auto actions = find<QWidget>(view->viewport(), "cardActions");
	// действия лежат целиком внутри карточки с этим ПК
	const auto onCard = [view, actions](int number) {
		for (int row = 0; row < view->model()->rowCount(); ++row)
		{
			const auto index = view->model()->index(row, 0);
			const auto controlInterface = index.data(ComputerControlListModel::ControlInterfaceRole).value<ComputerControlInterface::Pointer>();
			if (controlInterface->computer().networkObjectUid() == fixedUid(number))
			{
				return actions->isVisibleTo(view) && view->visualRect(index).contains(actions->geometry());
			}
		}
		return false;
	};

	window->shell()->showSection(MasterShell::ComputersSection);
	wait(300);
	shot("06-computers-empty");
	check(visible("emptyState") && visible("chooseRoom"), "без кабинета показано пустое состояние");
	const auto anyGroup = [&enabled]() {
		return std::any_of(std::begin(Groups), std::end(Groups), [&enabled](const char* group) { return enabled(group); });
	};
	check(anyGroup() == false && enabled("selectAll") == false,
		  "в пустом состоянии все группы и отметка «все» выключены");
	check(visible("computersRoom") == false && visible("commandBar") == false && visible("computersFilters") == false &&
		  visible("screenshotsPanel") == false, "в пустом состоянии только заголовок и одна кнопка");
	click(page, "chooseRoom");
	wait(300);
	auto roomMenu = find<QMenu>(page, "roomMenu");
	check(roomMenu->isVisible() && roomMenu->actions().first()->text() == QStringLiteral("Кабинет 604"),
		  "«Выбрать кабинет» показывает список кабинетов");
	roomMenu->close();
	const auto manual = [rooms]() {
		rooms->setCurrentIndex(rooms->count() - 1);
		Q_EMIT rooms->activated(rooms->currentIndex());
		wait(500);
	};
	manual();
	check(visible("emptyState") == false && rooms->itemText(rooms->count() - 1) == QStringLiteral("Скрыть список ПК"),
		  "открывается прежний список для выбора ПК вручную");
	shot("computers-manual");
	manual();
	check(visible("emptyState"), "список ручного выбора закрывается");

	rooms->setCurrentIndex(rooms->findData(fixedUid(604)));
	Q_EMIT rooms->activated(rooms->currentIndex());
	wait(500);
	check(master.computerControlListModel().rowCount() == 8 && view->model()->rowCount() == 8,
		  "выбор кабинета подключает его восемь компьютеров");
	check(visible("emptyState") == false, "пустое состояние убрано");
	check(rooms->currentData().toUuid() == fixedUid(604), "выбранный кабинет показан в списке");
	check(text("counter") == QStringLiteral("Все показанные: 8 ПК"), "без выделения счётчик говорит про все показанные");
	check(actions->isVisibleTo(view) == false && enabled("screenshot") && enabled("selectAll") &&
		  find<QCheckBox>(page, "selectAll")->checkState() == Qt::Unchecked,
		  "без выделения нет действий на карточке, снимок — со всех показанных");

	select(view, {7});
	check(enabled("viewScreen") == false && enabled("control") == false && enabled("screenshot") == false,
		  "для ПК не в сети просмотр, управление и снимок недоступны");
	select(view, {4, 5});
	check(text("counter") == QStringLiteral("Выбрано 2 ПК") && actions->isVisibleTo(view) == false && enabled("screenshot"),
		  "два ПК: счётчик 2, снимок доступен, действий на карточке нет");
	select(view, {4});
	check(text("counter") == QStringLiteral("Выбран 1 ПК") && onCard(4) && enabled("viewScreen") && enabled("control") &&
		  enabled("screenshot"), "один ПК: действия на его карточке");
	check(master.selectedComputerControlInterfaces().size() == 1, "Veyon получает то же выделение");
	shot("05-computers");

	const auto before = QApplication::topLevelWidgets();
	click(page, "viewScreen");
	wait(800);
	bool opened = false;
	const auto after = QApplication::topLevelWidgets();
	for (auto widget : after)
	{
		if (before.contains(widget) == false && widget->windowTitle().contains(QStringLiteral("ПК-04")))
		{
			opened = true;
			widget->close();
		}
	}
	check(opened, "«Просмотр экрана» в «Компьютерах» открывает окно выбранного ПК");

	monitored(master, 2)->setUserInformation(QStringLiteral("ivanov"), QStringLiteral("Иванов Иван"));
	wait(200);
	search->setText(QStringLiteral("пк-05"));
	wait(200);
	check(view->model()->rowCount() == 1, "поиск по имени ПК");
	search->setText(QStringLiteral("ivanov"));
	wait(200);
	check(view->model()->rowCount() == 1, "поиск по логину пользователя");
	search->setText(QStringLiteral("Иванов"));
	wait(200);
	check(view->model()->rowCount() == 1, "поиск по имени пользователя");
	search->clear();
	select(view, {4});
	search->setText(QStringLiteral("ПК-05"));
	wait(200);
	check(view->selectedComputerControlInterfaces().isEmpty() && text("counter") == QStringLiteral("Все показанные: 1 ПК"),
		  "скрытый поиском ПК не остаётся выбранным");
	search->clear();
	wait(200);

	// адреса проверки никуда не ведут, поэтому для фильтра Veyon все компьютеры не в сети
	findAction(filtersMenu, QStringLiteral("filterPoweredOn"))->trigger();
	wait(200);
	check(view->model()->rowCount() == 0 && text("counter") == QStringLiteral("Ничего не найдено") && enabled("groupLesson") == false &&
		  visible("noResults") && visible("resetFilters") && visible("computersFilters"),
		  "фильтр без результата: отдельное сообщение, команды выключены");
	shot("computers-no-results");
	click(page, "resetFilters");
	wait(200);
	check(view->model()->rowCount() == 8 && visible("noResults") == false &&
		  findAction(filtersMenu, QStringLiteral("filterPoweredOn"))->isChecked() == false, "«Сбросить» возвращает все ПК");
	findAction(filtersMenu, QStringLiteral("filterOffline"))->trigger();
	wait(200);
	check(view->model()->rowCount() == 8, "фильтр «Не в сети» показывает неподключённые");
	findAction(filtersMenu, QStringLiteral("filterReset"))->trigger();
	wait(200);

	auto sizeMenu = find<QMenu>(page, "sizeMenu");
	auto slider = find<QSlider>(sizeMenu, "sizeSlider");
	const auto smallCard = view->visualRect(view->model()->index(0, 0)).size();
	slider->setValue(340);
	wait(800);
	check(view->iconSize().width() == 340 && view->visualRect(view->model()->index(0, 0)).width() > smallCard.width(),
		  "ползунок увеличивает миниатюры");
	shot("computers-large");
	slider->setValue(130);
	wait(800);
	select(view, {4});
	check(onCard(4) && find<QPushButton>(page, "viewScreen")->icon().isNull() &&
		  find<QPushButton>(page, "control")->width() >= find<QPushButton>(page, "control")->minimumSizeHint().width(),
		  "на маленькой карточке подписи целиком, без значков");
	shot("computers-small-cards");
	view->clearSelection();
	slider->setValue(220);
	wait(800);
	check(view->iconSize().width() == 220, "ползунок уменьшает миниатюры");

	for (const auto group : Groups)
	{
		check(visible(group) && enabled(group), group);
		std::printf("      %s: %s\n", group, commandsOf(page, group).join(QLatin1Char(',')).toUtf8().constData());
	}
	check(commandsOf(page, "groupLesson") == QStringList({"Demo", "ScreenLock", "TextMessage", "LabExam"}), "«Урок»");
	check(commandsOf(page, "groupFiles") == QStringList({"FileBrowser", "DistributeFiles", "FileCollect"}), "«Файлы»");
	check(commandsOf(page, "groupPrograms") == QStringList({"StartApp", "OpenWebsite", "LabInstall"}), "«Программы»");
	check(commandsOf(page, "groupPower") == QStringList({"PowerOn", "Reboot", "PowerDown"}), "«Питание»");
	check(commandsOf(page, "groupSession") == QStringList({"UserLogin", "UserLogoff"}), "«Сеанс»");
	check(commandsOf(page, "groupTools").contains(QStringLiteral("LabRecord")) &&
		  commandsOf(page, "groupTools").contains(QStringLiteral("MonitoringMode")) == false,
		  "«Инструменты»: запись есть, «Мониторинг» без активного режима не нужен");

	QStringList missing;
	for (const auto& feature : master.features())
	{
		const auto elsewhere = feature.name() == QStringLiteral("RemoteView") || feature.name() == QStringLiteral("RemoteControl") ||
							   feature.name() == QStringLiteral("Screenshot") || feature.name() == QStringLiteral("MonitoringMode") ||
							   feature.name() == QStringLiteral("RemoteSettings") ||
							   feature.name() == QStringLiteral("RoomCleanup") ||
							   feature.name() == QStringLiteral("LabBlock") ||
							   feature.name() == QStringLiteral("LabUpdate") ||
							   feature.name() == QStringLiteral("LabConsole");
		const auto found = command(page, feature.name()) != nullptr;
		if (feature.testFlag(Feature::Flag::Meta) == false && found == elsewhere)
		{
			missing.append(feature.name());
		}
	}
	std::printf("      не на месте: %s\n", missing.join(QLatin1Char(',')).toUtf8().constData());
	check(missing.isEmpty(), "каждая функция ровно в одном месте, команды правой панели не дублируются");
	check(visible("controlPanel"), "у «Панели управления» своя кнопка");
	check(visible("roomCleanup"), "у «Навести порядок» своя кнопка");
	check(visible("lessonBlock"), "у «Блокировки» своя кнопка");

	auto powerDown = command(page, QStringLiteral("PowerDown"));
	check(powerDown && powerDown->menu() && powerDown->menu()->actions().size() > 1, "варианты выключения сохранены");
	// «Демонстрация» - одна команда без подпунктов: что и как показывать, спрашивает её окно
	auto demo = command(page, QStringLiteral("Demo"));
	check(demo && demo->menu() == nullptr && demo->text() == QStringLiteral("Демонстрация…"), "«Демонстрация» - одна команда, без подпунктов");

	// клавиатура: Enter открывает меню, Esc закрывает
	for (const auto key : {Qt::Key_Space, Qt::Key_Return, Qt::Key_Down})
	{
		bool shown = false;
		auto files = find<QPushButton>(page, "groupFiles");
		auto popup = files->menu();
		files->setFocus(Qt::TabFocusReason);
		QTimer::singleShot(400, qApp, [popup, &shown]() {
			shown = popup->isVisible();
			if (shown)
			{
				QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
				QApplication::sendEvent(popup, &escape);
			}
		});
		QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier);
		QApplication::sendEvent(files, &press);
		QKeyEvent release(QEvent::KeyRelease, key, Qt::NoModifier);
		QApplication::sendEvent(files, &release);
		wait(700);
		check(shown && !popup->isVisible() && QApplication::activePopupWidget() == nullptr,
			  "меню открывается с клавиатуры и закрывается по Esc");
	}

	// окно «Экзамена» называет число компьютеров, которым уйдёт команда
	const auto examAsks = [page]() {
		auto action = command(page, QStringLiteral("LabExam"));
		return rejectDialog([action]() { action->trigger(); });
	};
	select(view, {4});
	check(examAsks().contains(QStringLiteral("ПК-04 · Кабинет 604")), "один ПК: команда идёт ему");
	select(view, {4, 5});
	check(examAsks().contains(QStringLiteral("Выбранные ПК: 2")), "несколько ПК: команда идёт выделенным");
	const auto mark = find<QCheckBox>(page, "selectAll");
	check(mark->checkState() == Qt::PartiallyChecked, "выделена часть — в отметке чёрточка");
	mark->click();
	wait(200);
	check(text("counter") == QStringLiteral("Выбрано 8 ПК") && mark->checkState() == Qt::Checked,
		  "отметка выделяет все показанные");
	mark->click();
	wait(200);
	check(view->selectedComputerControlInterfaces().isEmpty() && mark->checkState() == Qt::Unchecked,
		  "повторный щелчок по отметке снимает выделение");
	check(examAsks().contains(QStringLiteral("Все показанные ПК: 8")), "без выделения команда идёт всем показанным");

	search->setText(QStringLiteral("ПК-0"));
	search->setText(QStringLiteral("ПК-05"));
	wait(200);
	check(text("counter") == QStringLiteral("Все показанные: 1 ПК") && examAsks().contains(QStringLiteral("Все показанные ПК: 1")),
		  "после поиска команда идёт только видимым");
	find<QCheckBox>(page, "selectAll")->click();
	wait(200);
	check(text("counter") == QStringLiteral("Выбран 1 ПК") && master.selectedComputerControlInterfaces().size() == 1,
		  "отметка «все» после поиска берёт только видимые");
	view->clearSelection();
	search->setText(QStringLiteral("такого нет"));
	wait(200);
	check(text("counter") == QStringLiteral("Ничего не найдено") && anyGroup() == false && enabled("selectAll") == false &&
		  enabled("screenshot") == false && visible("noResults"), "пустой поиск: сообщение, команды выключены");
	click(page, "resetFilters");
	wait(200);
	check(search->text().isEmpty() && view->model()->rowCount() == 8, "«Сбросить» очищает поиск");

	select(view, {7, 8});
	check(command(page, QStringLiteral("Reboot"))->isEnabled() == false && command(page, QStringLiteral("ScreenLock"))->isEnabled() == false &&
		  command(page, QStringLiteral("PowerOn"))->isEnabled() && command(page, QStringLiteral("LabInstall"))->isEnabled() == false &&
		  command(page, QStringLiteral("LabExam"))->isEnabled() == false && enabled("lessonBlock") == false &&
		  enabled("roomCleanup") == false && enabled("controlPanel") &&
		  enabled("groupFiles") == false && enabled("groupSession") == false && enabled("groupPower"),
		  "ПК не в сети: доступно только то, что работает без соединения");

	VeyonCore::config().setConfirmUnsafeActions(true);
	select(view, {4});
	auto reboot = command(page, QStringLiteral("Reboot"));
	auto asked = rejectDialog([reboot]() { reboot->trigger(); }, [](QDialog* dialog) {
		const auto cancel = find<QPushButton>(dialog, "cancelConfirmation");
		const auto confirm = find<QPushButton>(dialog, "confirmAction");
		check(cancel->isDefault() && cancel->x() < confirm->x() &&
			  confirm->property("kind").toString() == QStringLiteral("destructive"),
			  "перезагрузка выделена как опасная, по умолчанию — отказ");
		dialog->grab().save(QApplication::arguments().at(4) + QStringLiteral("/w-reboot-confirm.png"));
	});
	std::printf("      подтверждение: %s\n", asked.toUtf8().constData());
	check(asked.isEmpty() == false, "перезагрузка спрашивает подтверждение, как в Veyon");
	VeyonCore::config().setConfirmUnsafeActions(false);

	for (const auto& feature : master.features())
	{
		if (feature.name() == QStringLiteral("ScreenLock"))
		{
			// иначе таймер Veyon снимает режим с «недоступного» ПК в любой момент
			connectPc(monitored(master, 4), true);
			monitored(master, 4)->setActiveFeatures({feature.uid()});
			select(view, {});
			select(view, {4});
			check(command(page, QStringLiteral("ScreenLock"))->text() == feature.displayNameActive(),
				  "на заблокированном ПК «Урок» предлагает разблокировать");
			check(find<QPushButton>(page, "groupLesson")->text().contains(QStringLiteral("●")), "активный режим отмечен на «Уроке»");
			check(command(page, QStringLiteral("MonitoringMode")) != nullptr, "«Мониторинг» появляется для выхода из режима");
			select(view, {});
			check(command(page, QStringLiteral("MonitoringMode")) != nullptr, "и без выделения, пока режим есть хоть на одном ПК");
			monitored(master, 4)->setActiveFeatures({});
			connectPc(monitored(master, 4), false);
		}
	}

	// все группы помещаются в карточку и в широком, и в узком окне
	const auto inside = [page]() {
		auto bar = find<QWidget>(page, "commandBar");
		return std::all_of(std::begin(Groups), std::end(Groups), [page, bar](const char* group) {
			auto item = find<QWidget>(page, group);
			return bar->rect().contains(QRect(item->mapTo(bar, QPoint()), item->size()));
		});
	};
	const auto rowsUsed = [page]() {
		const auto selection = find<QWidget>(page, "selectAll")->parentWidget();
		const auto lesson = find<QWidget>(page, "groupLesson");
		return lesson->y() > selection->geometry().center().y() ? 2 : 1;
	};
	select(view, {4});
	auto programs = find<QMenu>(page, "groupProgramsMenu");
	programs->popup(find<QWidget>(page, "groupPrograms")->mapToGlobal(QPoint(0, 40)));
	wait(300);
	programs->grab().save(QApplication::arguments().at(4) + QStringLiteral("/programs-menu.png"));
	programs->close();
	shot("computers-wide");
	std::printf("      строк команд в широком окне: %d\n", rowsUsed());
	check(inside(), "широкое окно: группы внутри карточки");
	window->resize(1280, 728);
	wait(500);
	std::printf("      узкое окно %dx%d, строк команд: %d\n", window->width(), window->height(), rowsUsed());
	check(inside() && rowsUsed() == 2 && window->height() == 728,
		  "узкое окно: весь ряд команд размещается под выбором компьютеров");
	shot("computers-narrow");
	window->resize(1586, 958);
	wait(300);

	click(page, "slideshowPanel");
	click(page, "spotlightPanel");
	click(page, "screenshotsPanel");
	shot("computers-panels");
	click(page, "slideshowPanel");
	click(page, "spotlightPanel");
	click(page, "screenshotsPanel");
	check(find<QPushButton>(page, "slideshowPanel")->isChecked() == false, "панели «Слайд-шоу», «Акцент», «Снимки» открываются и закрываются");
	select(view, {4});
}


#include "viewercheck.h"
#include "realcheck.h"
#include <QWidgetAction>
#include "collectcheck.h"
#include "boardscheck.h"
#include "castcheck.h"


// режим style: состояния оформления для сравнения «до/после» и разных масштабов (QT_SCALE_FACTOR)
static int checkStyle(VeyonMaster& master, MainWindow* window, const QString& shots)
{
	const auto save = [&shots](QWidget* widget, const QString& name) {
		widget->grab().save(shots + QLatin1Char('/') + name + QStringLiteral(".png"));
	};
	auto shell = window->shell();
	shell->showSection(MasterShell::ComputersSection);
	auto page = shell->computers();
	auto data = window->findChild<ComputerMonitoringWidget*>();
	auto view = page->findChild<ComputerMonitoringWidget*>();
	view = view ? view : data;
	auto room = find<QComboBox>(page, "computersRoom");
	room->setCurrentIndex(0);
	Q_EMIT room->activated(0);
	wait(800);
	const auto computers = master.computerControlListModel().computerControlInterfaces();
	for (const auto& computer : computers)
	{
		connectPc(computer, computer->computer().networkObjectUid() != fixedUid(7) &&
							computer->computer().networkObjectUid() != fixedUid(8));
	}

	auto automatic = window->findChild<QToolButton*>(QStringLiteral("autoAdjustComputerIconSizeButton"));
	automatic->setChecked(true);
	wait(1500);
	if (window->width() <= 1360)
	{
		const auto lesson = find<QPushButton>(page, "groupLesson");
		const auto tools = find<QPushButton>(page, "groupTools");
		check(find<QWidget>(shell, "sidebar")->width() == (shell->width() < 1180 ? 74 : 224) &&
			  (window->width() < 1200 ? tools->isVisibleTo(page) && page->rect().contains(tools->mapTo(page, tools->rect().center()))
									 : lesson->geometry().center().y() == tools->geometry().center().y()),
			  "в узком окне панель компактная, группы команд доступны");
	}
	save(window, QStringLiteral("computers-class"));
	std::printf("      миниатюра, весь класс: %dx%d\n", view->iconSize().width(), view->iconSize().height());
	check(view->iconSize().width() <= 320, "авторазмер всего класса не больше 320");
	auto search = find<QLineEdit>(page, "computersSearch");
	search->setText(QStringLiteral("ПК-04"));
	wait(1500);
	select(view, {4});
	wait(600);
	save(window, QStringLiteral("computers-one"));
	const auto one = view->iconSize();
	std::printf("      миниатюра, один ПК: %dx%d\n", one.width(), one.height());
	check(one.width() <= 320, "авторазмер одного ПК не больше 320");
	check(std::abs(one.width() * 9 - one.height() * 16) <= 16, "пропорции миниатюры 16:9 сохранены");
	search->clear();
	automatic->setChecked(false);
	view->setComputerScreenSize(420);
	wait(800);
	check(view->iconSize().width() == 420, "вручную можно задать больше 320");
	view->setComputerScreenSize(180);
	wait(800);

	// раскрытый список кабинетов
	room->showPopup();
	wait(500);
	const auto fieldImage = room->grab();
	const auto listImage = room->view()->window()->grab();
	const auto gap = qRound(4 * fieldImage.devicePixelRatio());
	QPixmap roomPopup(std::max(fieldImage.width(), listImage.width()), fieldImage.height() + gap + listImage.height());
	roomPopup.fill(MapTheme::Background);
	roomPopup.setDevicePixelRatio(fieldImage.devicePixelRatio());
	{
		QPainter painter(&roomPopup);
		painter.drawPixmap(QPoint(0, 0), fieldImage);
		painter.drawPixmap(QPointF(0, (fieldImage.height() + gap) / fieldImage.devicePixelRatio()), listImage);
	}
	roomPopup.save(shots + QStringLiteral("/list-rooms.png"));
	// стрелки и Enter выбирают, как в любом списке
	QKeyEvent down(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier);
	QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
	QApplication::sendEvent(room->view(), &down);
	QApplication::sendEvent(room->view(), &enter);
	wait(500);
	check(room->currentIndex() == 1, "список: стрелка вниз и Enter выбирают кабинет");
	room->setCurrentIndex(0);
	Q_EMIT room->activated(0);
	wait(800);
	for (const auto& computer : master.computerControlListModel().computerControlInterfaces())
	{
		connectPc(computer, computer->computer().networkObjectUid() != fixedUid(7) &&
							computer->computer().networkObjectUid() != fixedUid(8));
	}
	room->showPopup();
	wait(300);
	const auto row = room->view()->visualRect(room->model()->index(0, 0)).height();
	std::printf("      строка списка: %d\n", row);
	check(row >= 34, "строки списка около 36 px");
	QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
	QApplication::sendEvent(room->view(), &escape);
	wait(200);
	check(room->view()->isVisible() == false, "Esc закрывает список");

	const auto menu = [&](const char* name, const QString& shot) {
		auto button = find<QPushButton>(page, name);
		QTimer::singleShot(500, qApp, [button, &save, shot]() {
			auto popup = button->menu();
			for (auto action : popup->actions())
			{
				if (action->isEnabled() && !action->isSeparator() && !qobject_cast<QWidgetAction*>(action))
				{
					popup->setActiveAction(action);
					break;
				}
			}
			save(popup, shot);
			const auto anchor = button->mapToGlobal(QPoint(0, button->height()));
			const auto screen = popup->screen()->availableGeometry();
			const auto deltaBelow = std::abs(popup->y() - anchor.y());
			const auto deltaAbove = std::abs(popup->geometry().bottom() + 1 - button->mapToGlobal(QPoint()).y());
			check(screen.contains(popup->geometry()) && std::min(deltaBelow, deltaAbove) <= 2,
				  "меню у своей кнопки и целиком на экране");
			QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
			QApplication::sendEvent(popup, &escape);
		});
		button->showMenu();
		wait(200);
	};
	// окно у левого верхнего угла настоящего экрана, чтобы меню было куда открыться
	window->move(0, 0);
	wait(200);
	menu("groupLesson", QStringLiteral("menu-lesson"));
	menu("groupFiles", QStringLiteral("menu-files"));
	menu("groupPrograms", QStringLiteral("menu-programs"));
	menu("groupPower", QStringLiteral("menu-power"));
	menu("groupSession", QStringLiteral("menu-session"));
	menu("groupTools", QStringLiteral("menu-tools"));
	menu("computersFilters", QStringLiteral("menu-filters"));
	automatic->setChecked(true);
	menu("thumbnailSize", QStringLiteral("menu-size"));
	automatic->setChecked(false);

	// длинное меню не вылезает за экран, а прокручивается
	QMenu longMenu(window);
	for (int i = 0; i < 80; ++i)
	{
		longMenu.addAction(QString::number(i));
	}
	longMenu.popup(window->mapToGlobal(QPoint(300, 300)));
	wait(300);
	const auto area = longMenu.screen()->availableGeometry();
	std::printf("      длинное меню %d,%d %dx%d, экран %dx%d\n", longMenu.x(), longMenu.y(), longMenu.width(),
				longMenu.height(), area.width(), area.height());
	// меню поверх панели задач, поэтому граница — весь экран
	check(longMenu.screen()->geometry().contains(longMenu.geometry()) && longMenu.height() <= 440 &&
		  longMenu.width() < 300, "длинное меню в один столбец и целиком на экране");
	longMenu.close();

	select(view, {4});
	const auto dialog = [&](const char* action, const QString& shot) {
		inDialog(command(page, QLatin1String(action)), [&save, shot](QDialog* dialog) { save(dialog, shot); });
	};
	inDialog(command(page, QStringLiteral("LabExam")), [&save](QDialog* dialog) {
		save(dialog, QStringLiteral("dialog-exam-empty"));
		const auto cancel = find<QPushButton>(dialog, "cancelCommand");
		const auto action = find<QPushButton>(dialog, "runCommand");
		const auto fill = [](QPushButton* button) {
			const auto image = button->grab().toImage();
			return image.pixelColor(8, image.height() / 2);
		};
		const auto enabled = action->isEnabled();
		action->setEnabled(true);
		check(action->palette().color(QPalette::Active, QPalette::ButtonText) == MapTheme::Surface &&
			  fill(action) == MapTheme::ActionFill, "главное действие экзамена оранжевое с белой подписью");
		check(fill(cancel) == MapTheme::Neutral, "отмена светло-серая");
		action->setEnabled(false);
		check(fill(action) == MapTheme::ActionDisabled, "недоступное действие серое");
		action->setEnabled(enabled);
		auto field = find<QLineEdit>(dialog, "commandValue");
		check(dialog->focusWidget() == field, "фокус сразу в поле, а не на кнопке действия");
		QKeyEvent tab(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier);
		QStringList order;
		for (int i = 0; i < 12 && dialog->focusWidget(); ++i)
		{
			QApplication::sendEvent(dialog->focusWidget(), &tab);
			order.append(dialog->focusWidget()->objectName());
		}
		check(order.indexOf(QStringLiteral("cancelCommand")) >= 0 &&
			  order.indexOf(QStringLiteral("runCommand")) == order.indexOf(QStringLiteral("cancelCommand")) + 1 &&
			  order.value(order.indexOf(QStringLiteral("runCommand")) + 1) == QStringLiteral("commandValue"),
			  "Tab: поля и списки, «Отмена», действие и снова поле");
	});
	for (int i = 1; i <= 5; ++i)
	{
		CommandHistory::add(*master.userConfigurationObject(), QStringLiteral("ExamSites"),
							QStringLiteral("https://exam.example.com/courses/informatics/group-%1/final-test-with-a-long-address").arg(i));
	}
	dialog("LabExam", QStringLiteral("dialog-exam-history"));
	dialog("OpenWebsite", QStringLiteral("dialog-website"));
	dialog("StartApp", QStringLiteral("dialog-app"));
	dialog("TextMessage", QStringLiteral("dialog-message"));
	dialog("DistributeFiles", QStringLiteral("dialog-distribute"));
	dialog("FileCollect", QStringLiteral("dialog-collect"));
	rejectDialog([window]() {
		MapTheme::confirmDestructive(window, QStringLiteral("Выключить компьютеры"),
									QStringLiteral("Действительно хотите выключить выбранные компьютеры?"),
									QStringLiteral("Выключить"));
	}, [&save](QDialog* box) { save(box, QStringLiteral("confirmation")); });
	view->clearSelection();

	shell->showSection(MasterShell::SettingsSection);
	wait(600);
	save(window, QStringLiteral("settings"));
	shell->showSection(MasterShell::MapSection);
	shell->map()->showRoom(fixedUid(604), fixedUid(4));
	wait(1200);
	save(window, QStringLiteral("room"));
	shell->map()->showOverview();
	wait(600);
	save(window, QStringLiteral("map"));

	check(window->minimumSizeHint().width() <= 1280 && window->minimumSizeHint().height() <= 680,
		  "окно можно уменьшить до 1280x680");

	// появление раздела: идёт, само снимается, а без анимаций не начинается
	auto pages = qobject_cast<QStackedWidget*>(shell->computers()->parentWidget());
	if (MapTheme::motion())
	{
		shell->showSection(MasterShell::SettingsSection);
		auto settingsPage = pages->currentWidget();
		check(settingsPage->graphicsEffect() != nullptr, "раздел появляется с анимацией");
		wait(900);
		check(settingsPage->graphicsEffect() == nullptr && settingsPage->pos() == QPoint(0, 0),
			  "после анимации эффект снят, раздел на месте");
	}
	qApp->setProperty("noMotion", true);
	shell->showSection(MasterShell::ComputersSection);
	check(pages->currentWidget()->graphicsEffect() == nullptr, "без анимаций раздел показывается сразу");
	std::printf("ошибок: %d\n", failures);
	return failures ? 1 : 0;
}


// «Файлы ПК»: запрос и ответ проходят ту же упаковку и те же проверки Veyon, что и по сети
static int checkFiles(const QString& work, const QString& shots)
{
	MapTheme::apply();
	const auto pc = work + QStringLiteral("/pc");
	const auto mine = work + QStringLiteral("/mine");
	const auto back = work + QStringLiteral("/back");
	for (const auto& folder : {pc, mine + QStringLiteral("/Задания/вложенная"), back})
	{
		QDir().mkpath(folder);
	}
	const auto write = [](const QString& path, const QByteArray& data) {
		QFile file(path);
		return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
	};
	const auto read = [](const QString& path) {
		QFile file(path);
		return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("нет файла");
	};
	QByteArray big(700 * 1024, 0);
	for (auto& byte : big)
	{
		byte = char(QRandomGenerator::global()->bounded(256));
	}
	const QStringList files{QStringLiteral("Задания/урок 1.txt"), QStringLiteral("Задания/большой.bin"),
							QStringLiteral("Задания/пустой.txt"), QStringLiteral("Задания/вложенная/ответ.txt")};
	write(mine + QLatin1Char('/') + files.at(0), "text");
	write(mine + QLatin1Char('/') + files.at(1), big);
	write(mine + QLatin1Char('/') + files.at(2), {});
	write(mine + QLatin1Char('/') + files.at(3), "answer");

	// пересылка: сообщение пишется и читается так же, как между программами
	bool transported = true;
	const auto carry = [&transported](const QVariantMap& values) {
		QByteArray data;
		QByteArray chunk;
		FileOps::pack(values, data, chunk);
		QBuffer buffer;
		buffer.open(QIODevice::ReadWrite);
		FeatureMessage sent{QUuid::createUuid(), FeatureMessage::Command::Default};
		sent.addArgument(1, data).addArgument(2, chunk);
		sent.sendPlain(&buffer);
		buffer.seek(0);
		FeatureMessage received;
		if (received.isReadyForReceive(&buffer) == false || received.receive(&buffer) == false)
		{
			transported = false;
		}
		return FileOps::unpack(received.argument(1).toByteArray(), received.argument(2).toByteArray());
	};

	FileBrowserDialog dialog(QStringLiteral("604-pk-1"), nullptr);
	dialog.setAttribute(Qt::WA_DontShowOnScreen);
	int pending = 0;
	bool silent = false;
	QObject::connect(&dialog, &FileBrowserDialog::request, &dialog, [&](const QVariantMap& values) {
		if (silent)
		{
			return;
		}
		++pending;
		const auto request = carry(values);
		QTimer::singleShot(0, &dialog, [&, request]() {
			--pending;
			dialog.received(carry(FileOps::handle(request)));
		});
	});
	const auto settle = [&]() {
		QElapsedTimer timer;
		timer.start();
		do
		{
			QApplication::processEvents(QEventLoop::AllEvents, 50);
		} while ((pending || dialog.isBusy()) && timer.elapsed() < 30000);
	};
	const auto table = dialog.findChild<QTableWidget*>(QStringLiteral("fileTable"));
	const auto status = dialog.findChild<QLabel*>(QStringLiteral("fileStatus"));
	dialog.show();
	dialog.start();
	settle();
	check(dialog.findChild<QListWidget*>(QStringLiteral("filePlaces"))->count() > 0, "слева есть папки и диски");

	dialog.open(pc);
	settle();
	check(dialog.currentPath() == pc && table->rowCount() == 0, "открыта пустая папка «ученика»");

	dialog.upload({mine + QStringLiteral("/Задания")});
	settle();
	bool same = true;
	for (const auto& file : files)
	{
		same = same && read(pc + QLatin1Char('/') + file) == read(mine + QLatin1Char('/') + file);
	}
	check(same, "отправлена папка: вложенные, пустой и большой файлы совпадают");
	check(status->text().contains(QStringLiteral("отправлено файлов — 4")), "в строке состояния итог отправки");
	check(table->rowCount() == 1, "список обновился после отправки");

	// повторная отправка: сначала пропустить, потом заменить
	write(pc + QLatin1Char('/') + files.at(0), "student");
	dialog.confirmReplace = [](const QString&) { return false; };
	dialog.upload({mine + QStringLiteral("/Задания")});
	settle();
	check(read(pc + QLatin1Char('/') + files.at(0)) == "student", "без согласия файл ученика не заменяется");
	dialog.confirmReplace = [](const QString&) { return true; };
	dialog.upload({mine + QStringLiteral("/Задания")});
	settle();
	check(read(pc + QLatin1Char('/') + files.at(0)) == "text", "с согласия файл заменяется");

	table->selectAll();
	wait(100);
	dialog.downloadSelected(back);
	settle();
	same = true;
	for (const auto& file : files)
	{
		same = same && read(back + QLatin1Char('/') + file) == read(pc + QLatin1Char('/') + file);
	}
	check(same, "скачанная папка совпадает с папкой ученика");

	// больше 1024 записей: обычный список Veyon такое не передаёт
	QDir().mkpath(pc + QStringLiteral("/много"));
	for (int i = 0; i < 1500; ++i)
	{
		write(pc + QStringLiteral("/много/файл %1.txt").arg(i), "x");
	}
	dialog.open(pc + QStringLiteral("/много"));
	settle();
	check(table->rowCount() == 1500, "папка с 1500 файлами передаётся целиком");

	const auto refused = [&](const QString& op, const QString& path) {
		return FileOps::handle({{QStringLiteral("op"), op}, {QStringLiteral("path"), path},
								{QStringLiteral("data"), QByteArray("x")}, {QStringLiteral("last"), true}})
			.contains(QStringLiteral("error"));
	};
	check(refused(QStringLiteral("write"), pc + QStringLiteral("/CON.txt")) &&
		  refused(QStringLiteral("write"), pc + QStringLiteral("/точка.")) &&
		  refused(QStringLiteral("write"), QStringLiteral("относительный.txt")) &&
		  refused(QStringLiteral("format"), pc + QLatin1Char('/') + files.at(0)) &&
		  refused(QStringLiteral("read"), pc + QStringLiteral("/нет такого")) &&
		  QFileInfo::exists(pc + QLatin1Char('/') + files.at(0)),
		  "плохие имена, чужие операции и пропавший файл отклоняются");

	// меню по правой кнопке и действия из него
	const auto work2 = pc + QStringLiteral("/действия");
	QDir().mkpath(work2 + QStringLiteral("/папка"));
	const auto ansi = QStringEncoder(QStringConverter::System)(QStringLiteral("Привет\r\nмир\r\n"));
	const QByteArray original = ansi;
	write(work2 + QStringLiteral("/заметка.txt"), original);
	dialog.open(work2);
	settle();
	const auto select = [&](const QString& name) {
		table->clearSelection();
		for (int row = 0; row < table->rowCount(); ++row)
		{
			if (table->item(row, 0)->text() == name)
			{
				table->selectRow(row);
				return row;
			}
		}
		return -1;
	};
	const auto menuOf = [&](int row, const QString& picture) {
		QStringList names;
		QTimer::singleShot(300, &dialog, [&]() {
			if (auto menu = qobject_cast<QMenu*>(QApplication::activePopupWidget()))
			{
				const auto actions = menu->actions();
				for (const auto action : actions)
				{
					if (action->isSeparator() == false)
					{
						names.append(action->text());
					}
				}
				menu->grab().save(picture);
				menu->close();
			}
		});
		const auto position = row < 0 ? QPoint(20, table->viewport()->height() - 10) :
										QPoint(20, table->rowViewportPosition(row) + 5);
		Q_EMIT table->customContextMenuRequested(position);
		return names;
	};
	const auto fileMenu = menuOf(select(QStringLiteral("заметка.txt")), shots + QStringLiteral("/menu-file.png"));
	check(fileMenu == QStringList({QStringLiteral("Открыть"), QStringLiteral("Редактировать"), QStringLiteral("Скачать к себе…"),
								   QStringLiteral("Вырезать"), QStringLiteral("Копировать"), QStringLiteral("Переименовать…"),
								   QStringLiteral("Удалить")}), "меню файла");
	const auto emptyMenu = menuOf(-1, shots + QStringLiteral("/menu-empty.png"));
	check(emptyMenu.contains(QStringLiteral("Создать")) && emptyMenu.contains(QStringLiteral("Вставить")), "меню пустого места");

	dialog.createFile(QStringLiteral("новый.txt"));
	settle();
	check(QFileInfo::exists(work2 + QStringLiteral("/новый.txt")), "создан текстовый документ");
	select(QStringLiteral("новый.txt"));
	dialog.renameSelected(QStringLiteral("задание.txt"));
	settle();
	check(QFileInfo::exists(work2 + QStringLiteral("/задание.txt")) &&
		  QFileInfo::exists(work2 + QStringLiteral("/новый.txt")) == false, "переименован");

	select(QStringLiteral("задание.txt"));
	dialog.copySelected(false);
	dialog.paste(work2);
	settle();
	check(QFileInfo::exists(work2 + QStringLiteral("/задание — копия.txt")), "вставка в ту же папку даёт копию");
	select(QStringLiteral("задание.txt"));
	dialog.copySelected(true);
	dialog.paste(work2 + QStringLiteral("/папка"));
	settle();
	check(QFileInfo::exists(work2 + QStringLiteral("/папка/задание.txt")) &&
		  QFileInfo::exists(work2 + QStringLiteral("/задание.txt")) == false, "вырезан и вставлен в папку");

	select(QStringLiteral("задание — копия.txt"));
	dialog.confirmDelete = [](const QString&) { return false; };
	dialog.removeSelected();
	settle();
	check(QFileInfo::exists(work2 + QStringLiteral("/задание — копия.txt")), "без согласия не удаляется");
	select(QStringLiteral("задание — копия.txt"));
	dialog.confirmDelete = [](const QString&) { return true; };
	dialog.removeSelected();
	settle();
	check(QFileInfo::exists(work2 + QStringLiteral("/задание — копия.txt")) == false, "с согласия уходит в корзину");
	check(refused(QStringLiteral("delete"), QDir::rootPath()) && refused(QStringLiteral("delete"), QDir::homePath()) &&
		  refused(QStringLiteral("delete"), QFileInfo(QDir::homePath()).path()),
		  "диск и папку профиля удалить нельзя");

	select(QStringLiteral("заметка.txt"));
	dialog.openSelected(true);
	settle();
	wait(500);
	const auto editor = dialog.findChild<QDialog*>(QStringLiteral("fileEditor"));
	check(editor != nullptr, "текстовый файл открылся в редакторе");
	if (editor)
	{
		const auto text = editor->findChild<QPlainTextEdit*>(QStringLiteral("fileEditorText"));
		check(text->toPlainText() == QStringLiteral("Привет\nмир\n"), "старая кодировка Windows читается");
		text->appendPlainText(QStringLiteral("ещё строка"));
		editor->findChild<QPushButton*>(QStringLiteral("fileEditorSave"))->click();
		settle();
		const QByteArray expected = QStringEncoder(QStringConverter::System)(QStringLiteral("Привет\r\nмир\r\n\r\nещё строка"));
		check(read(work2 + QStringLiteral("/заметка.txt")) == expected,
			  "изменения вернулись на «ПК ученика» в той же кодировке и с теми же переводами строк");
		editor->grab().save(shots + QStringLiteral("/editor.png"));
		editor->close();
	}
	dialog.open(work2);
	settle();
	dialog.grab().save(shots + QStringLiteral("/files-actions.png"));

	// отмена посреди большой отправки не оставляет кусков
	write(mine + QStringLiteral("/отмена.bin"), big);
	dialog.open(pc);
	settle();
	dialog.upload({mine + QStringLiteral("/отмена.bin")});
	QApplication::processEvents();
	dialog.findChild<QPushButton*>(QStringLiteral("fileCancel"))->click();
	settle();
	wait(200);
	check(QFileInfo::exists(pc + QStringLiteral("/отмена.bin")) == false &&
		  QDir(pc).entryList({QStringLiteral("*.veyon-part")}, QDir::Files).isEmpty(),
		  "отмена передачи убирает недописанный файл");
	check(transported, "все сообщения проходят проверки Veyon при приёме");

	dialog.open(pc + QStringLiteral("/Задания"));
	settle();
	dialog.grab().save(shots + QStringLiteral("/files.png"));
	silent = true;
	dialog.open(pc);
	wait(31000);
	check(status->text().contains(QStringLiteral("не отвечает")), "молчащий компьютер: понятное сообщение");
	std::printf("ошибок: %d\n", failures);
	return failures ? 1 : 0;
}


// настоящий обмен: Master — служба Veyon этого же ПК — рабочий процесс вошедшего пользователя
static int showLive(VeyonMaster& master, MainWindow* window, const QString& work, bool hidden)
{
	window->setWindowTitle(QStringLiteral("Veyon Master — ТЕСТ: ПК-04 это ваш ноутбук"));
	window->shell()->showSection(MasterShell::ComputersSection);
	auto rooms = window->findChild<QComboBox*>(QStringLiteral("computersRoom"));
	rooms->setCurrentIndex(rooms->findData(fixedUid(604)));
	Q_EMIT rooms->activated(rooms->currentIndex());

	ComputerControlInterface::Pointer computer;
	QElapsedTimer timer;
	timer.start();
	while (timer.elapsed() < 30000)
	{
		wait(500);
		auto all = master.computerControlListModel().computerControlInterfaces();
		all += window->mapComputers();
		for (const auto& item : std::as_const(all))
		{
			if (item->computer().hostName().startsWith(QStringLiteral("127.0.0.1")))
			{
				computer = item;
			}
		}
		if (computer && computer->state() == ComputerControlInterface::State::Connected)
		{
			break;
		}
	}
	check(computer && computer->state() == ComputerControlInterface::State::Connected,
		  "Master соединился со службой Veyon этого ПК по ключу");
	if (computer.isNull() || computer->state() != ComputerControlInterface::State::Connected)
	{
		std::printf("      состояние соединения: %d\n", computer ? int(computer->state()) : -1);
		return 1;
	}

	const auto start = [&](const char* name) {
		for (const auto& feature : master.features())
		{
			if (feature.name() == QLatin1String(name))
			{
				VeyonCore::featureManager().startFeature(master, feature, {computer});
				return true;
			}
		}
		return false;
	};
	// список программ и блокировка по сети: служба этого ПК; закрывается только «Таблица символов»
	if (qEnvironmentVariableIsSet("VEYON_TEST_BLOCK"))
	{
		QObject* lab = nullptr;
		for (auto object : VeyonCore::pluginManager().pluginObjects())
		{
			if (object->inherits("LabPlugin"))
			{
				lab = object;
			}
		}
		check(lab != nullptr, "lab.dll загружен");
		if (lab == nullptr)
		{
			return 1;
		}
		QWidget receiver;
		ProgramPicker picker({computer}, &receiver);
		auto list = picker.findChild<QListWidget*>(QStringLiteral("programList"));
		QElapsedTimer limit;
		limit.start();
		while (list->count() == 0 && limit.elapsed() < 30000)
		{
			wait(300);
		}
		std::printf("      программ пришло по сети: %d\n", list->count());
		check(list->count() > 3, "служба прислала список установленных программ");

		const QSettings chrome(QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE\\Policies\\Google\\Chrome\\URLBlocklist"),
							   QSettings::NativeFormat);
		const auto value = [&chrome]() {
			QSettings fresh(chrome.fileName(), QSettings::NativeFormat);
			return fresh.value(QStringLiteral("1001")).toString();
		};
		check(value().isEmpty(), "до проверки блокировки нет");
		QProcess victim;
		victim.start(qEnvironmentVariable("SystemRoot") + QStringLiteral("/System32/charmap.exe"), QStringList{});
		check(victim.waitForStarted(), "запущена «Таблица символов»");
		const ComputerControlInterfaceList computers{computer};
		QMetaObject::invokeMethod(lab, "blockLesson", Q_ARG(ComputerControlInterfaceList, computers),
								  Q_ARG(QStringList, QStringList{QStringLiteral("blocktest.example.com")}),
								  Q_ARG(QStringList, QStringList{QStringLiteral("charmap.exe")}), Q_ARG(int, 5),
								  Q_ARG(bool, false));
		limit.restart();
		while ((value().isEmpty() || victim.state() != QProcess::NotRunning) && limit.elapsed() < 15000)
		{
			wait(300);
		}
		check(value() == QStringLiteral("blocktest.example.com"), "служба записала запрет сайта");
		check(victim.state() == QProcess::NotRunning, "служба закрыла запрещённую программу");
		victim.start(qEnvironmentVariable("SystemRoot") + QStringLiteral("/System32/charmap.exe"), QStringList{});
		victim.waitForStarted();
		check(victim.waitForFinished(8000), "запущенная заново тоже закрывается");

		QMetaObject::invokeMethod(lab, "unblockLesson", Q_ARG(ComputerControlInterfaceList, computers));
		limit.restart();
		while (value().isEmpty() == false && limit.elapsed() < 15000)
		{
			wait(300);
		}
		check(value().isEmpty(), "после снятия запрета сайта нет");
		victim.start(qEnvironmentVariable("SystemRoot") + QStringLiteral("/System32/charmap.exe"), QStringList{});
		victim.waitForStarted();
		check(victim.waitForFinished(5000) == false, "после снятия программа снова работает");
		victim.kill();
		victim.waitForFinished(5000);
		return failures == 0 ? 0 : 1;
	}

	// смена пароля по сети: только временной учётной записи, которую создаёт и удаляет сама проверка
	const auto password = qEnvironmentVariable("VEYON_TEST_PASSWORD");
	if (password.isEmpty() == false)
	{
		const auto account = QStringLiteral("veyontest-tmp");
		// журнал проверки — в своей папке, а не в настоящем журнале панели
		qputenv("APPDATA", work.toLocal8Bit());
		const auto since = QDateTime::currentDateTime().addSecs(-1).toString(Qt::ISODate);
		check(start("RemoteSettings"), "плагин «Панели управления» загружен");
		QWidget* panel = nullptr;
		for (auto widget : qApp->topLevelWidgets())
		{
			if (widget->objectName() == QStringLiteral("remoteSettings"))
			{
				panel = widget;
			}
		}
		if (panel == nullptr)
		{
			return 1;
		}
		panel->hide();
		panel->setAttribute(Qt::WA_DontShowOnScreen);
		panel->resize(1200, 820);
		panel->show();
		wait(1000);
		panel->grab().save(work + QStringLiteral("/panel-home.png"));
		const auto nav = panel->findChild<QListWidget*>(QStringLiteral("remoteSettingsNav"));
		for (int row = 0; row < nav->count(); ++row)
		{
			if (nav->item(row)->data(Qt::UserRole).toString() == QStringLiteral("accounts"))
			{
				nav->setCurrentRow(row);
			}
		}
		QElapsedTimer limit;
		limit.start();
		while (panel->findChild<QTableWidget*>(QStringLiteral("users")) == nullptr && limit.elapsed() < 120000)
		{
			wait(500);
		}
		check(panel->findChild<QTableWidget*>(QStringLiteral("users")) != nullptr, "список учётных записей пришёл по сети");
		wait(500);
		panel->grab().save(work + QStringLiteral("/panel-accounts.png"));
		QTimer::singleShot(1000, panel, [&]() {
			const auto box = panel->findChild<QDialog*>(QStringLiteral("passwordDialog"));
			check(box != nullptr, "открылось окно смены пароля");
			if (box == nullptr)
			{
				return;
			}
			box->findChild<QComboBox*>(QStringLiteral("passwordAccount"))->setEditText(account);
			box->findChild<QLineEdit*>(QStringLiteral("passwordNew"))->setText(password);
			box->findChild<QLineEdit*>(QStringLiteral("passwordRepeat"))->setText(password + QStringLiteral("x"));
			box->findChild<QPushButton*>(QStringLiteral("passwordApply"))->click();
			check(box->isVisible(), "несовпадающие пароли не принимаются");
			box->grab().save(work + QStringLiteral("/password.png"));
			box->findChild<QLineEdit*>(QStringLiteral("passwordRepeat"))->setText(password);
			box->findChild<QPushButton*>(QStringLiteral("passwordApply"))->click();
		});
		const auto open = panel->findChild<QPushButton*>(QStringLiteral("passwordOpen"));
		check(open != nullptr, "на странице учётных записей есть кнопка смены пароля");
		if (open)
		{
			open->click();
		}
		const auto journal = qEnvironmentVariable("APPDATA") + QStringLiteral("/Veyon/RemoteSettings/history.json");
		QJsonObject entry;
		limit.restart();
		while (entry.isEmpty() && limit.elapsed() < 180000)
		{
			wait(500);
			QFile file(journal);
			if (file.open(QIODevice::ReadOnly))
			{
				const auto all = QJsonDocument::fromJson(file.readAll()).array();
				for (const auto& value : all)
				{
					if (value.toObject().value(QStringLiteral("id")).toString() == QStringLiteral("accounts.password") &&
						value.toObject().value(QStringLiteral("time")).toString() >= since)
					{
						entry = value.toObject();
					}
				}
			}
		}
		check(entry.value(QStringLiteral("ok")).toBool(), "служба сменила пароль");
		std::printf("      %s %s\n", entry.value(QStringLiteral("title")).toString().toUtf8().constData(),
					entry.value(QStringLiteral("message")).toString().toUtf8().constData());
		QFile file(journal);
		check(file.open(QIODevice::ReadOnly) && file.readAll().contains(password.toUtf8()) == false,
			  "пароля нет в журнале");
		std::printf("ошибок: %d\n", failures);
		return failures ? 1 : 0;
	}

	check(start("FileBrowser"), "плагин «Файлы ПК» загружен");
	QWidget* found = nullptr;
	for (auto widget : qApp->topLevelWidgets())
	{
		if (widget->objectName() == QStringLiteral("fileBrowser"))
		{
			found = widget;
		}
	}
	if (found)
	{
		auto browser = static_cast<FileBrowserDialog*>(found);
		const auto places = browser->findChild<QListWidget*>(QStringLiteral("filePlaces"));
		const auto status = browser->findChild<QLabel*>(QStringLiteral("fileStatus"));
		const auto table = browser->findChild<QTableWidget*>(QStringLiteral("fileTable"));
		const auto until = [](const std::function<bool()>& done) {
			QElapsedTimer limit;
			limit.start();
			while (done() == false && limit.elapsed() < 30000)
			{
				wait(100);
			}
			return done();
		};
		check(until([&]() { return places->count() > 0 && browser->currentPath().isEmpty() == false; }),
			  "список папок пришёл по сети");

		const auto pc = work + QStringLiteral("/pc");
		const auto mine = work + QStringLiteral("/mine");
		const auto back = work + QStringLiteral("/back");
		for (const auto& folder : {pc, mine + QStringLiteral("/Задания"), back})
		{
			QDir().mkpath(folder);
		}
		QByteArray big(900 * 1024, 0);
		for (auto& byte : big)
		{
			byte = char(QRandomGenerator::global()->bounded(256));
		}
		const auto read = [](const QString& path) {
			QFile file(path);
			return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("нет файла");
		};
		QFile source(mine + QStringLiteral("/Задания/большой.bin"));
		source.open(QIODevice::WriteOnly);
		source.write(big);
		source.close();

		browser->open(pc);
		check(until([&]() { return browser->currentPath() == pc; }), "открыта тестовая папка «ученика»");
		browser->upload({mine + QStringLiteral("/Задания")});
		check(until([&]() { return browser->isBusy() == false && table->rowCount() == 1; }) &&
			  read(pc + QStringLiteral("/Задания/большой.bin")) == big, "файл 900 КБ отправлен по сети без искажений");
		table->selectAll();
		browser->downloadSelected(back);
		check(until([&]() { return browser->isBusy() == false; }) &&
			  read(back + QStringLiteral("/Задания/большой.bin")) == big, "он же скачан обратно без искажений");
		std::printf("      строка состояния: %s\n", status->text().section(QLatin1Char(' '), 0, 4).toUtf8().constData());
		browser->open(places->item(0)->data(Qt::UserRole).toString());
	}
	check(start("RemoteSettings"), "плагин «Панели управления» загружен");
	if (hidden)
	{
		QWidget* panel = nullptr;
		for (auto widget : qApp->topLevelWidgets())
		{
			if (widget->objectName() == QStringLiteral("remoteSettings"))
			{
				panel = widget;
			}
			if (widget->objectName() == QStringLiteral("remoteSettings") ||
				widget->objectName() == QStringLiteral("fileBrowser"))
			{
				widget->hide();
				widget->setAttribute(Qt::WA_DontShowOnScreen);
				widget->show();
			}
		}
		check(panel != nullptr, "окно панели открыто");
		if (panel)
		{
			const auto nav = panel->findChild<QListWidget*>(QStringLiteral("remoteSettingsNav"));
			for (int row = 0; row < nav->count(); ++row)
			{
				if (nav->item(row)->data(Qt::UserRole).toString() == QStringLiteral("defaults"))
				{
					nav->setCurrentRow(row);
				}
			}
			QElapsedTimer limit;
			limit.start();
			while (panel->findChild<QComboBox*>(QStringLiteral("def.browser")) == nullptr && limit.elapsed() < 170000)
			{
				wait(500);
			}
			check(panel->findChild<QComboBox*>(QStringLiteral("def.browser")) != nullptr,
				  "настройки прочитаны службой и пришли в панель");
			std::printf("      секунд: %d\n", int(limit.elapsed() / 1000));
			// остальные разделы читаются в фоне, пока открыт этот
			const auto summary = panel->findChild<QLabel*>(QStringLiteral("panelSummary"));
			while (summary && summary->text().contains(QStringLiteral("собираются")) && limit.elapsed() < 400000)
			{
				wait(1000);
			}
			check(summary && summary->text().contains(QStringLiteral("собираются")) == false,
				  "все разделы собраны в фоне");
			std::printf("      всего секунд: %d\n", int(limit.elapsed() / 1000));
			const auto silent = panel->findChildren<QLabel*>();
			check(std::none_of(silent.cbegin(), silent.cend(), [](const QLabel* item) {
					  return item->text().contains(QStringLiteral("нет ответа"));
				  }),
				  "ни один раздел не остался без ответа");
			panel->grab().save(work + QStringLiteral("/panel.png"));
		}
		std::printf("ошибок: %d\n", failures);
		return failures ? 1 : 0;
	}
	std::printf("ошибок: %d\n", failures);
	std::fflush(stdout);
	return qApp->exec();
}


// «Панель управления»: вместо ученических ПК — заранее полученные ответы agent.ps1, чтобы увидеть вид окна
static int checkPanel(VeyonMaster& master, const QString& answers, const QString& shots)
{
	Feature panelFeature;
	for (const auto& feature : master.features())
	{
		if (feature.name() == QStringLiteral("RemoteSettings"))
		{
			panelFeature = feature;
		}
	}
	check(panelFeature.isValid(), "плагин «Панели управления» загружен");
	ComputerControlInterfaceList computers;
	for (const auto& computer : master.computerControlListModel().computerControlInterfaces().mid(0, 3))
	{
		computers.append(computer);
	}
	check(computers.isEmpty() == false, "есть тестовые компьютеры");
	if (panelFeature.isValid() == false || computers.isEmpty())
	{
		return 1;
	}
	// журнал проверки — не в настоящем журнале панели
	qputenv("APPDATA", (shots + QStringLiteral("/appdata")).toLocal8Bit());
	QDir(shots + QStringLiteral("/appdata")).removeRecursively();
	VeyonCore::featureManager().startFeature(master, panelFeature, computers);

	QWidget* dialog = nullptr;
	for (auto widget : qApp->topLevelWidgets())
	{
		if (widget->objectName() == QStringLiteral("remoteSettings"))
		{
			dialog = widget;
		}
	}
	QObject* manager = nullptr;
	for (auto object : VeyonCore::pluginManager().pluginObjects())
	{
		for (auto child : object->children())
		{
			if (child->inherits("RemoteSettingsManager"))
			{
				manager = child;
			}
		}
	}
	check(dialog && manager, "окно панели открыто");
	if (dialog == nullptr || manager == nullptr)
	{
		return 1;
	}
	// окно на экране пользователю не показывается
	dialog->hide();
	dialog->setAttribute(Qt::WA_DontShowOnScreen);
	dialog->show();
	auto nav = dialog->findChild<QListWidget*>(QStringLiteral("remoteSettingsNav"));
	// технические разделы лежат под группой «Администратор»: раскрываем её щелчком по заголовку
	const auto adminRoot = [nav]() -> QListWidgetItem* {
		for (int row = 0; row < nav->count(); ++row)
		{
			if (nav->item(row)->data(Qt::UserRole).toString() == QStringLiteral("group:admin"))
			{
				return nav->item(row);
			}
		}
		return nullptr;
	}();
	check(adminRoot != nullptr, "в меню есть пункт «Администратор»");
	if (adminRoot)
	{
		// разделы администратора - вкладки внутри пункта
		nav->setCurrentItem(adminRoot);
		wait(400);
		int adminTabs = 0;
		for (const auto id : {"accounts", "security", "updates", "storage", "services"})
		{
			adminTabs += dialog->findChild<QPushButton*>(QStringLiteral("adminTab.%1").arg(QLatin1String(id))) ? 1 : 0;
		}
		check(adminTabs == 5, "«Администратор»: пять вкладок (учётные записи, безопасность, обновления, хранилище, службы)");
		dialog->grab().save(shots + QStringLiteral("/panel-admin-open.png"));
		nav->setCurrentRow(0);
		wait(200);
	}
	for (int row = 0; row < nav->count(); ++row)
	{
		const auto category = nav->item(row)->data(Qt::UserRole).toString();
		QFile file(answers + QLatin1Char('/') + category + QStringLiteral(".json"));
		if (file.open(QIODevice::ReadOnly) == false)
		{
			continue;
		}
		const auto answer = QJsonDocument::fromJson(file.readAll()).object();
		nav->setCurrentRow(row);
		wait(400);
		const auto settings = answer.value(QStringLiteral("settings")).toArray();
		// у «Программ» первая вкладка — таблица, настройки на другой вкладке и проверяются ниже
		if (category != QStringLiteral("home") && category != QStringLiteral("programs") && settings.isEmpty() == false)
		{
			check(dialog->findChild<QLabel*>(settings.first().toObject().value(QStringLiteral("id")).toString() +
											 QStringLiteral(".waiting")) != nullptr,
				  QStringLiteral("%1: функции показаны до ответа компьютеров").arg(category).toUtf8().constData());
			dialog->grab().save(shots + QStringLiteral("/waiting-") + category + QStringLiteral(".png"));
			QFile known(QStringLiteral(":/remotesettings/catalog.json"));
			known.open(QIODevice::ReadOnly);
			QStringList ids;
			const auto list = QJsonDocument::fromJson(known.readAll()).object().value(QStringLiteral("settings")).toArray();
			for (const auto& value : list)
			{
				ids.append(value.toObject().value(QStringLiteral("id")).toString());
			}
			QStringList missing;
			for (const auto& value : settings)
			{
				const auto id = value.toObject().value(QStringLiteral("id")).toString();
				if (ids.contains(id) == false)
				{
					missing.append(id);
				}
			}
			check(missing.isEmpty(), QStringLiteral("%1: в списке функций не хватает %2 (lab/panel/catalog.ps1)")
										 .arg(category, missing.join(QLatin1Char(','))).toUtf8().constData());
		}
		for (const auto& computer : computers)
		{
			QMetaObject::invokeMethod(manager, "queried", Q_ARG(QString, computer->computer().hostName()),
									  Q_ARG(QString, category), Q_ARG(QString, QString()), Q_ARG(QJsonObject, answer));
		}
		wait(600);
		dialog->grab().save(shots + QStringLiteral("/panel-") + category + QStringLiteral(".png"));
		// «Электропитание»: один ПК отвечает другим значением, остальные одинаково
		if (category == QStringLiteral("power") && computers.size() > 1)
		{
			const auto sameBadge = dialog->findChild<QPushButton*>(QStringLiteral("power.monitor.ac.state"));
			check(sameBadge && sameBadge->text().startsWith(QStringLiteral("Одинаково")), "у одинаковых значений плашка «Одинаково»");
			auto changed = answer;
			auto list = changed.value(QStringLiteral("settings")).toArray();
			for (int i = 0; i < list.size(); ++i)
			{
				auto setting = list.at(i).toObject();
				if (setting.value(QStringLiteral("id")).toString() == QStringLiteral("power.monitor.ac"))
				{
					setting.insert(QStringLiteral("value"), 15);
					list.replace(i, setting);
				}
			}
			changed.insert(QStringLiteral("settings"), list);
			QMetaObject::invokeMethod(manager, "queried", Q_ARG(QString, computers.first()->computer().hostName()),
									  Q_ARG(QString, category), Q_ARG(QString, QString()), Q_ARG(QJsonObject, changed));
			wait(600);
			const auto mixedBadge = dialog->findChild<QPushButton*>(QStringLiteral("power.monitor.ac.state"));
			check(mixedBadge && mixedBadge->text() == QStringLiteral("Разные: 1 ПК"), "у разных значений плашка «Разные: 1 ПК»");
			const auto edit = dialog->findChild<QLineEdit*>(QStringLiteral("power.monitor.ac.edit"));
			check(edit && edit->text().isEmpty(), "при разных значениях поле пустое: ни одно не подставлено");
			dialog->grab().save(shots + QStringLiteral("/panel-power-mixed.png"));
			// вернуть одинаковые ответы для следующих проверок
			QMetaObject::invokeMethod(manager, "queried", Q_ARG(QString, computers.first()->computer().hostName()),
									  Q_ARG(QString, category), Q_ARG(QString, QString()), Q_ARG(QJsonObject, answer));
			wait(300);
		}
		// выбранное другое значение: внизу появляется полоса с «Применить»
		// «Типы файлов» — вторая вкладка раздела «По умолчанию»
		if (const auto typesTab = dialog->findChild<QWidget*>(QStringLiteral("def.browser")) ? dialog->findChild<QPushButton*>(QStringLiteral("panelTab.1")) : nullptr)
		{
			typesTab->click();
			wait(400);
		}
		if (const auto combo = dialog->findChild<QComboBox*>(QStringLiteral("def.txt")); combo && combo->count() > 1)
		{
			const auto bar = dialog->findChild<QFrame*>(QStringLiteral("panelBar"));
			const auto apply = dialog->findChild<QPushButton*>(QStringLiteral("panelApply"));
			check(bar && bar->isVisible() && apply && apply->isEnabled() == false, "без изменений «Применить» недоступно");
			const auto other = combo->currentIndex() == 0 ? 1 : 0;
			combo->setCurrentIndex(other);
			Q_EMIT combo->activated(other);
			wait(300);
			check(bar && apply && apply->isEnabled(), "после выбора другой программы «Применить» доступно");
			dialog->grab().save(shots + QStringLiteral("/panel-change.png"));
			// «Применить» при ПК без связи: окно подтверждения называет пропущенных, на ПК ничего не уходит
			bool confirmSeen = false;
			bool skippedListed = false;
			QTimer::singleShot(600, dialog, [&]() {
				const auto box = qobject_cast<QMessageBox*>(qApp->activeModalWidget());
				if (box && box->objectName() == QStringLiteral("panelConfirm"))
				{
					confirmSeen = true;
					skippedListed = box->informativeText().contains(QStringLiteral("Нет связи, будут пропущены (%1)").arg(computers.size()));
					box->findChild<QPushButton*>(QStringLiteral("panelConfirmApply"))->click();
				}
				// затем: «Нечего применять» — закрыть
				QTimer::singleShot(500, dialog, []() {
					if (const auto info = qobject_cast<QMessageBox*>(qApp->activeModalWidget()))
					{
						info->accept();
					}
				});
			});
			apply->click();
			wait(1600);
			check(confirmSeen && skippedListed, "подтверждение перечисляет компьютеры без связи, которые будут пропущены");
			QFile history(qEnvironmentVariable("APPDATA") + QStringLiteral("/Veyon/RemoteSettings/history.json"));
			history.open(QIODevice::ReadOnly);
			check(history.readAll().contains(QStringLiteral("пропущен: нет связи").toUtf8()), "пропущенные записаны в журнал");
		}
	}
	// выбор компьютеров: сетка с галочками, «Только онлайн», «Снять выбор», ПК преподавателя не показан
	{
		qApp->setProperty("panelOffscreen", true);
		const auto chip = dialog->findChild<QPushButton*>(QStringLiteral("panelTargets"));
		check(chip != nullptr, "есть кнопка выбора компьютеров");
		QTimer::singleShot(900, dialog, [&]() {
			const auto chooser = qApp->activeModalWidget();
			check(chooser && chooser->objectName() == QStringLiteral("panelChooser"), "открылось окно выбора компьютеров");
			if (chooser == nullptr)
			{
				return;
			}
			const auto boxes = chooser->findChildren<QCheckBox*>();
			check(boxes.size() >= computers.size(), "для каждого компьютера есть галочка");
			chooser->grab().save(shots + QStringLiteral("/chooser.png"));
			const auto accept = chooser->findChild<QPushButton*>(QStringLiteral("panelChooserAccept"));
			check(accept && accept->text().contains(QStringLiteral("Выбрать")), "кнопка подтверждения показывает число ПК");
			for (const auto button : chooser->findChildren<QPushButton*>())
			{
				if (button->text() == QStringLiteral("Снять выбор"))
				{
					button->click();
				}
			}
			wait(200);
			check(accept && accept->isEnabled() == false, "без отметок выбрать нельзя");
			chooser->grab().save(shots + QStringLiteral("/chooser-empty.png"));
			static_cast<QDialog*>(chooser)->reject();
		});
		chip->click();
		wait(300);
	}

	// раздел: пункт меню; разделы администратора - вкладки внутри пункта «Администратор»
	const auto open = [nav, dialog](const char* category) {
		bool found = false;
		for (int row = 0; row < nav->count(); ++row)
		{
			if (nav->item(row)->data(Qt::UserRole).toString() == QLatin1String(category))
			{
				nav->setCurrentRow(row);
				found = true;
			}
		}
		if (found == false)
		{
			for (int row = 0; row < nav->count(); ++row)
			{
				if (nav->item(row)->data(Qt::UserRole).toString() == QLatin1String("group:admin"))
				{
					nav->setCurrentRow(row);
				}
			}
			wait(300);
			if (auto tab = dialog->findChild<QPushButton*>(QStringLiteral("adminTab.%1").arg(QLatin1String(category))))
			{
				tab->click();
			}
		}
		wait(600);
	};

	// вкладки внутри разделов: «Система» и «Программы»
	{
		open("system");
		const auto tab = [dialog](int index) { return dialog->findChild<QPushButton*>(QStringLiteral("panelTab.%1").arg(index)); };
		check(tab(5) != nullptr && tab(6) == nullptr, "в «Системе» шесть вкладок");
		check(dialog->findChild<QWidget*>(QStringLiteral("sys.name")) != nullptr, "на первой вкладке «Системы» есть имя компьютера");
		check(dialog->findChild<QWidget*>(QStringLiteral("sys.clip.history")) == nullptr, "настройки другой вкладки не показаны");
		tab(3)->click();
		wait(500);
		check(dialog->findChild<QWidget*>(QStringLiteral("sys.clip.history")) != nullptr &&
				  dialog->findChild<QWidget*>(QStringLiteral("sys.name")) == nullptr,
			  "вкладка «Буфер обмена» показывает свои настройки");
		dialog->grab().save(shots + QStringLiteral("/tab-clipboard.png"));
		// опасная настройка (RDP): подтверждение с красной кнопкой
		tab(4)->click();
		wait(500);
		const auto rdp = dialog->findChild<QAbstractButton*>(QStringLiteral("sys.rdp"));
		check(rdp != nullptr, "на вкладке «Удалённый доступ» есть RDP");
		if (rdp)
		{
			rdp->click();
			wait(300);
			bool redButton = false;
			QTimer::singleShot(600, dialog, [&]() {
				const auto box = qobject_cast<QMessageBox*>(qApp->activeModalWidget());
				if (box)
				{
					const auto accept = box->findChild<QPushButton*>(QStringLiteral("panelConfirmApply"));
					redButton = accept && accept->property("kind").toString() == QStringLiteral("destructive") &&
								box->text().contains(QStringLiteral("⚠"));
					box->reject();
				}
			});
			dialog->findChild<QPushButton*>(QStringLiteral("panelApply"))->click();
			wait(1000);
			check(redButton, "включение RDP спрашивает красной кнопкой и предупреждает");
			dialog->findChild<QPushButton*>(QStringLiteral("panelRevert"))->click();
			wait(300);
		}
		open("programs");
		check(tab(4) != nullptr && tab(5) == nullptr, "в «Программах» пять вкладок");
		// первая вкладка раздела — установка из временной папки: без папки начать нельзя, способов шесть, лишних кнопок нет
		const auto shareStart = dialog->findChild<QPushButton*>(QStringLiteral("shareStart"));
		check(shareStart != nullptr && shareStart->isEnabled() == false, "установка из папки: без папки «Установить» недоступно");
		const auto shareMode = dialog->findChild<QComboBox*>(QStringLiteral("shareMode"));
		check(shareMode && shareMode->count() == 9 && shareMode->findText(QStringLiteral("Любая программа — обычная установка с окнами на экране ПК")) >= 0,
			  "установка из папки: девять способов, включая Inno Setup и установку с окнами (без «Обновления Veyon»)");
		check(dialog->findChild<QPushButton*>(QStringLiteral("shareStop")) && dialog->findChild<QPushButton*>(QStringLiteral("shareStop"))->isHidden(),
			  "кнопка «Закрыть доступ» видна только когда папка открыта");
		check(dialog->findChild<QWidget*>(QStringLiteral("shareFolder")) != nullptr, "установка из папки: есть выбор папки");
		check(dialog->findChild<QWidget*>(QStringLiteral("prog.install.run")) == nullptr, "установка из интернета вынесена на свою вкладку");
		dialog->grab().save(shots + QStringLiteral("/tab-install.png"));
		tab(2)->click();
		wait(500);
		check(dialog->findChild<QWidget*>(QStringLiteral("prog.install.run")) != nullptr, "вкладка «Из интернета» с установкой");
		tab(3)->click();
		wait(500);
		dialog->grab().save(shots + QStringLiteral("/tab-startup.png"));
		open("devices");
		const auto usb = dialog->findChild<QComboBox*>(QStringLiteral("dev.usb"));
		check(usb != nullptr && usb->count() == 3, "USB-накопители: разрешены, только чтение, запрещены");
		dialog->grab().save(shots + QStringLiteral("/panel-devices2.png"));
	}

	// разделы администратора
	{
		open("accounts");
		check(dialog->findChild<QWidget*>(QStringLiteral("acc.create.run")) != nullptr, "«Учётные записи»: есть создание записи");
		check(dialog->findChild<QWidget*>(QStringLiteral("acc.pw.minlen")) != nullptr || dialog->findChild<QWidget*>(QStringLiteral("acc.pw.minlen.edit")) != nullptr,
			  "«Учётные записи»: есть политика паролей");
		check(dialog->findChild<QPushButton*>(QStringLiteral("users.Удалить")) != nullptr, "в таблице пользователей есть «Удалить»");
		dialog->grab().save(shots + QStringLiteral("/admin-accounts.png"));
		open("security");
		const auto uac = dialog->findChild<QComboBox*>(QStringLiteral("sec.uac.level"));
		check(uac != nullptr && uac->count() == 4, "UAC: четыре уровня, выключить нельзя");
		check(dialog->findChild<QWidget*>(QStringLiteral("sec.scan.run")) != nullptr, "«Безопасность»: быстрая проверка Defender");
		if (uac)
		{
			// смена уровня UAC — опасная: красное подтверждение
			bool redButton = false;
			QTimer::singleShot(900, dialog, [&]() {
				const auto box = qobject_cast<QMessageBox*>(qApp->activeModalWidget());
				if (box)
				{
					const auto accept = box->findChild<QPushButton*>(QStringLiteral("panelConfirmApply"));
					redButton = accept && accept->property("kind").toString() == QStringLiteral("destructive");
					box->reject();
				}
			});
			const auto other = uac->currentIndex() == 0 ? 1 : 0;
			uac->setCurrentIndex(other);
			Q_EMIT uac->activated(other);
			wait(300);
			dialog->findChild<QPushButton*>(QStringLiteral("panelApply"))->click();
			wait(2000);
			check(redButton, "смена уровня UAC спрашивает красной кнопкой");
			dialog->findChild<QPushButton*>(QStringLiteral("panelRevert"))->click();
			wait(300);
		}
		dialog->grab().save(shots + QStringLiteral("/admin-security.png"));
		open("updates");
		check(dialog->findChild<QWidget*>(QStringLiteral("upd.mode")) != nullptr && dialog->findChild<QWidget*>(QStringLiteral("upd.day")) != nullptr,
			  "«Обновления»: есть расписание");
		open("storage");
		check(dialog->findChild<QWidget*>(QStringLiteral("disk.auto")) != nullptr, "«Хранилище»: есть автоочистка");
		check(dialog->findChild<QWidget*>(QStringLiteral("disk.cleanCache.run")) != nullptr, "«Хранилище»: есть очистка кэша браузеров");
		dialog->grab().save(shots + QStringLiteral("/admin-storage.png"));
	}

	// режимы урока: подставляют значения, но ничего не отправляют
	{
		open("restrictions");
		const auto exam = dialog->findChild<QPushButton*>(QStringLiteral("modeExam"));
		check(exam != nullptr && dialog->findChild<QPushButton*>(QStringLiteral("modeLesson")) &&
				  dialog->findChild<QPushButton*>(QStringLiteral("modeFree")), "есть три режима урока");
		if (exam)
		{
			exam->click();
			wait(600);
			const auto status = dialog->findChild<QLabel*>(QStringLiteral("panelStatus"));
			check(status && status->text().contains(QStringLiteral("Изменения: 9")), "режим «Экзамен» подставил 9 изменений");
			const auto panel = dialog->findChild<QAbstractButton*>(QStringLiteral("lim.panel"));
			check(panel && panel->isChecked(), "в «Экзамене» закрыты «Параметры»");
			dialog->grab().save(shots + QStringLiteral("/mode-exam.png"));
			dialog->findChild<QPushButton*>(QStringLiteral("modeFree"))->click();
			wait(600);
			check(dialog->findChild<QAbstractButton*>(QStringLiteral("lim.panel")) &&
					  dialog->findChild<QAbstractButton*>(QStringLiteral("lim.panel"))->isChecked() == false,
				  "режим «Свободный» снимает запрет");
			dialog->findChild<QPushButton*>(QStringLiteral("panelRevert"))->click();
			wait(300);
		}
	}

	// профили: изменить состав и название, версия формата
	{
		const auto folder = qEnvironmentVariable("APPDATA") + QStringLiteral("/Veyon/RemoteSettings/profiles");
		QDir().mkpath(folder);
		QFile seed(folder + QStringLiteral("/Проба.json"));
		seed.open(QIODevice::WriteOnly);
		seed.write(QJsonDocument(QJsonObject{{QStringLiteral("settings"), QJsonArray{
			QJsonObject{{QStringLiteral("id"), QStringLiteral("lim.panel")}, {QStringLiteral("value"), true},
						{QStringLiteral("title"), QStringLiteral("Закрыть «Параметры»")}, {QStringLiteral("shown"), QStringLiteral("включено")},
						{QStringLiteral("category"), QStringLiteral("restrictions")}},
			QJsonObject{{QStringLiteral("id"), QStringLiteral("lim.cmd")}, {QStringLiteral("value"), true},
						{QStringLiteral("title"), QStringLiteral("Запретить командную строку")}, {QStringLiteral("shown"), QStringLiteral("включено")},
						{QStringLiteral("category"), QStringLiteral("restrictions")}}}}}).toJson());
		seed.close();
		open("profiles");
		const auto editButton = dialog->findChild<QPushButton*>(QStringLiteral("profileEdit"));
		check(editButton && editButton->property("profile").toString() == QStringLiteral("Проба"), "профиль виден строкой с кнопкой «Изменить»");
		check(dialog->findChild<QPushButton*>(QStringLiteral("profileApply")) &&
				  dialog->findChild<QPushButton*>(QStringLiteral("profileApply"))->text() == QStringLiteral("Применить"),
			  "у профиля есть кнопка «Применить»");
		check(dialog->findChild<QWidget*>(QStringLiteral("profileCreate")) != nullptr, "есть кнопка «Создать профиль»");
		if (editButton)
		{
			QTimer::singleShot(700, dialog, [&]() {
				const auto editor = qApp->activeModalWidget();
				if (editor && editor->objectName() == QStringLiteral("profileEditor"))
				{
					editor->grab().save(shots + QStringLiteral("/profile-edit.png"));
					editor->findChild<QListWidget*>(QStringLiteral("profileEditList"))->item(1)->setCheckState(Qt::Unchecked);
					editor->findChild<QLineEdit*>(QStringLiteral("profileEditName"))->setText(QStringLiteral("Проба2"));
					editor->findChild<QPushButton*>(QStringLiteral("profileEditSave"))->click();
				}
			});
			dialog->findChild<QPushButton*>(QStringLiteral("profileEdit"))->click();
			wait(1200);
			QFile saved(folder + QStringLiteral("/Проба2.json"));
			check(saved.open(QIODevice::ReadOnly), "изменённый профиль сохранён под новым названием");
			const auto stored = QJsonDocument::fromJson(saved.readAll()).object();
			check(stored.value(QStringLiteral("settings")).toArray().size() == 1 && stored.value(QStringLiteral("format")).toInt() == 1,
				  "в профиле одна настройка и записана версия формата");
			check(QFile::exists(folder + QStringLiteral("/Проба.json")) == false, "старое название удалено");
			dialog->grab().save(shots + QStringLiteral("/profiles2.png"));
		}
	}

	// «Результаты и журнал»: операции строками (записи есть после проверки с недоступными ПК), подробности ниже
	{
		open("history");
		wait(600);
		check(dialog->findChild<QWidget*>(QStringLiteral("historyOperations")) != nullptr, "журнал: задачи показаны списком");
		check(dialog->findChild<QTableWidget*>(QStringLiteral("historyTable")) == nullptr, "в списке задач нет общей таблицы");
		check(dialog->findChild<QPushButton*>(QStringLiteral("panelApply")) && dialog->findChild<QPushButton*>(QStringLiteral("panelApply"))->isHidden(),
			  "в журнале нет кнопки «Применить»");
		dialog->grab().save(shots + QStringLiteral("/history.png"));
		auto openTask = dialog->findChild<QPushButton*>(QStringLiteral("historyOpen"));
		check(openTask != nullptr, "у задачи есть кнопка «Открыть»");
		if (openTask)
		{
			openTask->click();
			wait(600);
			const auto detail = dialog->findChild<QTableWidget*>(QStringLiteral("historyTable"));
			check(detail != nullptr && detail->rowCount() > 0, "внутри задачи - что и на каком ПК применилось");
			dialog->grab().save(shots + QStringLiteral("/history-task.png"));
			if (auto back = dialog->findChild<QPushButton*>(QStringLiteral("historyBack")))
			{
				back->click();
				wait(600);
			}
			check(dialog->findChild<QTableWidget*>(QStringLiteral("historyTable")) == nullptr &&
					  dialog->findChild<QPushButton*>(QStringLiteral("historyOpen")) != nullptr,
				  "«Все задачи» возвращает к списку");
		}
	}

	// уборка после пары — отдельное окно с кнопки на панели команд; тестовые ПК не в сети
	Feature cleanupFeature;
	for (const auto& feature : master.features())
	{
		if (feature.name() == QStringLiteral("RoomCleanup"))
		{
			cleanupFeature = feature;
		}
	}
	check(cleanupFeature.isValid(), "есть функция «Навести порядок»");
	VeyonCore::featureManager().startFeature(master, cleanupFeature, computers);
	const auto window = static_cast<QWidget*>(master.mainWindow())->findChild<QDialog*>(QStringLiteral("commandDialog"));
	check(window != nullptr, "открылось окно «Навести порядок»");
	if (window)
	{
		wait(400);
		window->grab().save(shots + QStringLiteral("/cleanup.png"));
		const auto run = window->findChild<QPushButton*>(QStringLiteral("runCommand"));
		// по умолчанию ничего не отмечено: преподаватель выбирает сам
		for (const auto id : {"cleanPrograms", "cleanSignOut", "cleanPasswords", "cleanWallpaper"})
		{
			const auto box = window->findChild<QCheckBox*>(QString::fromLatin1(id));
			check(box && box->isChecked() == false, QStringLiteral("«%1» по умолчанию не отмечено").arg(QString::fromLatin1(id)).toUtf8().constData());
		}
		for (const auto id : {"cleanPrograms", "cleanSignOut", "cleanWallpaper"})
		{
			window->findChild<QCheckBox*>(QString::fromLatin1(id))->setChecked(true);
		}
		run->click();
		wait(200);
		const auto later = window->findChild<QCheckBox*>(QStringLiteral("cleanLater"));
		check(window->isVisible() && later && window->findChild<QListWidget*>(QStringLiteral("cleanProgress"))->isVisible() == false,
			  "выключенным компьютерам без отметки ничего не отправляется");
		if (later)
		{
			later->setChecked(true);
			run->click();
			wait(400);
			window->grab().save(shots + QStringLiteral("/cleanup-progress.png"));
		}
		QFile queue(qEnvironmentVariable("APPDATA") + QStringLiteral("/Veyon/RemoteSettings/queue.json"));
		queue.open(QIODevice::ReadOnly);
		const auto tasks = QJsonDocument::fromJson(queue.readAll()).array();
		QStringList ids;
		const auto changes = tasks.first().toObject().value(QStringLiteral("changes")).toArray();
		for (const auto& value : changes)
		{
			ids.append(value.toObject().value(QStringLiteral("id")).toString());
		}
		check(tasks.size() == computers.size() &&
			  ids == QStringList{QStringLiteral("clean.programs"), QStringLiteral("clean.signout"), QStringLiteral("desk.wallpaper")},
			  "в очередь ушли программы, выход из браузеров и обои; пароли без отметки не трогаются");
		window->close();
	}

	open("accounts");
	const auto password = dialog->findChild<QPushButton*>(QStringLiteral("passwordOpen"));
	check(password != nullptr, "на «Учётных записях» есть смена пароля");
	QTimer::singleShot(500, dialog, [dialog, &shots]() {
		if (const auto box = dialog->findChild<QDialog*>(QStringLiteral("passwordDialog")))
		{
			box->grab().save(shots + QStringLiteral("/password.png"));
			box->reject();
		}
	});
	if (password)
	{
		password->click();
	}

	// долгое (поиск обновлений, подсчёт файлов) читается по кнопке, ответ «только это» дополняет прежний
	{
		VeyonCore::featureManager().startFeature(master, panelFeature, computers);
		wait(400);
		const auto readAnswer = [&answers](const QString& category) {
			QFile file(answers + QLatin1Char('/') + category + QStringLiteral(".json"));
			file.open(QIODevice::ReadOnly);
			return QJsonDocument::fromJson(file.readAll()).object();
		};
		// отложить: status deferred, без значения и строк
		const auto deferred = [](QJsonObject answer, const QStringList& ids) {
			for (const auto& key : {QStringLiteral("settings"), QStringLiteral("tables")})
			{
				auto list = answer.value(key).toArray();
				for (int i = 0; i < list.size(); ++i)
				{
					auto item = list.at(i).toObject();
					if (ids.contains(item.value(QStringLiteral("id")).toString()))
					{
						item.insert(QStringLiteral("status"), QStringLiteral("deferred"));
						item.remove(QStringLiteral("value"));
						item.insert(QStringLiteral("rows"), QJsonArray{});
						list.replace(i, item);
					}
				}
				answer.insert(key, list);
			}
			return answer;
		};
		// ответ «только это»: остальное в ответе не повторяется
		const auto onlyThese = [](const QJsonObject& answer, const QStringList& ids) {
			QJsonObject result{{QStringLiteral("partial"), true}};
			for (const auto& key : {QStringLiteral("settings"), QStringLiteral("tables")})
			{
				QJsonArray list;
				for (const auto& value : answer.value(key).toArray())
				{
					if (ids.contains(value.toObject().value(QStringLiteral("id")).toString()))
					{
						list.append(value);
					}
				}
				result.insert(key, list);
			}
			return result;
		};
		const auto send = [&](const QString& category, const QJsonObject& answer) {
			for (const auto& computer : computers)
			{
				QMetaObject::invokeMethod(manager, "queried", Q_ARG(QString, computer->computer().hostName()),
										  Q_ARG(QString, category), Q_ARG(QString, QString()), Q_ARG(QJsonObject, answer));
			}
			wait(600);
		};

		// «Обновления»: поиск в интернете только по кнопке
		const auto updates = readAnswer(QStringLiteral("updates"));
		open("updates");
		send(QStringLiteral("updates"), deferred(updates, {QStringLiteral("pending")}));
		const auto find = dialog->findChild<QPushButton*>(QStringLiteral("pending.load"));
		check(find && find->text() == QStringLiteral("Найти обновления") && find->isEnabled(), "обновления: вместо списка кнопка «Найти обновления»");
		check(dialog->findChild<QTableWidget*>(QStringLiteral("pending")) == nullptr, "обновления: список не показан до нажатия");
		check(dialog->findChild<QTableWidget*>(QStringLiteral("hotfixes")) != nullptr, "обновления: остальной раздел показан сразу");
		dialog->grab().save(shots + QStringLiteral("/panel-updates-deferred.png"));
		send(QStringLiteral("updates"), onlyThese(updates, {QStringLiteral("pending")}));
		check(dialog->findChild<QTableWidget*>(QStringLiteral("pending")) != nullptr, "обновления: после ответа список показан");
		check(dialog->findChild<QTableWidget*>(QStringLiteral("hotfixes")) != nullptr && dialog->findChild<QWidget*>(QStringLiteral("upd.mode")) != nullptr,
			  "обновления: ответ «только это» не стёр остальное");
		const auto again = dialog->findChild<QPushButton*>(QStringLiteral("pending.load"));
		check(again && again->text() == QStringLiteral("Обновить"), "обновления: после поиска кнопка «Обновить»");
		send(QStringLiteral("updates"), deferred(updates, {QStringLiteral("pending")}));
		check(dialog->findChild<QTableWidget*>(QStringLiteral("pending")) != nullptr, "обновления: общий перечит не затирает найденное");

		// «Хранилище»: подсчёт файлов только по кнопке
		const auto storage = readAnswer(QStringLiteral("storage"));
		open("storage");
		send(QStringLiteral("storage"), deferred(storage, {QStringLiteral("disk.tempSize"), QStringLiteral("disk.cacheSize")}));
		const auto count = dialog->findChild<QPushButton*>(QStringLiteral("disk.tempSize.load"));
		check(count && count->text() == QStringLiteral("Посчитать"), "хранилище: у размера временных файлов кнопка «Посчитать»");
		const auto tempNote = dialog->findChild<QLabel*>(QStringLiteral("disk.tempSize.note"));
		check(tempNote && tempNote->text().contains(QStringLiteral("по кнопке")), "хранилище: пояснение, что считается по кнопке");
		check(dialog->findChild<QWidget*>(QStringLiteral("disk.cleanTemp.run")) != nullptr || dialog->findChild<QWidget*>(QStringLiteral("disk.cleanTemp")) != nullptr,
			  "хранилище: очистка доступна и без подсчёта");
		dialog->grab().save(shots + QStringLiteral("/panel-storage-deferred.png"));
		send(QStringLiteral("storage"), onlyThese(storage, {QStringLiteral("disk.tempSize")}));
		const auto doneNote = dialog->findChild<QLabel*>(QStringLiteral("disk.tempSize.note"));
		check(doneNote && doneNote->text().contains(QStringLiteral("МБ")), "хранилище: после подсчёта показан размер");
		const auto stillWaiting = dialog->findChild<QPushButton*>(QStringLiteral("disk.cacheSize.load"));
		check(stillWaiting && stillWaiting->text() == QStringLiteral("Посчитать"), "хранилище: кэш браузеров по-прежнему по кнопке");

		// память прошлого ответа: отложенное не затирает прочитанное
		QJsonObject got;
		QMetaObject::invokeMethod(manager, "remember", Q_ARG(QString, QStringLiteral("pc-x")), Q_ARG(QString, QStringLiteral("storage")), Q_ARG(QJsonObject, storage));
		QMetaObject::invokeMethod(manager, "remember", Q_ARG(QString, QStringLiteral("pc-x")), Q_ARG(QString, QStringLiteral("storage")),
								  Q_ARG(QJsonObject, deferred(storage, {QStringLiteral("disk.tempSize")})));
		QMetaObject::invokeMethod(manager, "cached", Q_RETURN_ARG(QJsonObject, got), Q_ARG(QString, QStringLiteral("pc-x")), Q_ARG(QString, QStringLiteral("storage")));
		QString tempStatus;
		for (const auto& value : got.value(QStringLiteral("settings")).toArray())
		{
			if (value.toObject().value(QStringLiteral("id")).toString() == QStringLiteral("disk.tempSize"))
			{
				tempStatus = value.toObject().value(QStringLiteral("status")).toString();
			}
		}
		check(tempStatus == QStringLiteral("ok"), "память панели: отложенное не затирает прочитанное");
		QDateTime at;
		QMetaObject::invokeMethod(manager, "cachedAt", Q_RETURN_ARG(QDateTime, at), Q_ARG(QString, QStringLiteral("pc-x")), Q_ARG(QString, QStringLiteral("storage")));
		check(at.isValid() && at.secsTo(QDateTime::currentDateTime()) < 60, "память панели: время чтения запомнено");
		QJsonObject other;
		QMetaObject::invokeMethod(manager, "cached", Q_RETURN_ARG(QJsonObject, other), Q_ARG(QString, QStringLiteral("pc-y")), Q_ARG(QString, QStringLiteral("storage")));
		check(other.isEmpty(), "память панели: у другого ПК ничего нет");
	}

	// затемнение под модальным окном (макеты Confirm и Recipients): 45 % тёмного поверх окна, и оно снимается
	{
		dialog->show();
		wait(300);
		const QPoint probe(dialog->width() / 2, dialog->height() / 2);
		const auto before = dialog->grab().toImage().pixelColor(probe);
		QImage dimmed;
		{
			MapTheme::Scrim scrim(dialog);
			wait(500);
			dimmed = dialog->grab().toImage();
			dimmed.save(shots + QStringLiteral("/panel-scrim.png"));
		}
		wait(300);
		const auto after = dialog->grab().toImage().pixelColor(probe);
		const auto under = dimmed.pixelColor(probe);
		check(under.lightness() < before.lightness() - 60, "затемнение: окно под модальным темнее");
		check(qAbs(after.lightness() - before.lightness()) < 8, "затемнение: после закрытия окно как прежде");
	}
	return 0;
}



// вкладка Configurator «Android-устройства»: перенос доски из ПК, добавление, MAC приводится к виду AA:BB:...
static int checkAndroidPage(const QString& shots)
{
	const QString room = QStringLiteral("{920b235b-cc62-4f55-8220-32ef64d160b1}");
	VeyonCore::config().setValue(QStringLiteral("NetworkObjects"),
								 QJsonArray{QJsonObject{{"Name", "604"}, {"Type", 2}, {"Uid", room}},
											QJsonObject{{"Name", "604-pk-01"}, {"Type", 3}, {"HostAddress", "604-pk-1"}, {"ParentUid", room},
														{"Uid", "{fced5e19-7ad3-4d27-b3dd-0719dc329239}"}},
											QJsonObject{{"Name", QStringLiteral("Доска 604")}, {"Type", 3}, {"MacAddress", "78-22-88-aa-e8-63"}, {"ParentUid", room},
														{"Uid", "{a5502553-526e-4872-8988-8653d73ce220}"}}},
								 QStringLiteral("BuiltinDirectory"));
	VeyonCore::config().setValue(AndroidDevices::key(), QJsonArray(), AndroidDevices::group());
	AndroidDevicesPage page;
	page.resize(900, 520);
	page.show();
	QCoreApplication::processEvents();
	page.grab().save(shots + QStringLiteral("/android-page-before.png"));
	QPushButton* migrate = nullptr;
	QPushButton* add = nullptr;
	for (const auto button : page.findChildren<QPushButton*>())
	{
		if (button->text().startsWith(QStringLiteral("Перенести")))
			migrate = button;
		if (button->text() == QStringLiteral("Добавить устройство"))
			add = button;
	}
	if (migrate == nullptr || add == nullptr || migrate->isVisible() == false)
		return 41;
	// окно «Перенесено досок» закрываем сами
	QTimer::singleShot(300, []() { if (auto w = QApplication::activeModalWidget()) w->close(); });
	migrate->click();
	const auto devices = AndroidDevices::load();
	if (devices.size() != 1 || devices[0].mac != QStringLiteral("78:22:88:AA:E8:63") || devices[0].location != QUuid(room) || devices[0].name != QStringLiteral("Доска 604"))
		return 42;
	if (VeyonCore::config().value(QStringLiteral("NetworkObjects"), QStringLiteral("BuiltinDirectory"), QJsonArray()).toJsonArray().size() != 2 || migrate->isVisible())
		return 43;
	add->click();
	QCoreApplication::processEvents();
	if (AndroidDevices::load().size() != 2)
		return 44;
	auto table = page.findChild<QTableWidget*>();
	table->item(1, 2)->setText(QStringLiteral("aabbccddeeff"));
	if (AndroidDevices::load().value(1).mac != QStringLiteral("AA:BB:CC:DD:EE:FF"))
		return 45;
	page.grab().save(shots + QStringLiteral("/android-page.png"));
	return 0;
}

// окно «Что показывать» против настоящего caspian-host (его window.url - в %APPDATA% проверки): снимки обеих вкладок,
// выбор первого окна, caspian-host должен его принять
static int checkCastSource(const QString& shots)
{
	qputenv("MAPCHECK_SOURCE_PICKER", "1");
	if (CastSourcePicker::hostCall(QStringLiteral("/api/sources")).value(QStringLiteral("ok")).toBool() == false)
		return 51; // caspian-host не запущен или старый
	int step = 0;
	QTimer timer;
	QObject::connect(&timer, &QTimer::timeout, [&]() {
		auto dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
		if (dialog == nullptr)
			return;
		auto tabs = dialog->findChild<QTabWidget*>(QStringLiteral("castSourceTabs"));
		auto windows = dialog->findChild<QListWidget*>(QStringLiteral("castWindows"));
		auto go = dialog->findChild<QPushButton*>(QStringLiteral("castSourceGo"));
		if (tabs == nullptr || windows == nullptr || go == nullptr)
		{
			dialog->reject();
			return;
		}
		if (step == 0)
		{
			tabs->setCurrentIndex(0);
			dialog->grab().save(shots + QStringLiteral("/cast-source-screens.png"));
			tabs->setCurrentIndex(1);
		}
		else if (step == 1)
		{
			dialog->grab().save(shots + QStringLiteral("/cast-source-windows.png"));
			windows->setCurrentRow(0);
			go->click();
		}
		++step;
	});
	timer.start(400);
	if (CastSourcePicker::pick(nullptr) == false)
		return 52;
	timer.stop();
	if (step < 2)
		return 53; // окно не показалось - выбор прошёл без него
	if (CastSourcePicker::currentText().startsWith(QStringLiteral("Окно")) == false)
		return 54;

	// окно «Демонстрации»: режим и вкладка «Экран ученика»; выбираем второго ученика «в окне»
	QImage blue(480, 270, QImage::Format_RGB32), green(480, 270, QImage::Format_RGB32);
	blue.fill(QColor(30, 90, 200));
	green.fill(QColor(40, 160, 80));
	const QVector<CastSourcePicker::Student> students{{QStringLiteral("604-pk-01 · Student"), blue}, {QStringLiteral("604-pk-02"), green}};
	step = 0;
	QObject::disconnect(&timer, nullptr, nullptr, nullptr);
	QObject::connect(&timer, &QTimer::timeout, [&]() {
		auto dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
		if (dialog == nullptr)
			return;
		auto tabs = dialog->findChild<QTabWidget*>(QStringLiteral("castSourceTabs"));
		auto list = dialog->findChild<QListWidget*>(QStringLiteral("castStudents"));
		auto window = dialog->findChild<QRadioButton*>(QStringLiteral("castWindowMode"));
		auto go = dialog->findChild<QPushButton*>(QStringLiteral("castSourceGo"));
		if (tabs == nullptr || list == nullptr || window == nullptr || go == nullptr || tabs->count() != 3)
		{
			dialog->reject();
			return;
		}
		if (step == 0)
		{
			dialog->grab().save(shots + QStringLiteral("/cast-demo.png"));
			tabs->setCurrentWidget(list);
		}
		else if (step == 1)
		{
			list->setCurrentRow(1);
			window->setChecked(true);
			dialog->grab().save(shots + QStringLiteral("/cast-demo-student.png"));
			go->click();
		}
		++step;
	});
	timer.start(400);
	CastSourcePicker::Choice choice;
	if (CastSourcePicker::pickDemo(nullptr, choice, students) == false)
		return 55;
	timer.stop();
	if (step < 2 || choice.student != 1 || choice.fullscreen)
		return 56;
	return 0;
}

int main(int argc, char** argv)
{
	// проверка «Android-устройств» подставляет этот exe вместо adb: пишет свои аргументы в журнал и отвечает как adb
	if (const auto log = qgetenv("MAPCHECK_ADBFAKE"); log.isEmpty() == false)
	{
		if (auto file = std::fopen(log.constData(), "ab"))
		{
			for (int i = 1; i < argc; ++i)
			{
				std::fprintf(file, i > 1 ? " %s" : "%s", argv[i]);
			}
			std::fputc('\n', file);
			std::fclose(file);
		}
		const auto first = argc > 1 ? QByteArray(argv[1]) : QByteArray();
		if (first == "connect" && argc > 2)
		{
			std::printf(qgetenv("MAPCHECK_ADBFAKE_FAIL") == "connect" ? "failed to connect to %s\n" : "connected to %s\n", argv[2]);
		}
		for (int i = 1; i < argc; ++i)
		{
			if (qstrcmp(argv[i], "get") == 0)
			{
				std::printf("null\n");
			}
		}
		return 0;
	}
	const auto demo = argc > 1 && qstrcmp(argv[1], "demo") == 0;
	// настоящие ПК: ключ и экран, как у live
	const auto real = argc > 1 && qstrcmp(argv[1], "real") == 0;
	const auto live = argc > 1 && (qstrcmp(argv[1], "live") == 0 || real);
	if (demo == false && live == false)
	{
		// снимки одинакового размера на любом экране
		qputenv("QT_ENABLE_HIGHDPI_SCALING", "0");
	}
	VeyonCore::setupApplicationParameters();
	// общая схема кабинетов (SharedPlan) - в папке проверки, а не в %ProgramData% этого ПК
	qputenv("LAB_SHARED_DIR", "user");
	// пробные записи экранов (экзамен включает запись) - во временную папку, не в «Видео» этого ПК и без следа в реестре
	static QTemporaryDir recordings;
	qputenv("LAB_RECORDINGS_DIR", recordings.path().toLocal8Bit());
	// своя ветка реестра: каталог и ключи этого ПК проверка видеть не должна — BuiltinDirectory
	// перечитывает реестр и подменил бы тестовые компьютеры настоящими
	QCoreApplication::setApplicationName(QStringLiteral("VeyonMapCheck"));
	QApplication app(argc, argv);
	app.setAttribute(Qt::AA_DontUseNativeDialogs, demo == false && live == false);

	const auto args = app.arguments();
	if (args.size() != 5)
	{
		return 2;
	}
	const auto viewer = args[1] == QStringLiteral("viewer");
	const auto collect = args[1] == QStringLiteral("collect");
	const auto panel = args[1] == QStringLiteral("panel");
	const auto roomShots = args[1] == QStringLiteral("room");
	const auto restore = roomShots == false && demo == false && live == false && viewer == false && collect == false && panel == false &&
						 args[1] != QStringLiteral("create") && args[1] != QStringLiteral("style");
	const auto settings = args[2];
	const auto shots = args[4];

	VeyonCore core(&app, VeyonCore::Component::Master, QStringLiteral("MapCheck"));
	if (args[1] == QStringLiteral("template"))
	{
		// своих настроек нет, схемы приходят из папки шаблонов Veyon
		VeyonCore::config().setUserConfigurationDirectory(settings + QStringLiteral("/other"));
		VeyonCore::config().setConfigurationTemplatesDirectory(settings);
	}
	else
	{
		VeyonCore::config().setUserConfigurationDirectory(settings);
	}
	VeyonCore::config().setNetworkObjectDirectoryPlugin(Plugin::Uid(QStringLiteral("14bacaaa-ebe5-449c-b881-5b382f952571")));
	if (args[1] == QStringLiteral("files"))
	{
		return checkFiles(settings, shots);
	}
	if (args[1] == QStringLiteral("cast"))
	{
		return checkCast(shots);
	}
	if (args[1] == QStringLiteral("boards"))
	{
		return checkBoards(settings, shots);
	}
	if (args[1] == QStringLiteral("androidpage"))
	{
		return checkAndroidPage(shots);
	}
	if (args[1] == QStringLiteral("castsource"))
	{
		return checkCastSource(shots);
	}
	std::unique_ptr<FakeVnc> server;
	if (viewer || demo || collect)
	{
		server = std::make_unique<FakeVnc>();
	}
	if (demo || collect)
	{
		// «Собрать файлы» берёт у тестового ПК только эти файлы, настоящие папки не читаются
		makeStudentFiles(settings + QStringLiteral("/ученик"));
		serveStudentFiles(*server, settings + QStringLiteral("/ученик"));
	}
	FloorPlan plan;
	QUuid planRoom;
	if (roomShots)
	{
		QFile file(args[3]);
		if (file.open(QIODevice::ReadOnly) == false)
		{
			return 2;
		}
		plan = FloorPlan::fromJson(QString::fromUtf8(file.readAll()));
		planRoom = definePlanRoom(plan);
	}
	else if (collect)
	{
		defineCollectComputers(server->port);
	}
	else if (viewer)
	{
		defineViewerComputer(server->port);
	}
	else
	{
		// в демо «Просмотр экрана» у ПК-04 показывает картинку тестового сервера
		defineComputers(demo ? int(server->port) : live ? 11100 : 0);
	}
	if (restore)
	{
		// во втором запуске администратор запретил «Удалённое управление»
		VeyonCore::config().setDisabledFeatures({QStringLiteral("{ca00ad68-1709-4abe-85e2-48dff6ccf8a2}")});
	}

	if (live)
	{
		// настоящая служба пускает только по ключу; сама проверка его не загружает, это делает main() Veyon Master
		VeyonCore::config().setAuthenticationMethod(VeyonCore::AuthenticationMethod::KeyFileAuthentication);
		check(core.initAuthentication(), "ключ Veyon этого ПК прочитан");
	}

	MapTheme::apply();
	VeyonMaster master(&core);
	// предохранитель: проверка шлёт команды, поэтому настоящих адресов в каталоге быть не может
	const auto catalog = VeyonCore::config().value(QStringLiteral("NetworkObjects"), QStringLiteral("BuiltinDirectory"),
												   QVariant()).toJsonArray();
	for (const auto& object : catalog)
	{
		const auto host = object.toObject()[QStringLiteral("HostAddress")].toString();
		if (host.isEmpty() == false && host.startsWith(QStringLiteral("192.0.2.")) == false &&
			host.startsWith(QStringLiteral("127.0.0.1")) == false)
		{
			std::printf("FAIL  в каталоге посторонний компьютер, проверка остановлена\n");
			return 3;
		}
	}
	auto window = qobject_cast<MainWindow*>(master.mainWindow());
	window->setAttribute(Qt::WA_DontShowOnScreen, demo == false && (live == false || shots == QStringLiteral("check")));
	if (viewer)
	{
		// настоящий MapData, как в готовой программе
		window->resize(1586, 958);
		window->show();
		wait(500);
		return checkViewer(master, window, *server, settings, shots);
	}
	if (real)
	{
		return checkReal(master, args[3], shots);
	}
	if (live)
	{
		window->resize(1400, 850);
		window->show();
		wait(500);
		return showLive(master, window, settings, shots == QStringLiteral("check"));
	}
	if (collect)
	{
		window->resize(1586, 958);
		window->show();
		wait(500);
		return checkCollect(master, window, settings, shots);
	}
	if (roomShots)
	{
		SharedPlan::write(master.userConfig(), plan.toJson());
		window->createShell(new DemoData(master));
		for (const auto& size : {QSize(1920, 1032), QSize(1366, 728)})
		{
			window->resize(size);
			window->show();
			wait(500);
			window->shell()->showSection(MasterShell::MapSection);
			const auto map = window->shell()->map();
			map->editPlacement(planRoom);
			wait(800);
			const auto suffix = QStringLiteral("-%1.png").arg(size.width());
			window->grab().save(shots + QStringLiteral("/room-edit") + suffix);
			const auto canvas = map->widget(MapWidget::PlacementPage)->findChild<RoomCanvas*>();
			std::printf("      холст %dx%d\n", canvas->width(), canvas->height());
			map->widget(MapWidget::PlacementPage)->findChild<QPushButton*>(QStringLiteral("placementBack"))->click();
			wait(800);
			window->grab().save(shots + QStringLiteral("/room-view") + suffix);
			map->showOverview(); // этаж: значки ПК, преподавателя и доски этого кабинета
			wait(800);
			window->grab().save(shots + QStringLiteral("/floor") + suffix);
		}
		return 0;
	}
	if (demo && master.userConfig().floorPlan().isEmpty())
	{
		SharedPlan::write(master.userConfig(), demoPlan());
	}
	if (demo)
	{
		// «Android-устройства»: ненастоящие доски, чтобы вкладка не была пустой
		startDemoBoards(settings);
	}
	auto data = new DemoData(master);
	// второй запуск идёт от имени преподавателя
	data->teacher = restore;
	window->createShell(data);
	window->resize(1586, 958);
	window->show();
	wait(500);
	if (demo)
	{
		window->setWindowTitle(QStringLiteral("Veyon Master — ДЕМО, компьютеры не настоящие"));
		window->showMaximized();
		window->raise();
		window->activateWindow();
		// тестовый сервер не сообщает, кто вошёл, а без этого сбор файлов недоступен
		QTimer login;
		QObject::connect(&login, &QTimer::timeout, window, [&master, window]() {
			auto computers = master.computerControlListModel().computerControlInterfaces();
			computers += window->mapComputers();
			for (const auto& computer : std::as_const(computers))
			{
				if (computer->state() == ComputerControlInterface::State::Connected && computer->userLoginName().isEmpty())
				{
					computer->setUserInformation(QStringLiteral("student"), {});
				}
			}
		});
		login.start(1000);
		// для показа и снимков: MAPCHECK_DEMO_SECTION=boards открывает «Android-устройства», MAPCHECK_DEMO_SHOT=файл.png
		// сохраняет вид окна через 9 секунд (доски к этому времени уже на связи)
		if (qgetenv("MAPCHECK_DEMO_SECTION") == "boards")
		{
			window->shell()->showSection(MasterShell::BoardsSection);
		}
		if (const auto path = qEnvironmentVariable("MAPCHECK_DEMO_SHOT"); path.isEmpty() == false)
		{
			QTimer::singleShot(9000, window, [window, path]() { window->grab().save(path); });
		}
		return app.exec();
	}

	if (args[1] == QStringLiteral("style"))
	{
		const auto scale = qEnvironmentVariable("QT_SCALE_FACTOR", QStringLiteral("1")).toDouble();
		// логический размер окна, развёрнутого на экране 1920x1080 при этом масштабе
		const auto bounds = window->screen()->availableGeometry().size() - QSize(12, 40);
		const auto wanted = scale >= 1.5 ? QSize(1280, 680) : scale >= 1.25 ? QSize(1536, 816) : QSize(1586, 958);
		window->resize(scale > 1.5 ? wanted.boundedTo(bounds) : wanted);
		wait(500);
		return checkStyle(master, window, shots);
	}

	if (panel)
	{
		// кабинет выбирается как в «Компьютерах»: панель открывается для его ПК
		window->shell()->showSection(MasterShell::ComputersSection);
		auto rooms = window->findChild<QComboBox*>(QStringLiteral("computersRoom"));
		rooms->setCurrentIndex(rooms->findData(fixedUid(604)));
		Q_EMIT rooms->activated(rooms->currentIndex());
		wait(800);
		return checkPanel(master, args[3], shots);
	}

	auto shell = window->shell();
	auto map = shell->map();
	const auto shot = [&](const char* name) {
		wait(1200);
		window->grab().save(shots + QLatin1Char('/') + QLatin1String(name) + QStringLiteral(".png"));
	};

	check(data->locations().size() == 2, "кабинеты читаются из каталога Veyon");
	check(data->location(fixedUid(604)).computers.size() == 8, "в кабинете 604 восемь компьютеров");

	if (restore == false)
	{
		auto overview = map->widget(MapWidget::OverviewPage);
		auto editor = map->widget(MapWidget::FloorEditorPage);
		auto roomPage = map->widget(MapWidget::RoomPage);
		auto placement = map->widget(MapWidget::PlacementPage);

		// новый этаж и редактор
		answerDialog();
		click(overview, "editFloor");
		wait(500);
		check(map->currentIndex() == MapWidget::FloorEditorPage, "«Настроить этаж» открывает редактор");

		answerDialog(args[3]);
		find<QAction>(editor, "uploadBackground")->trigger();
		wait(800);

		check(find<QWidget>(editor, "roomFields")->isVisibleTo(editor) == false, "без выбранного кабинета его полей нет");
		auto floorCanvas = canvasOf<FloorCanvas>(editor);
		const auto at = [floorCanvas](double x, double y) { return floorCanvas->toWidget(QRectF(x, y, 0, 0)).topLeft(); };
		click(editor, "drawTool");
		drag(floorCanvas, at(420, 520), at(700, 640));
		check(floorCanvas->selected() == 0, "кабинет нарисован мышью");

		auto number = find<QLineEdit>(editor, "roomNumber");
		number->selectAll();
		number->insert(QStringLiteral("604"));
		Q_EMIT number->textEdited(number->text());
		auto locations = find<QComboBox>(editor, "locationBox");
		locations->setCurrentIndex(locations->findData(fixedUid(604)));
		Q_EMIT locations->activated(locations->currentIndex());

		check(master.userConfig().floorPlan().isEmpty() == false, "новый этаж записан сразу");
		drag(floorCanvas, at(710, 520), at(840, 640));
		number->selectAll();
		number->insert(QStringLiteral("605"));
		Q_EMIT number->textEdited(number->text());
		locations->setCurrentIndex(locations->findData(fixedUid(605)));
		Q_EMIT locations->activated(locations->currentIndex());

		// изменение границ за правый нижний маркер
		click(editor, "selectTool");
		floorCanvas->setSelected(0);
		drag(floorCanvas, at(700, 640), at(700, 660));
		shot("03-floor-editor");
		click(editor, "saveFloor");
		check(map->currentIndex() == MapWidget::OverviewPage, "этаж сохранён, открыта карта");

		auto overviewCanvas = canvasOf<FloorCanvas>(overview);
		auto roomCallout = find<QWidget>(overview, "roomCallout");
		check(roomCallout->isVisibleTo(overview) == false, "пока кабинет не выбран, карточки нет");
		QKeyEvent right(QEvent::KeyPress, Qt::Key_Right, Qt::NoModifier);
		QApplication::sendEvent(overviewCanvas, &right);
		check(overviewCanvas->selected() == 0 && roomCallout->isVisibleTo(overview), "кабинет выбирается и с клавиатуры");
		overviewCanvas->setSelected(1);
		check(overviewCanvas->rect().contains(roomCallout->geometry()), "карточка кабинета у края внутри плана");
		overviewCanvas->setSelected(0);
		wait(100);
		check(find<QLabel>(overview, "roomSummary")->text().contains(QStringLiteral("6 в сети")) &&
			  overviewCanvas->rect().contains(roomCallout->geometry()), "в карточке статусы выбранного кабинета");
		shot("01-floor-map");

		// переименование и удаление прямо на карте
		const auto answer = [](const std::function<void(QDialog*)>& reply) {
			QTimer::singleShot(300, qApp, [reply]() {
				if (auto dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget()))
				{
					reply(dialog);
				}
				else
				{
					check(false, "ожидалось модальное окно");
				}
			});
		};
		const auto typeName = [&answer](const QString& name) {
			answer([name](QDialog* dialog) {
				dialog->findChild<QLineEdit*>()->setText(name);
				dialog->accept();
			});
		};
		auto floors = find<QComboBox>(overview, "floorBox");
		const auto floorName = floors->currentText();
		const auto floorCount = floors->count();
		answer([&shots](QDialog* dialog) {
			const auto save = find<QPushButton>(dialog, "saveInput");
			const auto cancel = find<QPushButton>(dialog, "cancelInput");
			check(save->text() == QStringLiteral("Сохранить") && cancel->text() == QStringLiteral("Отмена") &&
				  save->x() > cancel->x(), "в переименовании явные действия в привычном порядке");
			dialog->grab().save(shots + QStringLiteral("/w-input.png"));
			dialog->findChild<QLineEdit*>()->setText(QStringLiteral("Корпус Б"));
			save->click();
		});
		click(overview, "renameOverviewFloor");
		wait(600);
		check(floors->currentText() == QStringLiteral("Корпус Б") &&
			  FloorPlan::fromJson(master.userConfig().floorPlan()).floors.value(0).name == QStringLiteral("Корпус Б"),
			  "этаж переименован на карте и записан");
		typeName(floorName);
		click(overview, "renameOverviewFloor");
		wait(600);
		typeName(QStringLiteral("Временный"));
		floors->setCurrentIndex(floorCount - 1);
		Q_EMIT floors->activated(floorCount - 1);
		wait(600);
		click(editor, "editorBack");
		check(map->currentIndex() == MapWidget::OverviewPage && floors->currentText() == QStringLiteral("Временный"),
			  "добавлен второй этаж");
		answer([&shots](QDialog* dialog) {
			const auto cancel = find<QPushButton>(dialog, "cancelConfirmation");
			const auto confirm = find<QPushButton>(dialog, "confirmAction");
			check(cancel->isDefault() && cancel->x() < confirm->x() &&
				  confirm->property("kind").toString() == QStringLiteral("destructive"),
				  "удаление этажа выделено как опасное, по умолчанию — отмена");
			const auto screenshot = dialog->grab();
			const auto image = screenshot.toImage();
			check(image.pixelColor(image.width() - 3, image.height() - 3) == MapTheme::Surface,
				  "окно, открытое на карте, имеет белый непрозрачный фон");
			screenshot.save(shots + QStringLiteral("/w-delete-floor.png"));
			cancel->click();
		});
		click(overview, "deleteOverviewFloor");
		wait(600);
		check(floors->count() == floorCount + 1, "без подтверждения этаж остаётся");
		answer([](QDialog* dialog) { find<QPushButton>(dialog, "confirmAction")->click(); });
		click(overview, "deleteOverviewFloor");
		wait(600);
		check(floors->count() == floorCount && floors->currentText() == floorName &&
			  FloorPlan::fromJson(master.userConfig().floorPlan()).floors.size() == 1, "этаж удалён с карты");
		overviewCanvas->setSelected(0);
		wait(100);

		// этаж -> кабинет
		const auto floorConnection = data->controlInterface(fixedUid(1));
		click(overview, "openRoom");
		check(floorConnection && data->controlInterface(fixedUid(1)) && data->controlInterface(fixedUid(1)) != floorConnection,
			  "для миниатюр открывается новое соединение с кадрами");
		check(map->currentIndex() == MapWidget::RoomPage, "«Открыть кабинет» ведёт к миниатюрам");

		// расстановка
		click(roomPage, "editPlacement");
		check(map->currentIndex() == MapWidget::PlacementPage, "открыт редактор расстановки");
		auto roomCanvas = canvasOf<RoomCanvas>(placement);
		auto unplaced = find<QListWidget>(placement, "unplaced");
		check(unplaced->count() == 8, "все компьютеры сначала в списке неразмещённых");

		const QPointF places[] = {{100, 150}, {275, 150}, {450, 150}, {625, 150}, {800, 150}, {800, 325}, {800, 500}};
		for (int i = 0; i < 7; ++i)
		{
			QMimeData mime;
			mime.setData(QLatin1String(RoomCanvas::ComputerMimeType), fixedUid(i + 1).toString().toLatin1());
			const auto point = roomCanvas->toWidget(places[i]);
			QDragEnterEvent enter(point.toPoint(), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
			QApplication::sendEvent(roomCanvas, &enter);
			QDropEvent drop(point, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
			QApplication::sendEvent(roomCanvas, &drop);
		}
		check(unplaced->count() == 1, "перетащенные из списка компьютеры встали на план");

		check(find<QWidget>(placement, "seatBox")->isVisibleTo(placement) == false || roomCanvas->hasSelection(),
			  "действия стола показаны только по выбору");
		click(placement, "deskTool");
		mouse(roomCanvas, QEvent::MouseButtonPress, roomCanvas->toWidget({800, 650}));
		mouse(roomCanvas, QEvent::MouseButtonRelease, roomCanvas->toWidget({800, 650}));
		click(placement, "placementSelect");
		drag(roomCanvas, roomCanvas->toWidget({800, 500}), roomCanvas->toWidget({600, 500}));
		click(placement, "rotate");
		drag(roomCanvas, roomCanvas->toWidget({625, 150}), roomCanvas->toWidget({625, 150}));
		check(roomCanvas->selectedComputer() == fixedUid(4), "компьютер выбирается на плане");
		shot("04-computer-placement");
		check(find<QWidget>(placement, "seatBox")->isVisibleTo(placement), "у выбранного ПК есть поворот и удаление");
		click(placement, "savePlacement");
		check(map->currentIndex() == MapWidget::RoomPage, "расстановка сохранена");

		// «Отмена» ничего не меняет
		const auto savedPlan = master.userConfig().floorPlan();
		click(roomPage, "editPlacement");
		roomCanvas->selectComputer(fixedUid(1));
		click(placement, "removeSeat");
		check(unplaced->count() == 2, "компьютер убран с плана в редакторе");
		click(placement, "placementCancel");
		check(map->currentIndex() == MapWidget::RoomPage && master.userConfig().floorPlan() == savedPlan,
			  "«Отмена» не сохраняет изменения");

		// кабинет и удалённый доступ
		auto view = canvasOf<RoomCanvas>(roomPage);
		view->selectComputer(fixedUid(7));
		wait(100);
		check(find<QPushButton>(roomPage, "viewScreen")->isEnabled() == false, "для ПК не в сети просмотр недоступен");
		auto computerCallout = find<QWidget>(roomPage, "computerCallout");
		// у каждого из восьми ПК, в том числе у краёв, кнопки остаются на виду
		const auto calloutsInside = [view, computerCallout]() {
			bool inside = true;
			for (int i = 1; i <= 8; ++i)
			{
				view->selectComputer(fixedUid(i));
				inside = inside && computerCallout->isVisibleTo(view) && view->rect().contains(computerCallout->geometry()) &&
						 computerCallout->geometry().intersects(view->selectedRect().toRect().adjusted(8, 8, -8, -8)) == false;
			}
			return inside;
		};
		check(calloutsInside(), "карточка ПК не выходит за план и не закрывает свой ПК");
		window->resize(1366, 728);
		wait(300);
		check(calloutsInside(), "и в маленьком окне");
		view->selectComputer(fixedUid(5));
		shot("small-room-edge");
		window->resize(1586, 958);
		view->selectComputer({});
		check(computerCallout->isVisibleTo(roomPage) == false, "без выбора карточки нет");
		view->selectComputer(fixedUid(4));
		wait(100);
		check(find<QPushButton>(roomPage, "viewScreen")->isEnabled(), "для ПК в сети просмотр доступен");
		shot("02-classroom");

		const auto selection = master.selectedComputerControlInterfaces();
		check(selection.size() == 1 && selection.first()->computer().networkObjectUid() == fixedUid(4),
			  "Veyon считает выбранным именно ПК с карты");

		const auto before = QApplication::topLevelWidgets();
		click(roomPage, "viewScreen");
		wait(800);
		bool opened = false;
		const auto after = QApplication::topLevelWidgets();
		for (auto widget : after)
		{
			if (before.contains(widget) == false && widget->windowTitle().contains(QStringLiteral("ПК-04")))
			{
				std::printf("      окно: %s\n", widget->windowTitle().toUtf8().constData());
				opened = true;
				widget->close();
			}
		}
		check(opened, "«Просмотр экрана» открывает окно выбранного ПК");

		click(roomPage, "roomBack");
		check(map->currentIndex() == MapWidget::OverviewPage, "из кабинета возврат на этаж");

		checkComputersPage(master, window, shot);
		checkDialogs(master, window, settings, shots);
		checkRoomCommands(master, window, shot);
		checkOtherWindows(master, window, settings, shots);
		checkSettingsPage(master, window, shot);
		checkSettingsFeatures(master, window, settings);
		// новая вкладка открывается настоящим пунктом боковой панели
		{
			auto item = find<QPushButton>(shell, "nav3");
			check(item->accessibleName() == QStringLiteral("Android-устройства"), "в боковой панели есть «Android-устройства»");
			item->click();
			wait(500);
			auto boards = shell->findChild<BoardsPage*>();
			check(boards && boards->isVisible() && item->isChecked(), "пункт открывает страницу «Android-устройства»");
			check(find<QLabel>(boards, "boardsEmpty")->isVisible() || boards->cardCount() > 0, "страница показывает список или пустое состояние");
			shot("boards-tab");
			find<QPushButton>(shell, "nav1")->click();
			wait(300);
			check(boards->isVisible() == false && find<QPushButton>(shell, "nav1")->isChecked(), "из «Android-устройств» можно уйти в «Компьютеры»");
		}
		shot("settings-all");
		window->resize(1366, 728);
		shot("small-settings");
		window->resize(1586, 958);
		shell->showSection(MasterShell::MapSection);

		// узкий экран ноутбука
		const auto minimum = window->minimumSizeHint();
		std::printf("      минимальный размер окна: %dx%d\n", minimum.width(), minimum.height());
		check(minimum.width() <= 1366 && minimum.height() <= 728, "окно помещается на экране 1366x768");
		window->resize(1366, 728);
		map->showRoom(fixedUid(604), fixedUid(4));
		shot("small-room");
		map->editFloor();
		shot("small-editor");
		map->showOverview();
		window->resize(1586, 958);

		// эти значения должны пережить перезапуск; закрытие окна — обычный путь сохранения
		auto settingsPage = shell->findChild<QWidget*>(QStringLiteral("settingsPage"));
		find<QSlider>(settingsPage, "settingsSize")->setValue(260);
		find<QCheckBox>(settingsPage, "settingsPoweredOn")->click();
		find<QCheckBox>(settingsPage, "settingsWithUsers")->click();
		window->close();

		master.userConfig().flushStore();
		QFile saved(settings + QStringLiteral("/saved.json"));
		check(saved.open(QFile::WriteOnly), "эталон для перезапуска записан");
		saved.write(master.userConfig().floorPlan().toUtf8());
	}
	else
	{
		QFile saved(settings + QStringLiteral("/saved.json"));
		check(saved.open(QFile::ReadOnly), "эталон первого запуска найден");
		check(master.userConfig().floorPlan().toUtf8() == saved.readAll(), "после перезапуска настройки схем те же");

		const auto plan = FloorPlan::fromJson(master.userConfig().floorPlan());
		check(plan.floors.size() == 1 && plan.floors[0].rooms.size() == 2, "этаж и два кабинета восстановлены");
		check(plan.floors.value(0).rooms.value(0).location == fixedUid(604) &&
			  plan.floors.value(0).rooms.value(0).number == QStringLiteral("604"), "связь с кабинетом Veyon восстановлена");
		check(qAbs(plan.floors.value(0).rooms.value(0).rect.height() - 140) < 3, "изменённые границы восстановлены");
		check(plan.floors.value(0).background.isEmpty() == false &&
			  (QFile::exists(SharedPlan::imageDirectory() + plan.floors.value(0).background) ||
			   // template: «другой ПК» - копия всей папки первого запуска, вместе с её общей папкой схем
			   QFile::exists(settings + QStringLiteral("/SharedPlan/FloorPlans/") + plan.floors.value(0).background)),
		  "подложка на месте (общая папка схем)");

		const auto layout = plan.rooms.value(fixedUid(604));
		check(layout.computers.size() == 7 && layout.desks.size() == 1, "расстановка кабинета восстановлена");
		check(layout.computers.value(fixedUid(7)).position == QPointF(600, 500) &&
			  layout.computers.value(fixedUid(7)).rotation == 90, "позиция и поворот ПК восстановлены");

		map->showRoom(fixedUid(604), fixedUid(1));
		shot("restored-room");
		auto roomPage = map->widget(MapWidget::RoomPage);
		check(find<QPushButton>(roomPage, "viewScreen")->isVisibleTo(roomPage), "разрешённый «Просмотр экрана» показан");
		check(find<QPushButton>(roomPage, "control")->isVisibleTo(roomPage) == false,
			  "«Управление», запрещённое в настройках Veyon, скрыто");
		check(find<QPushButton>(roomPage, "editPlacement")->isVisibleTo(roomPage) == false,
			  "преподаватель не видит «Настроить расстановку»");
		map->editPlacement(fixedUid(604));
		check(map->currentIndex() == MapWidget::RoomPage, "редактор расстановки преподавателю не открывается");
		map->showOverview();
		map->editFloor();
		check(map->currentIndex() == MapWidget::OverviewPage, "редактор этажа преподавателю не открывается");
		auto overview = map->widget(MapWidget::OverviewPage);
		check(find<QPushButton>(overview, "renameOverviewFloor")->isVisibleTo(overview) == false &&
			  find<QPushButton>(overview, "deleteOverviewFloor")->isVisibleTo(overview) == false,
			  "преподаватель не может переименовать или удалить этаж");
		shot("restored-floor");

		shell->showSection(MasterShell::SettingsSection);
		wait(300);
		auto settingsPage = shell->findChild<QWidget*>(QStringLiteral("settingsPage"));
		check(find<QWidget>(settingsPage, "configuratorBlock")->isVisibleTo(settingsPage) == false &&
			  find<QPushButton>(settingsPage, "reloadComputers")->isVisibleTo(settingsPage),
			  "преподаватель не видит Configurator, но может обновить список");
		check(find<QSlider>(settingsPage, "settingsSize")->value() == 260, "размер миниатюр восстановлен");
		click(settingsPage, "sectionList");
		check(find<QCheckBox>(settingsPage, "settingsPoweredOn")->isChecked() &&
			  find<QCheckBox>(settingsPage, "settingsWithUsers")->isChecked() &&
			  find<QCheckBox>(settingsPage, "settingsAutoSize")->isChecked() == false, "переключатели восстановлены");
		check(find<QPushButton>(shell->computers(), "computersFilters")->text().contains(QStringLiteral("· 2")) &&
			  shell->computers()->findChild<ComputerMonitoringWidget*>()->iconSize().width() == 260,
			  "«Компьютеры» открываются с теми же фильтрами и размером");
		check(settingsPage->findChild<QPushButton*>(QStringLiteral("importCsv")) == nullptr &&
			  settingsPage->findChild<QPushButton*>(QStringLiteral("loadPlans")) != nullptr &&
			  settingsPage->findChild<QPushButton*>(QStringLiteral("changePassword")) == nullptr &&
			  find<QPushButton>(settingsPage, "exportCsv")->isVisibleTo(settingsPage),
			  "преподавателю доступны экспорт и загрузка схем: без импорта списка и пароля");
		shot("restored-settings");

		shell->showSection(MasterShell::ComputersSection);
		wait(500);
		auto page = shell->computers();
		check(master.computerControlListModel().rowCount() == 8, "выбранный кабинет восстановлен после перезапуска");
		check(find<QPushButton>(page, "control")->isVisibleTo(page) == false, "запрещённое «Управление» скрыто и в «Компьютерах»");
		check(command(page, QStringLiteral("RemoteControl")) == nullptr, "запрещённой функции нет и в группах");
	}

	std::printf("ошибок: %d\n", failures);
	std::fflush(stdout);
	return failures ? 1 : 0;
}
