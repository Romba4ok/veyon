// SPDX-License-Identifier: GPL-2.0-or-later
// Проверка на настоящих ПК: mapcheck real <папка настроек> <файл с именами ПК> <папка снимков>.
// Соединяется ключом преподавателя, открывает те же окна, что Master, и нажимает в них те же кнопки.
// Шаги — в переменной REAL_STEPS через «&»:
//   wait=сек, feature=Имя, set=объект:значение, click=объект, pick=список:часть строки, row=список:номер,
//   grab=имя (снимки окон), dump (тексты окон), shot=имя (экраны ПК), allow (открыть WinRM этому ПК),
//   programs, block=сайты|программы, unblock, exam=адрес|программы, examstop, state
// Команды получают только ПК из файла.

#include <QNetworkInterface>

static int checkReal(VeyonMaster& master, const QString& hostsFile, const QString& shots)
{
	QStringList hosts;
	QFile file(hostsFile);
	if (file.open(QFile::ReadOnly))
	{
		const auto lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
		for (const auto& line : lines)
		{
			if (line.trimmed().isEmpty() == false)
			{
				hosts.append(line.trimmed());
			}
		}
	}

	ComputerControlInterfaceList computers;
	for (const auto& host : std::as_const(hosts))
	{
		Computer computer(QUuid::createUuid(), host);
		computer.setHostAddress(host);
		auto controlInterface = ComputerControlInterface::Pointer::create(computer);
		controlInterface->start({}, ComputerControlInterface::UpdateMode::Monitoring);
		computers.append(controlInterface);
	}

	const auto connected = [&computers]() {
		int count = 0;
		for (const auto& computer : std::as_const(computers))
		{
			count += computer->state() == ComputerControlInterface::State::Connected ? 1 : 0;
		}
		return count;
	};
	QElapsedTimer limit;
	limit.start();
	while (connected() < computers.size() && limit.elapsed() < 25000)
	{
		wait(300);
	}
	// пользователь и список функций приходят чуть позже соединения
	wait(2000);
	std::printf("соединились %d из %d\n", connected(), int(computers.size()));
	for (const auto& computer : std::as_const(computers))
	{
		if (computer->state() != ComputerControlInterface::State::Connected)
		{
			std::printf("нет связи: %s (состояние %d)\n", qPrintable(computer->computerName()), int(computer->state()));
		}
	}

	QObject* lab = nullptr;
	for (auto object : VeyonCore::pluginManager().pluginObjects())
	{
		if (object->inherits("LabPlugin"))
		{
			lab = object;
		}
	}
	const auto featureByName = [&master](const QString& name) {
		for (const auto& feature : master.features())
		{
			if (feature.name() == name)
			{
				return feature;
			}
		}
		return Feature{};
	};
	const auto windows = []() {
		QList<QWidget*> result;
		const auto widgets = qApp->topLevelWidgets();
		for (auto widget : widgets)
		{
			if (widget->isVisible() && qobject_cast<QMainWindow*>(widget) == nullptr && qobject_cast<QMenu*>(widget) == nullptr)
			{
				result.append(widget);
			}
		}
		return result;
	};
	const auto find = [&windows](const QString& name) -> QWidget* {
		const auto all = windows();
		for (auto window : all)
		{
			const auto matches = window->findChildren<QWidget*>(name);
			for (auto widget : matches)
			{
				if (widget->isVisibleTo(window))
				{
					return widget;
				}
			}
		}
		return nullptr;
	};

	QHash<QString, int> answers;
	QObject receiver;
	QTimer examHeartbeat;
	FeatureMessage examMessage;
	const Feature::Uid examUid(QStringLiteral("8c2c7a4e-33a4-4a8f-9b53-0a2f4a8f6c04"));
	const auto sendAll = [&computers](const FeatureMessage& message) {
		for (const auto& computer : std::as_const(computers))
		{
			computer->sendFeatureMessage(message);
		}
	};
	QObject::connect(&examHeartbeat, &QTimer::timeout, &receiver, [&]() { sendAll(examMessage); });

	const auto steps = qEnvironmentVariable("REAL_STEPS").split(QLatin1Char('&'), Qt::SkipEmptyParts);
	QEventLoop finished;
	std::function<void(int)> run = [&](int index) {
		if (index >= steps.size())
		{
			finished.quit();
			return;
		}
		const auto& step = steps[index];
		const auto name = step.section(QLatin1Char('='), 0, 0);
		const auto value = step.section(QLatin1Char('='), 1);
		auto pause = 300;
		const auto next = [&run, index](int delay) {
			QTimer::singleShot(delay, qApp, [&run, index]() { run(index + 1); });
		};

		if (name == QStringLiteral("feature"))
		{
			const auto feature = featureByName(value);
			std::printf("feature %s: %s\n", qPrintable(value), feature.isValid() ? "запуск" : "НЕТ ТАКОЙ");
			// окно с exec() не возвращается до закрытия, поэтому следующий шаг ставится заранее
			next(1500);
			if (feature.isValid())
			{
				VeyonCore::featureManager().startFeature(master, feature, computers);
			}
			return;
		}
		if (name == QStringLiteral("wait"))
		{
			pause = int(value.toDouble() * 1000);
		}
		else if (name == QStringLiteral("set") || name == QStringLiteral("click") || name == QStringLiteral("pick") ||
				 name == QStringLiteral("row"))
		{
			const auto object = value.section(QLatin1Char(':'), 0, 0);
			auto text = value.section(QLatin1Char(':'), 1);
			text.replace(QStringLiteral("\\n"), QStringLiteral("\n"));
			auto widget = find(object);
			bool done = false;
			if (widget == nullptr)
			{
			}
			else if (auto edit = qobject_cast<QLineEdit*>(widget); edit && name == QStringLiteral("set"))
			{
				edit->setText(text);
				done = true;
			}
			else if (auto plain = qobject_cast<QPlainTextEdit*>(widget); plain && name == QStringLiteral("set"))
			{
				plain->setPlainText(text);
				done = true;
			}
			else if (auto box = qobject_cast<QCheckBox*>(widget); box && name == QStringLiteral("set"))
			{
				box->setChecked(text == QStringLiteral("1"));
				done = true;
			}
			else if (auto combo = qobject_cast<QComboBox*>(widget); combo && name == QStringLiteral("set"))
			{
				const auto row = combo->findText(text, Qt::MatchContains);
				done = row >= 0;
				combo->setCurrentIndex(row);
			}
			else if (auto button = qobject_cast<QAbstractButton*>(widget); button && name == QStringLiteral("click"))
			{
				done = button->isEnabled();
				if (done)
				{
					next(700);
					std::printf("click %s\n", qPrintable(object));
					button->click();
					return;
				}
			}
			else if (auto list = qobject_cast<QListWidget*>(widget))
			{
				for (int row = 0; row < list->count() && done == false; ++row)
				{
					if (name == QStringLiteral("row") ? row == text.toInt()
													  : list->item(row)->text().contains(text, Qt::CaseInsensitive))
					{
						list->setCurrentRow(row);
						Q_EMIT list->itemClicked(list->item(row));
						done = true;
					}
				}
			}
			std::printf("%s %s: %s\n", qPrintable(name), qPrintable(object), done ? "ok" : "НЕ ВЫПОЛНЕНО");
		}
		else if (name == QStringLiteral("grab"))
		{
			int number = 0;
			const auto all = windows();
			for (auto window : all)
			{
				window->grab().save(QStringLiteral("%1/%2-%3.png").arg(shots, value).arg(number++));
			}
			std::printf("grab %s: окон %d\n", qPrintable(value), number);
		}
		else if (name == QStringLiteral("dump"))
		{
			const auto all = windows();
			for (auto window : all)
			{
				std::printf("-- окно %s «%s»\n", qPrintable(window->objectName()), qPrintable(window->windowTitle()));
				const auto labels = window->findChildren<QLabel*>();
				for (auto label : labels)
				{
					if (label->isVisibleTo(window) && label->text().isEmpty() == false && label->text().size() < 400)
					{
						std::printf("   %s\n", qPrintable(label->text().simplified()));
					}
				}
				const auto lists = window->findChildren<QListWidget*>();
				for (auto list : lists)
				{
					for (int row = 0; list->isVisibleTo(window) && row < std::min(list->count(), 40); ++row)
					{
						std::printf("   [%s %d] %s\n", qPrintable(list->objectName()), row,
									qPrintable(list->item(row)->text().simplified()));
					}
				}
				const auto tables = window->findChildren<QTableWidget*>();
				for (auto table : tables)
				{
					for (int row = 0; table->isVisibleTo(window) && row < std::min(table->rowCount(), 30); ++row)
					{
						QStringList cells;
						for (int column = 0; column < table->columnCount(); ++column)
						{
							cells.append(table->item(row, column) ? table->item(row, column)->text() : QString());
						}
						std::printf("   [%s %d] %s\n", qPrintable(table->objectName()), row,
									qPrintable(cells.join(QStringLiteral(" | ")).simplified()));
					}
				}
				const auto buttons = window->findChildren<QAbstractButton*>();
				QStringList names;
				for (auto button : buttons)
				{
					if (button->isVisibleTo(window) && button->objectName().isEmpty() == false)
					{
						names.append(button->objectName() + (button->isEnabled() ? QString() : QStringLiteral("(выкл)")));
					}
				}
				std::printf("   кнопки: %s\n", qPrintable(names.join(QStringLiteral(", "))));
			}
		}
		else if (name == QStringLiteral("shot"))
		{
			for (const auto& computer : std::as_const(computers))
			{
				const auto image = computer->scaledFramebuffer().isNull() ? computer->framebuffer()
																		  : computer->framebuffer();
				const auto saved = image.isNull() == false &&
					image.save(QStringLiteral("%1/%2-%3.png").arg(shots, value, computer->computerName()));
				std::printf("shot %s %s: %dx%d %s\n", qPrintable(value), qPrintable(computer->computerName()),
							image.width(), image.height(), saved ? "" : "нет экрана");
			}
		}
		else if (name == QStringLiteral("state"))
		{
			for (const auto& computer : std::as_const(computers))
			{
				QStringList active;
				const auto uids = computer->activeFeatures();
				for (const auto& uid : uids)
				{
					active.append(VeyonCore::featureManager().feature(uid).name());
				}
				std::printf("state %s: %d пользователь «%s» активно: %s\n", qPrintable(computer->computerName()),
							int(computer->state()), qPrintable(computer->userLoginName()),
							qPrintable(active.join(QStringLiteral(", "))));
			}
		}
		else if (name == QStringLiteral("allow"))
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
			// то же сообщение, что LabPlugin::allowManagement: команда AllowManagement, аргумент Addresses
			sendAll(FeatureMessage{featureByName(QStringLiteral("LabConsole")).uid(), FeatureMessage::Command(2)}.addArgument(1, addresses));
			std::printf("allow: отправлено %d ПК, свои адреса %s\n", int(computers.size()),
						qPrintable(addresses.join(QLatin1Char(' '))));
			pause = 3000;
		}
		else if (name == QStringLiteral("programs") && lab)
		{
			QObject::connect(lab, SIGNAL(programsListed(QString, QStringList)), master.mainWindow(), SLOT(update()));
			auto picker = new ProgramPicker(computers);
			picker->setAttribute(Qt::WA_DeleteOnClose);
			picker->show();
			pause = 8000;
		}
		else if (name == QStringLiteral("block") && lab)
		{
			QMetaObject::invokeMethod(lab, "blockLesson", Q_ARG(ComputerControlInterfaceList, computers),
									  Q_ARG(QStringList, value.section(QLatin1Char('|'), 0, 0).split(QLatin1Char(','), Qt::SkipEmptyParts)),
									  Q_ARG(QStringList, value.section(QLatin1Char('|'), 1).split(QLatin1Char(','), Qt::SkipEmptyParts)),
									  Q_ARG(int, 15), Q_ARG(bool, true));
		}
		else if (name == QStringLiteral("unblock") && lab)
		{
			QMetaObject::invokeMethod(lab, "unblockLesson", Q_ARG(ComputerControlInterfaceList, computers));
		}
		else if (name == QStringLiteral("exam"))
		{
			examMessage = FeatureMessage{examUid, FeatureMessage::Command(0)};
			examMessage.addArgument(0, value.section(QLatin1Char('|'), 0, 0))
				.addArgument(2, value.section(QLatin1Char('|'), 1).split(QLatin1Char(','), Qt::SkipEmptyParts));
			sendAll(examMessage);
			examHeartbeat.start(10000);
		}
		else if (name == QStringLiteral("examstop"))
		{
			examHeartbeat.stop();
			sendAll(FeatureMessage{examUid, FeatureMessage::Command(1)});
		}
		std::fflush(stdout);
		next(pause);
	};
	QTimer::singleShot(0, qApp, [&run]() { run(0); });
	finished.exec();

	for (auto& computer : computers)
	{
		computer->stop();
	}
	wait(500);
	return 0;
}
