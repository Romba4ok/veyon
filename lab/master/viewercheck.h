// Проверка окна удалённого просмотра. Включается в mapcheck.cpp после его вспомогательных функций.

#pragma once

// маленький VNC-сервер на 127.0.0.1: показывает картинку и считает дошедший до него ввод
struct FakeVnc
{
	std::atomic<int> keys{0};
	std::atomic<int> pointers{0};
	std::atomic<int> port{0};
	QThread thread;
	QTcpServer* server = new QTcpServer;
	QImage screen{1600, 900, QImage::Format_RGB32};
	// сообщения функций Veyon; задаётся до первого подключения
	std::function<void(QTcpSocket*, QByteArray)> feature;

	FakeVnc()
	{
		screen.fill(QColor(0xF4, 0xF6, 0xF8));
		QPainter painter(&screen);
		painter.fillRect(0, 0, 1600, 60, QColor(0x10, 0x7C, 0x41));
		painter.fillRect(0, 852, 1600, 48, QColor(0xDF, 0xE6, 0xEF));
		painter.setPen(Qt::white);
		painter.setFont(QFont(QStringLiteral("Segoe UI"), 18));
		painter.drawText(24, 40, QStringLiteral("Тестовый экран ученика"));
		painter.setPen(QColor(0xC9, 0xCD, 0xD4));
		for (int y = 110; y < 840; y += 40)
		{
			painter.drawLine(40, y, 1560, y);
		}

		server->moveToThread(&thread);
		QObject::connect(&thread, &QThread::finished, server, &QObject::deleteLater);
		QObject::connect(server, &QTcpServer::newConnection, server, [this]() { accept(); });
		thread.start();
		QMetaObject::invokeMethod(server, [this]() {
			server->listen(QHostAddress::LocalHost);
			port = server->serverPort();
		}, Qt::BlockingQueuedConnection);
	}

	~FakeVnc()
	{
		stop();
	}

	void stop()
	{
		thread.quit();
		thread.wait();
	}

	static void append16(QByteArray& data, quint16 value)
	{
		data.append(char(value >> 8)).append(char(value & 0xff));
	}

	void accept()
	{
		while (auto socket = server->nextPendingConnection())
		{
			socket->write("RFB 003.008\n");
			QObject::connect(socket, &QTcpSocket::readyRead, socket,
							 [this, socket, buffer = QByteArray(), stage = 0]() mutable {
				buffer += socket->readAll();
				while (buffer.isEmpty() == false)
				{
					if (stage == 0)
					{
						if (buffer.size() < 12)
						{
							return;
						}
						buffer.remove(0, 12);
						socket->write(QByteArray("\x01\x01", 2)); // один способ входа: без пароля
						stage = 1;
					}
					else if (stage == 1)
					{
						buffer.remove(0, 1);
						socket->write(QByteArray(4, '\0'));
						stage = 2;
					}
					else if (stage == 2)
					{
						buffer.remove(0, 1);
						QByteArray init;
						append16(init, quint16(screen.width()));
						append16(init, quint16(screen.height()));
						init.append(char(32)).append(char(24)).append(char(0)).append(char(1));
						append16(init, 255);
						append16(init, 255);
						append16(init, 255);
						init.append(char(16)).append(char(8)).append(char(0)).append(QByteArray(3, '\0'));
						init.append(QByteArray("\0\0\0\4demo", 8));
						socket->write(init);
						stage = 3;
					}
					else
					{
						const auto type = quint8(buffer[0]);
						const auto data = reinterpret_cast<const uchar*>(buffer.constData());
						qint64 size = 0;
						switch (type)
						{
						case 0: size = 20; break;
						case 2: size = buffer.size() < 4 ? 4 : 4 + 4 * qFromBigEndian<quint16>(data + 2); break;
						case 3: size = 10; break;
						case 4: size = 8; break;
						case 5: size = 6; break;
						case 6: size = buffer.size() < 8 ? 8 : 8 + qFromBigEndian<quint32>(data + 4); break;
						case 41: size = buffer.size() < 5 ? 5 : 5 + qFromBigEndian<quint32>(data + 1); break;
						default:
							std::printf("FAIL  тестовый сервер не знает сообщение %d\n", type);
							socket->abort();
							return;
						}
						if (buffer.size() < size)
						{
							return;
						}
						if (type == 3 && buffer[1] == 0)
						{
							QByteArray update(2, '\0');
							append16(update, 1);
							append16(update, 0);
							append16(update, 0);
							append16(update, quint16(screen.width()));
							append16(update, quint16(screen.height()));
							update.append(QByteArray(4, '\0'));
							update.append(reinterpret_cast<const char*>(screen.constBits()), screen.sizeInBytes());
							socket->write(update);
						}
						if (type == 41 && feature)
						{
							feature(socket, buffer.mid(1, size - 1));
						}
						keys += type == 4 ? 1 : 0;
						pointers += type == 5 ? 1 : 0;
						buffer.remove(0, size);
					}
				}
			});
		}
	}
};


