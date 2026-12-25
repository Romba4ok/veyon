// SPDX-License-Identifier: GPL-2.0-or-later

#include <QClipboard>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPixmap>
#include <QPushButton>
#include <QShowEvent>
#include <QVBoxLayout>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

#include "BoardScreenDialog.h"
#include "BoardShot.h"
#include "MapTheme.h"


namespace
{

QPushButton* button(const QString& text, const char* name)
{
	auto widget = new QPushButton(text);
	widget->setObjectName(QLatin1String(name));
	widget->setCursor(Qt::PointingHandCursor);
	widget->setAutoDefault(false);
	widget->setProperty("kind", QStringLiteral("outline"));
	return widget;
}

}


BoardScreenDialog::BoardScreenDialog(const QString& devId, const QString& name, QWidget* parent) :
	QDialog(parent),
	m_dev(devId),
	m_shot(new BoardShot),
	m_status(new QLabel)
{
	setObjectName(QStringLiteral("boardScreen"));
	setWindowTitle(QStringLiteral("Экран доски — %1").arg(name));
	setWindowFlag(Qt::WindowMaximizeButtonHint, true);
	resize(1100, 720);

	auto rows = new QVBoxLayout(this);
	rows->setContentsMargins(16, 14, 16, 14);
	rows->setSpacing(10);

	auto head = new QHBoxLayout;
	auto title = new QLabel(name);
	title->setProperty("kind", QStringLiteral("heading"));
	head->addWidget(title, 1);
	const QList<std::pair<QString, QString>> actions = {
		{QStringLiteral("Назад"), QStringLiteral("back")},
		{QStringLiteral("Домой"), QStringLiteral("home")},
		{QStringLiteral("Приложения"), QStringLiteral("recents")},
		// «Погасить экран» нет: у интерактивных панелей в меню питания только «Выключить» и «Перезапустить»,
		// а подсветку Android приложению выключать не даёт (проверено на доске 604)
		{QStringLiteral("Тише"), QStringLiteral("voldown")},
		{QStringLiteral("Громче"), QStringLiteral("volup")},
	};
	for (const auto& [text, command] : actions)
	{
		auto b = button(text, "boardScreenAction");
		head->addWidget(b);
		connect(b, &QPushButton::clicked, this, [this, command = command]() { send({{QStringLiteral("c"), command}}); });
	}
	// включить по сети (Wake-on-LAN, если доска это умеет) и перезагрузить
	auto wake = button(QStringLiteral("Включить"), "boardScreenWake");
	wake->setToolTip(QStringLiteral("Включить выключенную доску по сети. Работает, если в настройках доски разрешено включение по сети (Wake-on-LAN)"));
	head->addWidget(wake);
	connect(wake, &QPushButton::clicked, this, [this]() {
		m_host.call(QStringLiteral("/api/board/wake"), QJsonDocument(QJsonObject{{QStringLiteral("dev_id"), m_dev}}).toJson(QJsonDocument::Compact),
					[this](const QJsonObject&, const QString& error) {
			m_status->setText(error.isEmpty() ? QStringLiteral("Пакет включения отправлен. Если доска умеет включаться по сети, она загрузится за минуту-две.") : error);
		});
	});
	auto reboot = button(QStringLiteral("Перезагрузить"), "boardScreenReboot");
	head->addWidget(reboot);
	connect(reboot, &QPushButton::clicked, this, [this, name]() {
		if (MapTheme::confirmDestructive(this, QStringLiteral("Перезагрузить «%1»?").arg(name),
										 QStringLiteral("Доска перезагрузится и через минуту-две снова будет в сети."), QStringLiteral("Перезагрузить")))
		{
			send({{QStringLiteral("c"), QStringLiteral("reboot")}});
		}
	});
	// выключить доску из кабинета, не подходя к ней (служба на доске сама жмёт пункт в меню питания)
	auto power = button(QStringLiteral("Выключить"), "boardScreenPower");
	power->setProperty("kind", QStringLiteral("danger"));
	head->addWidget(power);
	connect(power, &QPushButton::clicked, this, [this, name]() {
		if (MapTheme::confirmDestructive(this, QStringLiteral("Выключить «%1»?").arg(name),
										 QStringLiteral("Доска выключится полностью. Включить её снова можно кнопкой на самой доске, пультом "
														"или кнопкой «Включить», если доска умеет включаться по сети."),
										 QStringLiteral("Выключить")))
		{
			send({{QStringLiteral("c"), QStringLiteral("poweroff")}});
		}
	});
	rows->addLayout(head);

	m_shot->setInteractive();
	m_shot->setPlaceholder(QStringLiteral("Подключаюсь к доске…"));
	rows->addWidget(m_shot, 1);

	m_status->setProperty("kind", QStringLiteral("muted"));
	m_status->setWordWrap(true);
	m_status->setText(QStringLiteral("Щелчок — касание, перетаскивание — свайп, долгое нажатие — удержание, колесо мыши — прокрутка, "
									 "правая кнопка — «Назад», средняя — «Домой». Текст с клавиатуры ПК попадает в поле ввода на доске, "
									 "PageUp/PageDown листают, Esc — «Назад»."));
	rows->addWidget(m_status);

	// нажатие с движением - живой штрих: down сразу, точки раз в 40 мс, up при отпускании (рисовать на доске)
	m_strokeTimer.setInterval(40);
	connect(&m_strokeTimer, &QTimer::timeout, this, &BoardScreenDialog::flushStroke);
	connect(m_shot, &BoardShot::pressed, this, [this](double x, double y) {
		m_pressPoint = {x, y};
		m_stroking = false;
		m_strokePoints.clear();
	});
	connect(m_shot, &BoardShot::dragged, this, [this](double x, double y) {
		const auto area = m_shot->pictureRect();
		if (m_stroking == false)
		{
			if (std::abs(x - m_pressPoint.x()) * area.width() < 8 && std::abs(y - m_pressPoint.y()) * area.height() < 8)
			{
				return; // ещё может быть просто касание
			}
			m_stroking = true;
			queue({{QStringLiteral("c"), QStringLiteral("down")}, {QStringLiteral("x"), QString::number(m_pressPoint.x(), 'f', 4)},
				   {QStringLiteral("y"), QString::number(m_pressPoint.y(), 'f', 4)}});
			m_strokeTimer.start();
		}
		m_strokePoints << QStringLiteral("%1,%2").arg(x, 0, 'f', 4).arg(y, 0, 'f', 4);
	});
	connect(m_shot, &BoardShot::gesture, this, [this](double x0, double y0, double x1, double y1, int milliseconds) {
		if (m_stroking)
		{
			m_stroking = false;
			m_strokeTimer.stop();
			m_strokePoints << QStringLiteral("%1,%2").arg(x1, 0, 'f', 4).arg(y1, 0, 'f', 4);
			flushStroke();
			queue({{QStringLiteral("c"), QStringLiteral("up")}, {QStringLiteral("x"), QString::number(x1, 'f', 4)},
				   {QStringLiteral("y"), QString::number(y1, 'f', 4)}});
			return;
		}
		const auto area = m_shot->pictureRect();
		const bool tap = std::abs(x1 - x0) * area.width() < 8 && std::abs(y1 - y0) * area.height() < 8;
		QVariantMap command{{QStringLiteral("c"), tap ? QStringLiteral("tap") : QStringLiteral("swipe")},
							{QStringLiteral("x"), QString::number(x0, 'f', 4)}, {QStringLiteral("y"), QString::number(y0, 'f', 4)}};
		if (tap)
		{
			command.insert(QStringLiteral("ms"), QString::number(milliseconds >= 500 ? qMin(milliseconds, 3000) : 60));
		}
		else
		{
			command.insert(QStringLiteral("x2"), QString::number(x1, 'f', 4));
			command.insert(QStringLiteral("y2"), QString::number(y1, 'f', 4));
			command.insert(QStringLiteral("ms"), QString::number(qBound(50, milliseconds, 3000)));
		}
		send(command);
	});
	connect(m_shot, &BoardShot::typed, this, [this](const QString& text) {
		send({{QStringLiteral("c"), QStringLiteral("type")}, {QStringLiteral("t"), text}});
	});
	connect(m_shot, &BoardShot::keyPressed, this, [this](const QString& key) {
		// листание страницы и стрелки вверх/вниз - прокрутка экрана доски в его середине
		if (key == QLatin1String("PageUp") || key == QLatin1String("PageDown"))
		{
			scroll(0.5, 0.5, 0, key == QLatin1String("PageUp") ? 0.45 : -0.45);
			return;
		}
		if (key == QLatin1String("ArrowUp") || key == QLatin1String("ArrowDown"))
		{
			scroll(0.5, 0.5, 0, key == QLatin1String("ArrowUp") ? 0.15 : -0.15);
			return;
		}
		send({{QStringLiteral("c"), QStringLiteral("key")}, {QStringLiteral("kc"), key}});
	});
	connect(m_shot, &BoardShot::otherButton, this, [this](Qt::MouseButton button) {
		send({{QStringLiteral("c"), button == Qt::RightButton ? QStringLiteral("back") : QStringLiteral("home")}});
	});
	m_wheelTimer.setSingleShot(true);
	m_wheelTimer.setInterval(120);
	connect(m_shot, &BoardShot::wheeled, this, [this](double x, double y, double steps, bool horizontal) {
		if (m_wheelTimer.isActive() == false)
		{
			m_wheelX = x;
			m_wheelY = y;
			m_wheelHorizontal = horizontal;
			m_wheelSteps = 0;
			m_wheelTimer.start();
		}
		m_wheelSteps += steps;
	});
	connect(&m_wheelTimer, &QTimer::timeout, this, [this]() {
		const double amount = qBound(-4.0, m_wheelSteps, 4.0) * 0.1; // одно деление колеса - десятая часть экрана
		if (m_wheelHorizontal)
		{
			scroll(m_wheelX, m_wheelY, amount, 0);
		}
		else
		{
			scroll(m_wheelX, m_wheelY, 0, amount);
		}
	});
	connect(m_shot, &BoardShot::pasteRequested, this, [this]() {
		const auto text = QGuiApplication::clipboard()->text();
		if (text.isEmpty() == false)
		{
			send({{QStringLiteral("c"), QStringLiteral("type")}, {QStringLiteral("t"), text.left(2000)}});
		}
	});

	m_timer.setSingleShot(true);
	connect(&m_timer, &QTimer::timeout, this, &BoardScreenDialog::next);
	connect(&m_host, &BoardHost::changed, this, [this]() {
		if (m_host.problem().isEmpty() == false)
		{
			m_shot->setPlaceholder(m_host.problem());
		}
		else if (m_host.state().ready && m_running && m_waiting == false && m_timer.isActive() == false)
		{
			next();
		}
	});
}


