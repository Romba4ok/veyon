// Сбор файлов целиком: настоящий протокол и настоящий код ученического ПК (плагин filetransfer),
// вместо самого компьютера — тестовый VNC-сервер. Включается в mapcheck.cpp после viewercheck.h.

#pragma once

static void writeSample(const QString& path, qint64 size)
{
	QDir().mkpath(QFileInfo(path).path());
	QFile file(path);
	if (file.open(QFile::WriteOnly))
	{
		QByteArray data(int(size), 'x');
		file.write(data);
	}
}


// папка «ученика»; тестовый сервер читает только из неё
static void makeStudentFiles(const QString& root)
{
	const auto documents = root + QStringLiteral("/Documents/");
	writeSample(documents + QStringLiteral("Работа.docx"), 700 * 1024);	// несколько частей по 256 КБ
	writeSample(documents + QStringLiteral("Отчёт & план.pdf"), 40 * 1024);
	writeSample(documents + QStringLiteral("заметки.txt"), 10);
	writeSample(documents + QStringLiteral("~$Работа.docx"), 10);
	writeSample(documents + QStringLiteral("большой.docx"), 3 * 1024 * 1024);
	writeSample(documents + QStringLiteral("вложенная/код.py"), 100);
}


static void serveStudentFiles(FakeVnc& server, const QString& root)
{
	struct Student : VeyonWorkerInterface
	{
		QByteArray replies;
		bool sendFeatureMessageReply(const FeatureMessage& reply) override
		{
			QBuffer buffer(&replies);
			buffer.open(QBuffer::WriteOnly | QBuffer::Append);
			return reply.sendAsRfbMessage(&buffer);
		}
	};

	server.feature = [root](QTcpSocket* socket, QByteArray data) {
		QMetaObject::invokeMethod(qApp, [root, socket, data]() mutable {
			QBuffer buffer(&data);
			buffer.open(QBuffer::ReadOnly);
			FeatureMessage message;
			if (message.receive(&buffer) == false ||
				message.featureUid() != Feature::Uid(QStringLiteral("{5a14c971-e93c-457f-97a0-0b8f1058a58e}")))
			{
				return;
			}
			// InitFileCollection: исходная папка всегда внутри папки «ученика»
			if (message.command<int>() == 6)
			{
				const auto source = message.argument(8).toString();
				// полный путь ученический ПК сравнивает буквально, поэтому с родными разделителями
				message.addArgument(8, QDir::toNativeSeparators(root + QLatin1Char('/') +
					(QDir::isRelativePath(source) && source.isEmpty() == false ? source : QStringLiteral("Documents"))));
			}
			Student student;
			VeyonCore::featureManager().handleFeatureMessage(student, message);
			QMetaObject::invokeMethod(socket, [socket, replies = student.replies]() { socket->write(replies); });
		});
	};
}


static void defineCollectComputers(int port)
{
	QJsonArray objects{QJsonObject{{QStringLiteral("Type"), 2}, {QStringLiteral("Uid"), fixedUid(604).toString()},
								   {QStringLiteral("Name"), QStringLiteral("Кабинет 604")}}};
	for (int number : {4, 5, 6})
	{
		objects.append(QJsonObject{{QStringLiteral("Type"), 3}, {QStringLiteral("Uid"), fixedUid(number).toString()},
								   {QStringLiteral("Name"), QStringLiteral("ПК-0%1").arg(number)},
								   {QStringLiteral("ParentUid"), fixedUid(604).toString()},
								   // у ПК-06 никто не отвечает
								   {QStringLiteral("HostAddress"), QStringLiteral("127.0.0.1:%1").arg(number == 6 ? 1 : port)}});
	}
	VeyonCore::config().setValue(QStringLiteral("NetworkObjects"), objects, QStringLiteral("BuiltinDirectory"));
}