static void defineViewerComputer(int port)
{
	const QJsonArray objects{
		QJsonObject{{QStringLiteral("Type"), 2}, {QStringLiteral("Uid"), fixedUid(604).toString()},
					{QStringLiteral("Name"), QStringLiteral("Кабинет 604")}},
		QJsonObject{{QStringLiteral("Type"), 3}, {QStringLiteral("Uid"), fixedUid(4).toString()},
					{QStringLiteral("Name"), QStringLiteral("ПК-04")}, {QStringLiteral("ParentUid"), fixedUid(604).toString()},
					{QStringLiteral("HostAddress"), QStringLiteral("127.0.0.1:%1").arg(port)}}};
	VeyonCore::config().setValue(QStringLiteral("NetworkObjects"), objects, QStringLiteral("BuiltinDirectory"));
}


static QWidget* viewerWindow()
{
	const auto widgets = QApplication::topLevelWidgets();
	for (auto widget : widgets)
	{
		if (widget->objectName() == QStringLiteral("remoteAccessWindow") && widget->isVisible())
		{
			return widget;
		}
	}
	return nullptr;
}


// окно убирается с экрана, чтобы проверка не перехватывала клавиатуру человека за компьютером
static QWidget* openViewer(QWidget* page, const char* button)
{
	click(page, button);
	auto window = viewerWindow();
	if (window == nullptr)
	{
		std::printf("FAIL  окно просмотра не открылось (%s)\n", button);
		std::exit(1);
	}
	window->hide();
	window->setAttribute(Qt::WA_DontShowOnScreen);
	window->show();
	wait(1500);
	return window;
}