void BoardScreenDialog::showEvent(QShowEvent* event)
{
	QDialog::showEvent(event);
#ifdef Q_OS_WIN
	// окно не попадает в захват экрана: если доска сейчас показывает этот ПК, её экран в окне снова показывал бы
	// это же окно - «зеркало в зеркале», картинка множилась бы без конца. Трансляция и Veyon это окно не видят
	SetWindowDisplayAffinity(reinterpret_cast<HWND>(winId()), 0x00000011 /* WDA_EXCLUDEFROMCAPTURE, Windows 10 2004+ */);
#endif
	m_running = true;
	if (m_host.state().ready)
	{
		next();
	}
	else
	{
		m_host.begin(false);
	}
}


void BoardScreenDialog::hideEvent(QHideEvent* event)
{
	m_running = false;
	m_timer.stop();
	QDialog::hideEvent(event);
}


// следующий снимок - сразу после прошлого (доска сама отдаёт не чаще ~3 в секунду), после ошибки - через 2 с
void BoardScreenDialog::next()
{
	if (m_running == false || m_waiting)
	{
		return;
	}
	m_waiting = true;
	const int width = qBound(800, int(m_shot->width() * m_shot->devicePixelRatioF()), 1600); // от 800 доска включает запись экрана
	const auto body = QJsonDocument(QJsonObject{{QStringLiteral("dev_id"), m_dev}, {QStringLiteral("w"), width}}).toJson(QJsonDocument::Compact);
	m_host.callRaw(QStringLiteral("/api/board/shot"), body, [this](const QByteArray& jpeg, const QString& error) {
		m_waiting = false;
		QPixmap picture;
		if (error.isEmpty() && picture.loadFromData(jpeg, "JPEG"))
		{
			m_shot->setPicture(picture);
			m_shot->setDim(false);
			m_timer.start(30); // следующий кадр почти сразу: частоту задаёт сама доска (запись экрана - до 10 кадров/с)
		}
		else
		{
			if (m_shot->hasPicture())
			{
				m_shot->setDim(true);
				m_status->setText(error);
			}
			else
			{
				m_shot->setPlaceholder(error.isEmpty() ? QStringLiteral("Доска прислала не картинку.") : error);
			}
			m_timer.start(2000);
		}
	}, 8000);
}