static void checkCollectOptions()
{
	QString invalid;
	check(CollectOptions::parseExtensions(QStringLiteral(".DocX, *.pdf;py c++ tar.gz")) ==
			  QStringList({"docx", "pdf", "py", "c++", "tar.gz"}), "расширения читаются в любой записи");
	check(CollectOptions::parseExtensions(QStringLiteral("pdf ../x"), &invalid).isEmpty() && invalid == QStringLiteral("../x"),
		  "путь вместо расширения не принимается");

	CollectOptions options;
	options.extensions = {QStringLiteral("doc")};
	check(options.accepts(QStringLiteral("a.DOC"), 1) && options.accepts(QStringLiteral("a.docx"), 1) == false,
		  "расширение сравнивается точно");
	check(options.accepts(QStringLiteral("папка/a.doc"), 1) == false, "без вложенных папок файл из подпапки не берётся");
	options.recursive = true;
	options.maximumFileSize = 10;
	check(options.accepts(QStringLiteral("папка/a.doc"), 10) && options.accepts(QStringLiteral("a.doc"), 11) == false &&
		  options.accepts(QStringLiteral("~$a.doc"), 1) == false, "размер и временные файлы");
	options.keepStructure = false;
	check(options.relativePath(options.folder(QStringLiteral("604"), QStringLiteral("ПК")), QStringLiteral("x\\y.doc")) ==
			  QStringLiteral("ПК/y.doc"), "без структуры остаётся только имя");
	options.layout = CollectOptions::Layout::PerRoomAndComputer;
	options.keepStructure = true;
	check(options.relativePath(options.folder(QStringLiteral("604"), QStringLiteral("ПК")), QStringLiteral("x/y.doc")) ==
			  QStringLiteral("604/ПК/x/y.doc"), "кабинет, компьютер, подпапка");
	const auto pattern = QRegularExpression(options.studentPattern(), QRegularExpression::CaseInsensitiveOption);
	check(pattern.match(QStringLiteral("a.Doc")).hasMatch() && pattern.match(QStringLiteral("a.docx")).hasMatch() == false &&
		  options.studentPattern().contains(QLatin1Char(' ')) == false, "фильтр для ученического ПК");
}


static QDialog* collectWindow(const char* child)
{
	const auto widgets = QApplication::allWidgets();
	for (auto widget : widgets)
	{
		auto dialog = qobject_cast<QDialog*>(widget);
		if (dialog && dialog->isVisible() && dialog->objectName() == QStringLiteral("commandDialog") &&
			dialog->findChild<QWidget*>(QLatin1String(child)))
		{
			return dialog;
		}
	}
	return nullptr;
}


