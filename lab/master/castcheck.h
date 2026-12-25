// Режим «cast»: окно «Показать мой экран» против настоящего caspian-host и имитации доски (tests/cast_test.py их
// поднимает и задаёт MAPCHECK_CAST_APPDATA). Оформление и сеть настоящие, на рабочий стол окна не выводятся
// (QT_QPA_PLATFORM=offscreen).

#pragma once

#include <QCheckBox>
#include <QElapsedTimer>
#include <QRegularExpression>
#include <QMouseEvent>
#include <QTreeWidget>

#include "BoardCastDialog.h"
#include "BoardConnectDialog.h"
#include "BoardHost.h"
#include "BoardLink.h"
#include "BoardScreenDialog.h"
#include "BoardShot.h"
#include "BoardsPage.h"
#include "MapTheme.h"

static int checkCast(const QString& shots)
{
	const auto data = qgetenv("MAPCHECK_CAST_APPDATA");
	if (data.isEmpty())
	{
		return 2;
	}
	qputenv("APPDATA", data);
	const auto step = [](const char* text) { fprintf(stderr, "cast: %s\n", text); fflush(stderr); };
	step("start");
	MapTheme::apply();
	step("theme");

	const auto wait = [](const std::function<bool()>& ready, int ms) {
		QElapsedTimer timer;
		timer.start();
		while (timer.elapsed() < ms && ready() == false)
		{
			QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
			QThread::msleep(10);
		}
		return ready();
	};

	BoardsPage page;
	step("page created");
	page.resize(1100, 720);
	page.show();
	wait([]() { return false; }, 500);
	page.grab().save(shots + QStringLiteral("/cast-page.png"));
	if (page.findChild<QPushButton*>(QStringLiteral("boardsCast")) == nullptr)
	{
		return 3;
	}

	step("page shot");
	BoardCastDialog dialog({QStringLiteral("board1")});
	dialog.show();
	step("dialog shown");
	const auto says = [&dialog](const QString& text) {
		for (const auto widget : dialog.findChildren<QLabel*>())
		{
			if (widget->text().contains(text))
			{
				return true;
			}
		}
		return false;
	};
	const auto start = dialog.findChild<QPushButton*>(QStringLiteral("castStart"));
	const auto stop = dialog.findChild<QPushButton*>(QStringLiteral("castStop"));

	// выбранная заранее доска включается сама
	if (wait([&]() { return says(QStringLiteral("Идёт показ")) && stop->isEnabled(); }, 20000) == false)
	{
		dialog.grab().save(shots + QStringLiteral("/cast-failed.png"));
		return 4;
	}
	dialog.grab().save(shots + QStringLiteral("/cast-live.png"));

	// управление ПК с доски включено всегда (24.12.2026): галочки «Управление ПК» в списке нет, у доски - «Экран доски»
	for (const auto box : dialog.findChildren<QCheckBox*>())
	{
		if (box->text() == QStringLiteral("Управление ПК"))
		{
			return 8;
		}
	}
	if (dialog.findChild<QPushButton*>(QStringLiteral("castScreen")) == nullptr)
	{
		return 9;
	}

	stop->click();
	if (wait([&]() { return says(QStringLiteral("Идёт показ")) == false && stop->isEnabled() == false; }, 15000) == false)
	{
		return 5;
	}

	// кнопкой «Показать» — снова, затем снимок причины у выключенной доски
	// пока идёт команда, кнопки выключены: нажатие раньше времени пропало бы
	wait([&]() { return start->isEnabled(); }, 15000);
	start->click();
	if (wait([&]() { return says(QStringLiteral("Идёт показ")) && stop->isEnabled(); }, 20000) == false)
	{
		dialog.grab().save(shots + QStringLiteral("/cast-failed.png"));
		fprintf(stderr, "cast: stop enabled %d\n", int(stop->isEnabled()));
		for (const auto widget : dialog.findChildren<QLabel*>())
		{
			fprintf(stderr, "cast: label [%s] visible %d\n", widget->text().toUtf8().constData(), int(widget->isVisible()));
		}
		return 6;
	}
	stop->click();
	wait([&]() { return stop->isEnabled() == false; }, 15000);
	qputenv("MAPCHECK_CAST_STEP", "off");
	QFile(shots + QStringLiteral("/agent-off")).open(QIODevice::WriteOnly);
	wait([]() { return false; }, 1500);
	wait([&]() { return start->isEnabled(); }, 15000);
	start->click();
	if (wait([&]() { return says(QStringLiteral("Доска отказала в соединении")) || says(QStringLiteral("Доска не отвечает")); }, 20000) == false)
	{
		dialog.grab().save(shots + QStringLiteral("/cast-failed.png"));
		fprintf(stderr, "cast: start enabled %d\n", int(start->isEnabled()));
		for (const auto widget : dialog.findChildren<QLabel*>())
		{
			fprintf(stderr, "cast: label [%s] visible %d\n", widget->text().toUtf8().constData(), int(widget->isVisible()));
		}
		return 7;
	}
	dialog.grab().save(shots + QStringLiteral("/cast-error.png"));
	dialog.hide();

	// версия только для показа (рядом лежит caspian-host.exe): страница «Трансляция» и подключение одним способом
	if (BoardHost::castOnly())
	{
		BoardCastPanel panel({}, true);
		panel.resize(1100, 720);
		panel.show();
		// галочка первой доски (не «выбрать все» общей панели сверху)
		const auto boardCheck = [&panel]() -> QCheckBox* {
			for (const auto box : panel.findChildren<QCheckBox*>())
			{
				if (box->objectName() != QStringLiteral("castSelectAll"))
				{
					return box;
				}
			}
			return nullptr;
		};
		if (wait([&]() { return boardCheck() != nullptr; }, 15000) == false)
		{
			return 11;
		}
		wait([]() { return false; }, 2500); // плитки и попытка взять экран доски
		panel.grab().save(shots + QStringLiteral("/cast-only-page.png"));
		// поиск прячет плитку, которая не подходит
		auto search = panel.findChild<QLineEdit*>(QStringLiteral("castSearch"));
		const auto card = boardCheck()->parentWidget();
		// общая панель: «выбрать все» отмечает доску, повторно - снимает; без отметки «Выключить» недоступна
		const auto selectAll = panel.findChild<QCheckBox*>(QStringLiteral("castSelectAll"));
		const auto power = panel.findChild<QPushButton*>(QStringLiteral("castPower"));
		if (selectAll == nullptr || power == nullptr || panel.findChild<QPushButton*>(QStringLiteral("castConnect")) != nullptr)
		{
			return 15;
		}
		selectAll->click();
		if (boardCheck()->isChecked() == false || power->isEnabled() == false)
		{
			return 16;
		}
		selectAll->click();
		if (boardCheck()->isChecked() || power->isEnabled())
		{
			return 17;
		}
		if (search == nullptr || card == nullptr)
		{
			return 12;
		}
		search->setText(QStringLiteral("нет такой доски"));
		if (card->isVisible())
		{
			return 13;
		}
		search->clear();
		if (card->isVisible() == false)
		{
			return 14;
		}
		// «Отвязать» нет; слева дерево кабинетов: отметка доски там = галочка на плитке
		auto rooms = panel.findChild<QTreeWidget*>(QStringLiteral("castRooms"));
		if (panel.findChild<QPushButton*>(QStringLiteral("castForget")) != nullptr || rooms == nullptr)
		{
			return 18;
		}
		QTreeWidgetItem* boardItem = nullptr;
		for (int i = 0; i < rooms->topLevelItemCount() && boardItem == nullptr; ++i)
		{
			if (rooms->topLevelItem(i)->childCount() > 0)
			{
				boardItem = rooms->topLevelItem(i)->child(0);
			}
		}
		if (boardItem == nullptr)
		{
			return 19;
		}
		boardItem->setCheckState(0, Qt::Checked);
		if (boardCheck()->isChecked() == false)
		{
			return 20;
		}
		boardCheck()->setChecked(false);
		if (boardItem->checkState(0) != Qt::Unchecked)
		{
			return 21;
		}
		// двойной щелчок по экрану доски открывает «Экран доски»
		auto thumb = card->findChild<BoardShot*>();
		if (thumb == nullptr)
		{
			return 22;
		}
		const QPointF at(thumb->width() / 2.0, thumb->height() / 2.0);
		QMouseEvent doubleClick(QEvent::MouseButtonDblClick, at, thumb->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
		QCoreApplication::sendEvent(thumb, &doubleClick);
		BoardScreenDialog* screen = nullptr;
		wait([&screen]() {
			for (auto widget : QApplication::topLevelWidgets())
			{
				if (auto dialog = qobject_cast<BoardScreenDialog*>(widget); dialog && dialog->isVisible())
				{
					screen = dialog;
				}
			}
			return screen != nullptr;
		}, 2000);
		if (screen == nullptr)
		{
			return 23;
		}
		screen->close();
		panel.findChild<QPushButton*>(QStringLiteral("castTiles"))->click(); // список без экранов
		wait([]() { return false; }, 300);
		panel.grab().save(shots + QStringLiteral("/cast-only-list.png"));
		panel.findChild<QPushButton*>(QStringLiteral("castTiles"))->click();

		BoardLink link;
		BoardConnectDialog connectDialog(link, QString());
		connectDialog.show();
		const auto code = connectDialog.findChild<QLabel*>(QStringLiteral("hostCode"));
		if (code == nullptr || wait([code]() { return code->text().contains(QRegularExpression(QStringLiteral("\\d.\\d.\\d"))); }, 15000) == false)
		{
			return 9;
		}
		const auto other = connectDialog.findChild<QPushButton*>(QStringLiteral("connectModeNet"));
		if (other == nullptr || other->isVisible())
		{
			return 10;
		}
		connectDialog.grab().save(shots + QStringLiteral("/cast-only-connect.png"));
	}
	return 0;
}