// колесо вверх - содержимое едет вниз, как от пальца, ведущего вниз: свайп в сторону движения содержимого
void BoardScreenDialog::scroll(double x, double y, double dx, double dy)
{
	if (qFuzzyIsNull(dx) && qFuzzyIsNull(dy))
	{
		return;
	}
	// свайп не должен начинаться у самого края: оттуда Android открывает шторку и боковые панели
	const double x0 = qBound(0.1, x, 0.9), y0 = qBound(0.15, y, 0.85);
	send({{QStringLiteral("c"), QStringLiteral("swipe")},
		  {QStringLiteral("x"), QString::number(x0, 'f', 4)}, {QStringLiteral("y"), QString::number(y0, 'f', 4)},
		  {QStringLiteral("x2"), QString::number(qBound(0.02, x0 + dx, 0.98), 'f', 4)},
		  {QStringLiteral("y2"), QString::number(qBound(0.05, y0 + dy, 0.95), 'f', 4)},
		  {QStringLiteral("ms"), QStringLiteral("220")}});
}


void BoardScreenDialog::flushStroke()
{
	if (m_strokePoints.isEmpty())
	{
		return;
	}
	// ещё не отправленный «move» в очереди дополняется: точки не теряются и не обгоняют друг друга
	if (m_queue.isEmpty() == false && m_queue.last().value(QStringLiteral("c")) == QLatin1String("move") &&
		m_queue.last().value(QStringLiteral("pts")).toString().size() < 4000) // строка запроса к доске ограничена
	{
		auto& last = m_queue.last();
		last[QStringLiteral("pts")] = last.value(QStringLiteral("pts")).toString() + QLatin1Char(';') + m_strokePoints.join(QLatin1Char(';'));
	}
	else
	{
		queue({{QStringLiteral("c"), QStringLiteral("move")}, {QStringLiteral("pts"), m_strokePoints.join(QLatin1Char(';'))}});
	}
	m_strokePoints.clear();
	pump();
}