static int checkCollect(VeyonMaster& master, MainWindow* window, const QString& settings, const QString& shots)
{
	checkCollectOptions();

	auto shell = window->shell();
	shell->showSection(MasterShell::ComputersSection);
	auto page = shell->computers();
	auto rooms = find<QComboBox>(page, "computersRoom");
	rooms->setCurrentIndex(rooms->findData(fixedUid(604)));
	Q_EMIT rooms->activated(rooms->currentIndex());
	wait(4000);
	auto view = page->findChild<ComputerMonitoringWidget*>();
	view->selectAll();
	wait(300);
	const auto computers = view->selectedComputerControlInterfaces();
	check(computers.size() == 3, "выбраны три компьютера");
	for (const auto& computer : computers)
	{
		if (computer->computerName() != QStringLiteral("ПК-06"))
		{
			computer->setUserInformation(QStringLiteral("student"), {});
		}
	}

	const auto destination = settings + QStringLiteral("/Работы группы");
	const auto open = [&]() {
		command(page, QStringLiteral("FileCollect"))->trigger();
		wait(600);
		return collectWindow("destination");
	};
	const auto waitResult = []() {
		for (int i = 0; i < 150; ++i)
		{
			wait(200);
			auto progress = collectWindow("collections");
			if (progress && find<QPushButton>(progress, "stopCollect")->isVisibleTo(progress) == false)
			{
				return progress;
			}
		}
		check(false, "сбор не закончился за 30 секунд");
		return collectWindow("collections");
	};
	const auto files = [&destination]() {
		QStringList result;
		QDirIterator it(destination, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
		while (it.hasNext())
		{
			result.append(QDir(destination).relativeFilePath(it.next()));
		}
		result.sort();
		return result;
	};

	auto dialog = open();
	auto run = find<QPushButton>(dialog, "runCommand");
	check(dialog->focusWidget() && dialog->focusWidget()->objectName().startsWith(QStringLiteral("source")),
		  "фокус сразу на выбранной папке");
	find<QLineEdit>(dialog, "destination")->setText(QDir::toNativeSeparators(destination));
	check(!find<QComboBox>(dialog, "collectLayout")->isVisibleTo(dialog) &&
		  !find<QLabel>(dialog, "preview")->isVisibleTo(dialog), "организация и предпросмотр изначально свёрнуты");
	click(dialog, "collectOrganization");
	click(dialog, "collectPreview");
	wait(500);
	check(run->isEnabled() && run->text() == QStringLiteral("Собрать файлы с 2 ПК"), "в кнопке число доступных ПК");
	check(find<QLabel>(dialog, "target")->text().contains(QStringLiteral("доступно: 2 · недоступно: 1")), "видно, сколько ПК доступно");
	check(find<QLabel>(dialog, "destinationNote")->text().contains(QStringLiteral("будет создана")), "про новую папку сказано");

	find<QLineEdit>(dialog, "pattern")->setText(QStringLiteral("..\\x"));
	check(run->isEnabled() == false && find<QLabel>(dialog, "summary")->text().contains(QStringLiteral("Не похоже")),
		  "с неверным расширением запуск закрыт и объяснён");
	find<QLineEdit>(dialog, "pattern")->clear();
	click(dialog, "source3");
	check(run->isEnabled() == false, "без своей папки запуск закрыт");
	click(dialog, "source1");
	check(run->isEnabled(), "«Документы» выбираются одним щелчком");
	writeSample(settings + QStringLiteral("/файл"), 1);
	find<QLineEdit>(dialog, "destination")->setText(settings + QStringLiteral("/файл/внутри"));
	wait(500);
	check(run->isEnabled() == false && find<QLabel>(dialog, "destinationError")->isVisibleTo(dialog), "файл вместо папки не годится");
	find<QLineEdit>(dialog, "destination")->setText(QDir::toNativeSeparators(destination));
	find<QLineEdit>(dialog, "collectName")->setText(QStringLiteral("..\\побег"));
	wait(500);
	check(run->isEnabled() == false, "название сбора не уводит из папки назначения");
	find<QLineEdit>(dialog, "collectName")->clear();

	// «Документы» и «Программный код», подпапки, ограничение размера
	click(dialog, "category1");
	click(dialog, "category6");
	click(dialog, "collectOptions");
	wait(500);
	find<QCheckBox>(dialog, "recursive")->setChecked(true);
	find<QCheckBox>(dialog, "sizeLimit")->setChecked(true);
	find<QSpinBox>(dialog, "sizeLimitValue")->setValue(1);
	wait(500);
	check(find<QCheckBox>(dialog, "recursive")->isVisibleTo(dialog) &&
		  (find<QScrollArea>(dialog, "collectScroll")->verticalScrollBar()->maximum() == 0 ||
		   dialog->height() >= dialog->screen()->availableGeometry().height() - 48),
		  "раскрытые параметры видны целиком, пока окно помещается на экране");
	check(find<QLabel>(dialog, "preview")->text().contains(QStringLiteral("ПК-04/")), "в примере настоящие имена ПК");
	check(find<QScrollArea>(dialog, "collectScroll")->horizontalScrollBar()->maximum() == 0, "нет горизонтальной прокрутки");
	dialog->grab().save(shots + QStringLiteral("/17-collect-options.png"));
	run->click();
	wait(300);

	auto progress = waitResult();
	const QStringList expected{"ПК-04/Отчёт & план.pdf", "ПК-04/Работа.docx", "ПК-04/вложенная/код.py", "ПК-04/заметки.txt",
							   "ПК-05/Отчёт & план.pdf", "ПК-05/Работа.docx", "ПК-05/вложенная/код.py", "ПК-05/заметки.txt"};
	check(files() == expected, "получены только подходящие файлы, у каждого ПК своя папка");
	check(QFileInfo(destination + QStringLiteral("/ПК-04/Работа.docx")).size() == 700 * 1024, "большой файл пришёл целиком");
	check(progress->windowTitle() == QStringLiteral("Собраны не все файлы"), "с недоступным ПК это не успех");
	check(find<QPushButton>(progress, "retryCollect")->text() == QStringLiteral("Повторить для 1 ПК"), "можно повторить для неудачных");
	check(find<QLabel>(progress, "collectStats")->text().startsWith(QStringLiteral("Обработано ПК: 3 из 3 · файлов: 8")), "итог по числам");
	progress->grab().save(shots + QStringLiteral("/17-collect-result.png"));
	click(progress, "retryCollect");
	wait(300);
	check(files() == expected, "повтор для недоступного ПК ничего не портит");
	click(progress, "cancelCommand");
	wait(300);
	check(collectWindow("collections") == nullptr, "«Закрыть» закрывает итог");

	// всё в одну папку: два ПК с одинаковыми именами и прежние файлы не затираются
	for (const auto conflict : {0, 1, 2})
	{
		QDir(destination).removeRecursively();
		writeSample(destination + QStringLiteral("/заметки.txt"), 3);
		dialog = open();
		find<QLineEdit>(dialog, "destination")->setText(QDir::toNativeSeparators(destination));
		find<QLineEdit>(dialog, "pattern")->setText(QStringLiteral("txt"));
		find<QComboBox>(dialog, "collectLayout")->setCurrentIndex(2);
		find<QComboBox>(dialog, "conflict")->setCurrentIndex(conflict);
		wait(500);
		check(find<QCheckBox>(dialog, "recursive")->isChecked() == false, "дополнительные параметры не запоминаются тайком");
		find<QPushButton>(dialog, "runCommand")->click();
		wait(300);
		progress = waitResult();
		const auto size = QFileInfo(destination + QStringLiteral("/заметки.txt")).size();
		if (conflict == 0)
		{
			check(files() == QStringList({"заметки (2).txt", "заметки (3).txt", "заметки.txt"}) && size == 3,
				  "по умолчанию новые файлы переименованы, прежний цел");
		}
		else if (conflict == 1)
		{
			check(files() == QStringList({"заметки.txt"}) && size == 3, "«Не брать новый»: прежний файл цел");
		}
		else
		{
			check(files() == QStringList({"заметки (2).txt", "заметки.txt"}) && size == 10 &&
					  QFileInfo(destination + QStringLiteral("/заметки (2).txt")).size() == 10,
				  "«Заменить» меняет прежний файл, но работа второго ПК не затирает работу первого");
		}
		click(progress, "cancelCommand");
		wait(300);
	}

	// окно можно скрыть и вернуть, смена кабинета сбор не обрывает
	QDir(destination).removeRecursively();
	dialog = open();
	find<QLineEdit>(dialog, "destination")->setText(QDir::toNativeSeparators(destination));
	wait(500);
	find<QPushButton>(dialog, "runCommand")->click();
	progress = collectWindow("collections");
	click(progress, "cancelCommand");
	check(progress->isVisible() == false, "«Скрыть окно» прячет ход сбора");
	for (const auto& computer : computers)
	{
		VeyonCore::featureManager().stopFeature(master, VeyonCore::featureManager().feature(
			Feature::Uid(QStringLiteral("{5a14c971-e93c-457f-97a0-0b8f1058a58e}"))), {computer});
	}
	progress = waitResult();
	check(QFileInfo(destination + QStringLiteral("/ПК-05/большой.docx")).size() == 3 * 1024 * 1024,
		  "скрытый сбор дошёл до конца, окно вернулось");
	click(progress, "cancelCommand");

	std::printf("ошибок: %d\n", failures);
	std::fflush(stdout);
	return failures ? 1 : 0;
}