// клавиша, щелчок, движение и колесо мыши — всё, что мог бы сделать преподаватель
static void sendInput(QWidget* view)
{
	const QPointF at(view->width() / 3.0, view->height() / 3.0);
	const auto global = view->mapToGlobal(at);
	QKeyEvent press(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier, QStringLiteral("a"));
	QKeyEvent release(QEvent::KeyRelease, Qt::Key_A, Qt::NoModifier, QStringLiteral("a"));
	QMouseEvent move(QEvent::MouseMove, at, global, Qt::NoButton, Qt::NoButton, Qt::NoModifier);
	QMouseEvent down(QEvent::MouseButtonPress, at, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
	QMouseEvent up(QEvent::MouseButtonRelease, at, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
	QWheelEvent wheel(at, global, {}, {0, 120}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
	for (QEvent* event : std::initializer_list<QEvent*>{&press, &release, &move, &down, &up, &wheel})
	{
		QApplication::sendEvent(view, event);
	}
	wait(700);
}


static void focus(QWidget* view, QEvent::Type type)
{
	QFocusEvent event(type, Qt::OtherFocusReason);
	QApplication::sendEvent(view, &event);
}


static int checkViewer(VeyonMaster& master, MainWindow* window, FakeVnc& server, const QString& settings, const QString& shots)
{
	auto shell = window->shell();
	auto map = shell->map();
	const auto taken = settings + QStringLiteral("/taken");
	VeyonCore::config().setScreenshotDirectory(taken);
	const auto input = [&server]() { return server.keys + server.pointers; };

	// из «Кабинета»
	shell->showSection(MasterShell::MapSection);
	map->showRoom(fixedUid(604), fixedUid(4));
	wait(3000);
	auto roomPage = map->widget(MapWidget::RoomPage);
	check(find<QPushButton>(roomPage, "viewScreen")->isEnabled(), "ПК тестового сервера в сети, просмотр доступен");
	auto viewer = openViewer(roomPage, "viewScreen");
	auto view = viewer->findChild<VncViewWidget*>();
	const auto text = [&viewer](const char* name) { return find<QLabel>(viewer, name)->text(); };
	const auto shown = [&viewer](const char* name) { return find<QWidget>(viewer, name)->isVisibleTo(viewer); };

	const auto action = [&viewer](const char* name) { return find<QAction>(viewer, name); };
	const auto remoteName = [&viewer]() { return find<QLabel>(viewer, "remoteName"); };
	check(text("connectionState") == QStringLiteral("Подключено"), "в панели настоящее состояние подключения");
	check(text("remoteName") == QStringLiteral("ПК-04") && remoteName()->toolTip() == QStringLiteral("Кабинет 604"),
		  "имя ПК в панели, кабинет в подсказке");
	check(viewer->windowTitle().startsWith(QStringLiteral("ПК-04 · Удалённый просмотр")), "заголовок окна");
	check(text("modeText") == QStringLiteral("Только просмотр") && view->viewOnly(), "из «Кабинета» открыт только просмотр");
	check(action("adminPassword")->isVisible() == false, "в просмотре пароль админа ввести нельзя");
	check(shown("takeControl") && action("shortcuts")->isVisible() == false && shown("screens") == false,
		  "есть «Взять управление», нет клавиш и выбора экрана");

	viewer->resize(1584, 960);
	wait(500);
	auto stage = view->parentWidget();
	std::printf("      минимальная ширина окна %d, экран %dx%d в области %dx%d\n", viewer->minimumSizeHint().width(),
				view->width(), view->height(), stage->width(), stage->height());
	check(viewer->minimumSizeHint().width() <= 1366, "окно помещается по ширине на 1366");
	check(stage->rect().contains(view->geometry()) && qAbs(view->width() * 900 - view->height() * 1600) <= 1600 &&
		  qAbs(view->geometry().center().x() - stage->rect().center().x()) <= 1,
		  "экран вписан в окно по центру с пропорциями");
	viewer->grab().save(shots + QStringLiteral("/09-remote-view.png"));
	viewer->resize(1200, 700);
	wait(500);
	check(stage->rect().contains(view->geometry()) && qAbs(view->width() * 900 - view->height() * 1600) <= 1600,
		  "после изменения окна пропорции сохраняются");

	sendInput(view);
	action("shortcuts")->menu()->actions().first()->trigger();
	focus(view, QEvent::FocusOut);
	focus(view, QEvent::FocusIn);
	sendInput(view);
	check(input() == 0, "в просмотре до компьютера не доходит ни мышь, ни клавиатура");

	click(viewer, "takeControl");
	check(text("modeText") == QStringLiteral("Управление") && view->viewOnly() == false && action("shortcuts")->isVisible() &&
		  viewer->windowTitle().contains(QStringLiteral("Удалённое управление")), "«Взять управление» меняет подпись и режим");
	sendInput(view);
	check(server.keys >= 2 && server.pointers >= 2, "в управлении ввод доходит");
	const int before = server.keys;
	action("shortcuts")->menu()->actions().first()->trigger();
	wait(500);
	check(server.keys >= before + 6, "сочетание клавиш отправляется");

	// настоящий сохранённый пароль пользователя проверка не трогает и не набирает
	const auto appData = qgetenv("APPDATA");
	QTemporaryDir passwords;
	qputenv("APPDATA", passwords.path().toLocal8Bit());

	const auto typePassword = action("adminPassword")->menu()->actions().first();
	const int beforePassword = server.keys;
	QTimer::singleShot(300, []() {
		if (auto dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget()))
		{
			dialog->setTextValue(QStringLiteral("Ab1я"));
			dialog->accept();
		}
	});
	typePassword->trigger();
	wait(500);
	check(server.keys == beforePassword + 10, "пароль админа набирается и подтверждается Enter");
	typePassword->trigger();
	wait(500);
	check(server.keys == beforePassword + 20, "второй раз пароль не спрашивается");
	action("adminPassword")->menu()->actions().last()->trigger();

	AdminCredential::save(QStringLiteral("admin"), QStringLiteral("Zz9"));
	const int beforeSaved = server.keys;
	typePassword->trigger();
	wait(500);
	check(server.keys == beforeSaved + 8, "пароль из «Настроек» вводится без окна ввода");
	qputenv("APPDATA", appData);
	viewer->grab().save(shots + QStringLiteral("/10-remote-control.png"));

	// выбор просмотра, пока экран не в фокусе: возврат фокуса не должен вернуть управление
	focus(view, QEvent::FocusOut);
	click(viewer, "takeControl");
	focus(view, QEvent::FocusIn);
	wait(500);
	server.keys = 0;
	server.pointers = 0;
	sendInput(view);
	check(view->viewOnly() && text("modeText") == QStringLiteral("Только просмотр") && input() == 0,
		  "после возврата к просмотру ввод снова закрыт");

	view->computerControlInterface()->setScreens({{1, QStringLiteral("DISPLAY1"), {0, 0, 800, 900}},
												  {2, QStringLiteral("DISPLAY2"), {800, 0, 800, 900}}});
	wait(300);
	check(shown("screens"), "при двух мониторах есть выбор экрана");
	auto screens = find<QPushButton>(viewer, "screens");
	screens->menu()->actions().last()->trigger();
	wait(300);
	check(view->viewport() == QRect(800, 0, 800, 900) && screens->text().contains(QStringLiteral("Экран 2")) &&
		  qAbs(view->width() * 900 - view->height() * 800) <= 900, "выбран второй монитор");
	viewer->grab().save(shots + QStringLiteral("/remote-screen2.png"));
	const auto connection = view->connection();
	click(viewer, "takeControl");
	click(viewer, "takeControl");
	check(view->viewport() == QRect(800, 0, 800, 900) && view->connection() == connection,
		  "переключение режима сохраняет монитор и подключение");
	QKeyEvent tab(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier);
	QApplication::sendEvent(view, &tab);
	wait(300);
	check(view->viewport().isNull() && screens->text().contains(QStringLiteral("Все экраны")), "Tab листает экраны по кругу");
	view->computerControlInterface()->setScreens({});
	wait(300);
	check(shown("screens") == false, "с одним монитором выбор скрыт");

	click(viewer, "fullScreen");
	wait(300);
	check(viewer->isFullScreen() && shown("connectionState") && shown("fullScreen"), "полный экран, панель с выходом остаётся");
	QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
	QApplication::sendEvent(view, &escape);
	wait(300);
	check(viewer->isFullScreen() == false && viewer->isVisible() && shown("connectionState"), "Esc выходит из полного экрана");
	click(viewer, "fullScreen");
	click(viewer, "fullScreen");
	wait(300);
	check(viewer->isFullScreen() == false, "кнопка тоже выходит из полного экрана");

	const auto files = [&taken]() { return QDir(taken).entryList(QDir::Files).size(); };
	const auto had = files();
	action("screenshot")->trigger();
	wait(500);
	check(files() == had + 1, "снимок сохранён в папку снимков Veyon");

	viewer->close();
	wait(500);
	check(viewerWindow() == nullptr && map->currentIndex() == MapWidget::RoomPage &&
		  master.selectedComputerControlInterfaces().size() == 1, "после закрытия «Кабинет» с тем же выбранным ПК");

	// из «Компьютеров»
	shell->showSection(MasterShell::ComputersSection);
	auto computers = shell->computers();
	auto rooms = find<QComboBox>(computers, "computersRoom");
	rooms->setCurrentIndex(rooms->findData(fixedUid(604)));
	Q_EMIT rooms->activated(rooms->currentIndex());
	wait(3000);
	auto grid = computers->findChild<ComputerMonitoringWidget*>();
	grid->selectionModel()->select(grid->model()->index(0, 0), QItemSelectionModel::ClearAndSelect);
	wait(300);
	viewer = openViewer(computers, "viewScreen");
	view = viewer->findChild<VncViewWidget*>();
	check(text("remoteName") == QStringLiteral("ПК-04") && view->viewOnly() && text("connectionState") == QStringLiteral("Подключено"), "из «Компьютеров» тоже только просмотр");
	viewer->close();
	wait(500);
	check(viewerWindow() == nullptr && grid->selectedComputerControlInterfaces().size() == 1,
		  "после закрытия «Компьютеры» с тем же выбором");

	// запрет управления в настройках Veyon
	VeyonCore::config().setDisabledFeatures({QStringLiteral("{ca00ad68-1709-4abe-85e2-48dff6ccf8a2}")});
	viewer = openViewer(computers, "viewScreen");
	view = viewer->findChild<VncViewWidget*>();
	check(viewer->findChild<QPushButton*>(QStringLiteral("takeControl")) == nullptr && view->viewOnly(),
		  "без права управления «Взять управление» нет");
	server.keys = 0;
	server.pointers = 0;
	sendInput(view);
	check(input() == 0, "и ввод закрыт");
	viewer->close();
	wait(500);
	VeyonCore::config().setDisabledFeatures({});

	viewer = openViewer(computers, "control");
	view = viewer->findChild<VncViewWidget*>();
	std::printf("      подпись: %s, без фокуса ввод закрыт: %d\n", text("modeText").toUtf8().constData(), view->viewOnly());
	// убранное с экрана окно не получает фокус само
	focus(view, QEvent::FocusIn);
	wait(200);
	server.keys = 0;
	server.pointers = 0;
	sendInput(view);
	check(text("modeText") == QStringLiteral("Управление") && view->viewOnly() == false && input() > 0,
		  "«Управление» открывает сразу управление");
	viewer->close();
	wait(500);

	// обрыв связи: окно остаётся, Esc его закрывает
	viewer = openViewer(computers, "viewScreen");
	view = viewer->findChild<VncViewWidget*>();
	server.stop();
	wait(4000);
	std::printf("      после обрыва: %s\n", text("connectionState").toUtf8().constData());
	check(viewerWindow() != nullptr && text("connectionState") != QStringLiteral("Подключено"), "обрыв связи виден в панели");
	QKeyEvent leave(QEvent::KeyRelease, Qt::Key_Escape, Qt::NoModifier);
	QApplication::sendEvent(view, &leave);
	wait(500);
	check(viewerWindow() == nullptr, "без связи Esc закрывает окно, как раньше");

	std::printf("ошибок: %d\n", failures);
	std::fflush(stdout);
	return failures ? 1 : 0;
}