void BoardScreenDialog::queue(const QVariantMap& command)
{
	m_queue.append(command);
	pump();
}


// команды штриха - строго по одной: параллельные запросы могли бы прийти на доску не по порядку
void BoardScreenDialog::pump()
{
	if (m_sending || m_queue.isEmpty())
	{
		return;
	}
	m_sending = true;
	const auto command = m_queue.takeFirst();
	const auto body = QJsonDocument(QJsonObject{{QStringLiteral("dev_id"), m_dev}, {QStringLiteral("cmd"), QJsonObject::fromVariantMap(command)}})
						  .toJson(QJsonDocument::Compact);
	m_host.call(QStringLiteral("/api/board/cmd"), body, [this](const QJsonObject&, const QString& error) {
		m_sending = false;
		if (error.isEmpty() == false)
		{
			m_status->setText(error);
		}
		pump();
	}, 8000);
}


void BoardScreenDialog::send(const QVariantMap& command)
{
	const auto body = QJsonDocument(QJsonObject{{QStringLiteral("dev_id"), m_dev}, {QStringLiteral("cmd"), QJsonObject::fromVariantMap(command)}})
						  .toJson(QJsonDocument::Compact);
	m_host.call(QStringLiteral("/api/board/cmd"), body, [this](const QJsonObject&, const QString& error) {
		if (error.isEmpty() == false)
		{
			m_status->setText(error);
		}
		if (m_timer.isActive())
		{
			m_timer.start(0); // картинка после касания - сразу
		}
	}, 8000);
}
