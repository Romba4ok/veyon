// Проверка раздела «Android-устройства» (mapcheck boards <папка> - <папка снимков>): включается из mapcheck.cpp.
// Настоящих досок не нужно: на 127.0.0.1 и 127.0.0.2 живут две ненастоящие, они проверяют подпись так же, как Agent.kt.
// APPDATA подменяется папкой проверки: настоящие admin_key.txt и boards.json не читаются и не пишутся.

#include <QCheckBox>
#include <QComboBox>
#include <QFrame>
#include <QToolButton>
#include <functional>
#include <memory>
#include <QPlainTextEdit>
#include <QSlider>
#include <QTcpServer>
#include <QUdpSocket>
#include <QListWidget>
#include <QScrollArea>
#include <QScrollBar>
#include <QUrlQuery>

#include "BoardAdb.h"
#include "BoardHost.h"
#include "BoardLink.h"
#include "BoardShot.h"
#include "BoardWorkspace.h"
#include "BoardsPage.h"

namespace
{

// ненастоящая доска: проверяет подпись и номер запроса, отвечает на /shot и /cmd
class FakeBoard : public QObject
{
public:
	FakeBoard(const QString& address, const QString& key, const QString& caption = QStringLiteral("Урок 5"),
			  const QColor& color = QColor(0x2563EB)) :
		m_key(key)
	{
		m_server.listen(QHostAddress(address), 0);
		QObject::connect(&m_server, &QTcpServer::newConnection, &m_server, [this]() {
			while (auto socket = m_server.nextPendingConnection())
			{
				QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket]() { serve(socket); });
			}
		});
		QImage picture(640, 360, QImage::Format_RGB32);
		picture.fill(color);
		QPainter painter(&picture);
		painter.setPen(Qt::white);
		painter.setFont(QFont(QStringLiteral("Segoe UI"), 40));
		painter.drawText(picture.rect(), Qt::AlignCenter, caption);
		painter.end();
		QBuffer buffer(&m_jpeg);
		buffer.open(QIODevice::WriteOnly);
		picture.save(&buffer, "JPG");
	}

	int port() const { return m_server.serverPort(); }

	QList<QMap<QString, QString>> commands;
	int shots = 0;
	int rejected = 0;
	QString pairCode; // пусто — окно сопряжения на доске закрыто
	int pairFails = 0;
	bool canBright = true;
	QString currentKey() const { return m_key; }

private:
	void serve(QTcpSocket* socket)
	{
		const auto request = socket->peek(4096);
		if (request.contains("\r\n\r\n") == false)
		{
			return;
		}
		socket->readAll();
		const auto line = QString::fromLatin1(request.left(request.indexOf("\r\n"))).split(QLatin1Char(' '));
		const QUrl url = QUrl::fromEncoded("http://x" + line.value(1).toLatin1());
		QUrlQuery query(url);
		QMap<QString, QString> params;
		for (const auto& item : query.queryItems(QUrl::FullyDecoded))
		{
			params.insert(item.first, item.second);
		}

		int code = 200;
		QByteArray type = "text/plain";
		QByteArray body = "ok";
		if (url.path() == QLatin1String("/pair"))
		{
			// единственная команда без подписи, как в Agent.kt
			if (pairCode.isEmpty())
			{
				code = 403;
				body = "pairing off";
			}
			else if (params.value(QStringLiteral("code")) != pairCode)
			{
				code = 403;
				body = "bad code";
				if (++pairFails >= 5)
				{
					pairCode.clear();
				}
			}
			else if (QRegularExpression(QStringLiteral("^[0-9a-fA-F]{16,128}$")).match(params.value(QStringLiteral("k"))).hasMatch() == false)
			{
				code = 400;
				body = "bad key format";
			}
			else
			{
				m_key = params.value(QStringLiteral("k"));
				m_last = 0;
				m_seen.clear();
				pairCode.clear();
			}
			socket->write("HTTP/1.1 " + QByteArray::number(code) + " X\r\nContent-Length: " + QByteArray::number(body.size()) +
						  "\r\nConnection: close\r\n\r\n" + body);
			socket->disconnectFromHost();
			return;
		}
		const auto number = params.value(QStringLiteral("n")).toLongLong();
		if (params.value(QStringLiteral("s")) != BoardProtocol::sign(url.path(), params, m_key))
		{
			code = 403;
			body = "bad key";
			++rejected;
		}
		else if (number <= m_last - 120000000 || m_seen.contains(number))
		{
			// как Sign.Guard в Agent.kt: запросы могут прийти не по порядку, но не повторяться и не отставать больше чем на 120 с
			code = 403;
			body = "bad nonce";
			++rejected;
		}
		else
		{
			m_seen.insert(number);
			m_last = qMax(m_last, number);
			if (url.path() == QLatin1String("/shot"))
			{
				++shots;
				type = "image/jpeg";
				body = m_jpeg;
			}
			else if (url.path() == QLatin1String("/state"))
			{
				type = "application/json";
				body = QByteArray(R"json({"name":"Maxon","vol":40,"bright":70,"canBright":)json") + (canBright ? "true" : "false") +
					   R"json(,"app":"2.1.0","abi":"arm64-v8a","awake":true})json";
			}
			else if (url.path() == QLatin1String("/apps"))
			{
				type = "application/json";
				body = R"json([{"label":"Калькулятор","pkg":"com.calc"},{"label":"Камера","pkg":"com.cam"}])json";
			}
			else if (url.path() == QLatin1String("/ping"))
			{
				body = QByteArray(params.value(QStringLiteral("kb")).toInt() * 1024, 'x');
			}
			else if (url.path() == QLatin1String("/cmd"))
			{
				params.remove(QStringLiteral("n"));
				params.remove(QStringLiteral("s"));
				commands.append(params);
			}
			else
			{
				code = 404;
				body = "no route";
			}
		}
		socket->write("HTTP/1.1 " + QByteArray::number(code) + " X\r\nContent-Type: " + type + "\r\nContent-Length: " +
					  QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
		socket->disconnectFromHost();
	}

	QTcpServer m_server;
	QString m_key;
	QByteArray m_jpeg;
	qint64 m_last = 0;
	QSet<qint64> m_seen;
};


QMouseEvent mouseEvent(QEvent::Type type, const QPointF& point)
{
	return QMouseEvent(type, point, point, Qt::LeftButton, type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton,
					   Qt::NoModifier);
}


void announce(const QString& from, const QByteArray& message)
{
	QUdpSocket socket;
	socket.bind(QHostAddress(from), 0);
	socket.writeDatagram(message, QHostAddress::LocalHost, BoardProtocol::AnnouncePort);
}


// цифры из надписи с пробелами между ними
static QString digitsOf(const QLabel* label)
{
	QString out;
	for (const auto ch : label->text())
	{
		if (ch.isDigit())
		{
			out += ch;
		}
	}
	return out;
}

// ненастоящая CaspianScreen.exe: локальный API окна (admin.py) с токеном из window.url
class FakeHostApp : public QObject
{
public:
	FakeHostApp()
	{
		m_server.listen(QHostAddress::LocalHost, 0);
		QObject::connect(&m_server, &QTcpServer::newConnection, &m_server, [this]() {
			while (auto socket = m_server.nextPendingConnection())
			{
				QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket]() { serve(socket); });
			}
		});
	}

	int port() const { return m_server.serverPort(); }
	QString url() const { return QStringLiteral("http://127.0.0.1:%1/?t=tok123").arg(port()); }

	bool open = false;
	int opened = 0, closed = 0, approved = 0, denied = 0, forbidden = 0;
	QString sas;	// непусто — доска ввела код и ждёт подтверждения

private:
	void serve(QTcpSocket* socket)
	{
		const auto request = socket->peek(4096);
		if (request.contains("\r\n\r\n") == false)
		{
			return;
		}
		socket->readAll();
		const auto path = QString::fromLatin1(request.mid(request.indexOf(' ') + 1, request.indexOf(' ', request.indexOf(' ') + 1) - request.indexOf(' ') - 1));
		int status = 200;
		QJsonObject json;
		if (request.contains("X-Token: tok123") == false)
		{
			++forbidden;
			status = 403;
			json = {{QStringLiteral("error"), QStringLiteral("Нет доступа")}};
		}
		else if (path == QLatin1String("/api/host"))
		{
			QJsonObject pairing{{QStringLiteral("open"), open}, {QStringLiteral("code"), open ? QJsonValue(QStringLiteral("654321")) : QJsonValue()},
								{QStringLiteral("expires"), open ? 1300.0 : 0.0}};
			if (sas.isEmpty() == false)
			{
				pairing.insert(QStringLiteral("pending"), QJsonObject{{QStringLiteral("pair_id"), QStringLiteral("p1")}, {QStringLiteral("name"), QStringLiteral("Кабинет 605")},
								{QStringLiteral("model"), QStringLiteral("AR-65")}, {QStringLiteral("ip"), QStringLiteral("192.168.1.77")},
								{QStringLiteral("app"), QStringLiteral("1.4")}, {QStringLiteral("sas"), sas}});
			}
			json = {{QStringLiteral("available"), true}, {QStringLiteral("name"), QStringLiteral("PK-TEACHER-605")}, {QStringLiteral("ip"), QStringLiteral("192.168.1.20")},
					{QStringLiteral("port"), 8765}, {QStringLiteral("now"), 1000.0}, {QStringLiteral("pairing"), pairing}};
		}
		else if (path == QLatin1String("/api/host/pair/open"))
		{
			open = true;
			++opened;
			sas.clear();
		}
		else if (path == QLatin1String("/api/host/pair/close"))
		{
			open = false;
			++closed;
		}
		else if (path == QLatin1String("/api/host/pair/approve"))
		{
			++approved;
			sas.clear();
			open = false;
		}
		else if (path == QLatin1String("/api/host/pair/deny"))
		{
			++denied;
			sas.clear();
			open = false;
		}
		else
		{
			status = 404;
			json = {{QStringLiteral("error"), QStringLiteral("Нет такого запроса")}};
		}
		const auto body = QJsonDocument(json).toJson(QJsonDocument::Compact);
		socket->write("HTTP/1.1 " + QByteArray::number(status) + " X\r\nContent-Type: application/json\r\nContent-Length: " +
					  QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
		socket->disconnectFromHost();
	}

	QTcpServer m_server;
};

}


// доски для показа (mapcheck demo): живут, пока открыто окно; четвёртая объявляется один раз и через 10 секунд пропадает
static void startDemoBoards(const QString& work)
{
	QDir().mkpath(work + QStringLiteral("/CaspianScreen"));
	qputenv("APPDATA", work.toUtf8());
	const auto key = BoardProtocol::adminKey();
	{
		QFile meta(work + QStringLiteral("/CaspianScreen/boards.json"));
		if (meta.open(QIODevice::WriteOnly))
		{
			meta.write(R"json({"d605":{"alias":"Кабинет 605","group":"6 этаж"},"d604":{"alias":"Кабинет 604","group":"6 этаж"},"d606":{"alias":"Кабинет 606","group":"6 этаж"},"d609":{"alias":"Кабинет 609","group":"6 этаж"}})json");
		}
	}

	struct Demo { const char* address; const char* id; const char* name; const char* flags; const char* android; QString caption; QColor color; bool good; bool stays; };
	const QList<Demo> demos{
		{"127.0.0.1", "d605", "Maxon AR-65 605", "ca", "13", QStringLiteral("Алгебра · 9 класс"), QColor(0x1E40AF), true, true},
		{"127.0.0.2", "d604", "Maxon AR-65 604", "ca", "12", QStringLiteral("Презентация"), QColor(0x0F766E), true, true},
		{"127.0.0.3", "d606", "Maxon AR-65 606", "c", "11", QStringLiteral("Видео"), QColor(0x7C3AED), false, true},
		{"127.0.0.4", "d609", "Maxon AR-65 609", "ca", "13", QStringLiteral("Физика"), QColor(0xB45309), true, false}};

	auto timer = new QTimer(qApp);
	auto announceAll = [demos](const QList<FakeBoard*>& boards, bool first) {
		for (int i = 0; i < demos.size(); ++i)
		{
			if (demos[i].stays || first)
			{
				announce(QString::fromLatin1(demos[i].address),
						 QStringLiteral("CSBOARD2:%1:%2:%3:%4:%5").arg(boards[i]->port()).arg(QLatin1String(demos[i].flags),
						 QLatin1String(demos[i].android), QLatin1String(demos[i].id), QLatin1String(demos[i].name)).toUtf8());
			}
		}
	};
	QList<FakeBoard*> boards;
	for (const auto& demo : demos)
	{
		boards.append(new FakeBoard(QString::fromLatin1(demo.address), demo.good ? key : QStringLiteral("другой ключ"), demo.caption, demo.color));
	}
	// страница ещё не создана и порт объявлений не слушается: первое объявление — когда окно уже открыто
	QTimer::singleShot(1500, qApp, [announceAll, boards]() { announceAll(boards, true); });
	QObject::connect(timer, &QTimer::timeout, qApp, [announceAll, boards]() { announceAll(boards, false); });
	timer->start(3000);
}


static int checkBoards(const QString& work, const QString& shots)
{
	MapTheme::apply();
	QDir().mkpath(work + QStringLiteral("/CaspianScreen"));
	qputenv("APPDATA", work.toUtf8());

	// разбор объявлений и подпись: те же значения считает pc/admin.py
	BoardProtocol::Announce parsed;
	check(BoardProtocol::parseAnnounce("CSBOARD2:8790:ca:13:abc:Maxon: AR-65 605", parsed) && parsed.port == 8790 &&
		  parsed.flags == QStringLiteral("ca") && parsed.android == QStringLiteral("13") && parsed.id == QStringLiteral("abc") &&
		  parsed.name == QStringLiteral("Maxon: AR-65 605"), "объявление: имя с двоеточием остаётся целым");
	check(BoardProtocol::parseAnnounce("CSBOARD:8790:c:9:Старая", parsed) && parsed.id.isEmpty() && parsed.name == QStringLiteral("Старая"),
		  "объявление старой версии без id");
	check(BoardProtocol::parseAnnounce("HELLO:1:2:3:4", parsed) == false && BoardProtocol::parseAnnounce("CSBOARD2:x:c:9:id:Имя", parsed) == false &&
		  BoardProtocol::parseAnnounce("CSBOARD2:99999:c:9:id:Имя", parsed) == false, "чужие и битые объявления отброшены");
	check(BoardProtocol::plate(QStringLiteral("Кабинет 605")) == qMakePair(QStringLiteral("605"), QStringLiteral("Кабинет")) &&
		  BoardProtocol::plate(QStringLiteral("Maxon AR-65 605")).first == QStringLiteral("605") &&
		  BoardProtocol::plate(QStringLiteral("POCO M4 Pro")).first.isEmpty() && BoardProtocol::plate(QStringLiteral("Galaxy A52")).first.isEmpty(),
		  "номер кабинета: только отдельное число");
	check(BoardProtocol::sign(QStringLiteral("/cmd"), {{QStringLiteral("c"), QStringLiteral("back")}, {QStringLiteral("n"), QStringLiteral("123456")}},
							  QStringLiteral("secret")) == QStringLiteral("f456a2f9649a82db7567eda9537b83b6341fb4242d454dd2f3359abcd92f62d2"),
		  "подпись совпадает с pc/admin.py");
	check(BoardProtocol::queryString({{QStringLiteral("t"), QStringLiteral("а+б в")}}) == "t=%D0%B0%2B%D0%B1%20%D0%B2", "«+» и пробел в запросе кодируются");

	const auto key = BoardProtocol::adminKey();
	check(key.size() == 32 && BoardProtocol::adminKey() == key && QFile::exists(work + QStringLiteral("/CaspianScreen/admin_key.txt")),
		  "ключ админа создан один раз и читается из admin_key.txt");
	{
		QFile meta(work + QStringLiteral("/CaspianScreen/boards.json"));
		check(meta.open(QIODevice::WriteOnly), "boards.json создан");
		meta.write(R"json({"abc605":{"alias":"Каб. 605 (Maxon)","group":"6 этаж"}})json");
	}

	FakeBoard first(QStringLiteral("127.0.0.1"), key);
	FakeBoard other(QStringLiteral("127.0.0.2"), QStringLiteral("чужой ключ"));

	BoardsPage page;
	page.resize(1100, 700);
	page.setAttribute(Qt::WA_DontShowOnScreen);
	page.setFont(QFont(QStringLiteral("Segoe UI"), 10));
	page.setPalette(MapTheme::palette());
	page.setStyleSheet(MapTheme::styleSheet());
	page.show();
	wait(100);
	check(page.link().isListening(), "порт объявлений 41235 слушается");
	check(page.cardCount() == 0 && find<QLabel>(&page, "boardsEmpty")->text().contains(QStringLiteral("появляются здесь сами")),
		  "пока досок нет, страница объясняет, чего ждать");

	announce(QStringLiteral("127.0.0.1"), QByteArray("CSBOARD2:%1:ca:13:abc605:Maxon AR-65 605").replace("%1", QByteArray::number(first.port())));
	announce(QStringLiteral("127.0.0.2"), QByteArray("CSBOARD2:%1:c:12:def:Кабинет 604").replace("%1", QByteArray::number(other.port())));
	// доски объявляются раз в несколько секунд, пока включены: без этого за время проверки они «пропали бы»
	QTimer keepAlive;
	QObject::connect(&keepAlive, &QTimer::timeout, &page, [&]() {
		announce(QStringLiteral("127.0.0.1"), QByteArray("CSBOARD2:%1:ca:13:abc605:Maxon AR-65 605").replace("%1", QByteArray::number(first.port())));
		announce(QStringLiteral("127.0.0.2"), QByteArray("CSBOARD2:%1:c:12:def:Кабинет 604").replace("%1", QByteArray::number(other.port())));
	});
	keepAlive.start(2500);
	wait(800);
	check(page.cardCount() == 2, "две доски появились сами по объявлениям");

	auto card = page.card(QStringLiteral("127.0.0.1"));
	auto strange = page.card(QStringLiteral("127.0.0.2"));
	check(card && strange && find<QLabel>(card, "boardTitle")->text() == QStringLiteral("Каб. 605 (Maxon)"),
		  "своё название из boards.json (общий с CaspianScreen.exe)");
	check(find<QLabel>(card, "boardAddress")->text() == QStringLiteral("IP: 127.0.0.1") &&
		  find<QLabel>(card, "boardAndroid")->text() == QStringLiteral("Android 13") &&
		  find<QLabel>(card, "boardGroupPill")->text() == QStringLiteral("6 этаж"), "адрес, Android и группа в карточке");
	check(find<QLabel>(strange, "boardTitle")->text() == QStringLiteral("Кабинет 604") && strange->findChild<QLabel*>("boardGroupPill")->isHidden(),
		  "без своего названия — «Кабинет 604», без группы плашки группы нет");
	check(find<QLabel>(card, "boardState")->text() == QStringLiteral("Онлайн") && find<QLabel>(strange, "boardState")->text() == QStringLiteral("Проблема"),
		  "состояние: управление включено — «Онлайн», нет службы — «Проблема»");
	check(find<QLabel>(&page, "boardsStatTotal")->text() == QStringLiteral("2") && find<QLabel>(&page, "boardsStatOnline")->text() == QStringLiteral("1") &&
		  find<QLabel>(&page, "boardsStatOffline")->text() == QStringLiteral("0") && find<QLabel>(&page, "boardsStatProblem")->text() == QStringLiteral("1"),
		  "счётчики: всего 2, онлайн 1, офлайн 0, проблемы 1");

	// снимок экрана приходит сам раз в 3 секунды
	card->requestShot();
	strange->requestShot();
	wait(700);
	check(first.shots >= 1 && card->findChild<BoardShot*>()->hasPicture(), "снимок экрана получен по подписанному запросу");
	wait(3500);
	check(first.shots >= 2, "снимки обновляются сами раз в 3 секунды");
	check(other.shots == 0 && other.rejected >= 1, "доска с другим ключом снимка не отдала, подпись проверена");
	check(find<QLabel>(strange, "boardState")->text() == QStringLiteral("Проблема") &&
		  strange->findChild<BoardShot*>()->placeholder().contains(QStringLiteral("не знает ключ этого ПК")),
		  "чужой ключ: понятная причина на плитке карточки");

	const auto modal = []() { return QApplication::activeModalWidget(); };
	const auto closed = [&modal]() {
		for (int i = 0; i < 150 && modal(); ++i)
		{
			wait(50);
		}
		return modal() == nullptr;
	};
	const auto chip = [&page](const QString& text) -> QPushButton* {
		for (auto button : page.findChildren<QPushButton*>(QStringLiteral("boardChip")))
		{
			if (button->text() == text)
			{
				return button;
			}
		}
		return nullptr;
	};

	// группы: «Все», «6 этаж», «Без группы»
	check(chip(QStringLiteral("Все")) && chip(QStringLiteral("6 этаж")) && chip(QStringLiteral("Без группы")) && chip(QStringLiteral("Все"))->isChecked(),
		  "группы: «Все», «6 этаж» и «Без группы»");
	chip(QStringLiteral("6 этаж"))->click();
	wait(100);
	check(card->isHidden() == false && strange->isHidden() && find<QLabel>(&page, "boardsCount")->text() == QStringLiteral("Устройства 1 из 2"),
		  "группа «6 этаж» оставляет одну карточку");
	chip(QStringLiteral("Без группы"))->click();
	wait(100);
	check(card->isHidden() && strange->isHidden() == false, "«Без группы» оставляет устройство без группы");
	chip(QStringLiteral("Все"))->click();
	wait(100);

	// групповые действия: выбрали одно устройство — появилась панель
	auto bar = find<QFrame>(&page, "boardGroupBar");
	check(bar->isHidden(), "панель групповых действий скрыта, пока ничего не выбрано");
	find<QCheckBox>(card, "boardSelect")->setChecked(true);
	check(bar->isVisible() && find<QLabel>(&page, "boardsSelected")->text() == QStringLiteral("Выбрано: 1") && page.selected() == QStringList{QStringLiteral("127.0.0.1")},
		  "выбрано одно устройство: панель с «Выбрано: 1»");
	check(find<QPushButton>(&page, "groupCast")->isEnabled() == false && find<QPushButton>(&page, "groupUpdate")->isEnabled() == false,
		  "«Показать мой экран» и «Обновить приложение» пока недоступны и объясняют почему");
	page.grab().save(shots + QStringLiteral("/boards-group.png"));
	find<QPushButton>(&page, "boardsSelectAll")->click();
	check(page.selected().size() == 2 && find<QLabel>(&page, "boardsSelected")->text() == QStringLiteral("Выбрано: 2"), "«Выбрать все»");

	// разбудить оба: у второго чужой ключ — итог со списком отказов
	QTimer::singleShot(1100, &page, [&]() {
		auto dialog = modal();
		check(dialog && find<QLabel>(dialog, "failureList")->text().contains(QStringLiteral("Кабинет 604")), "отказ одного устройства показан списком с названием");
		if (dialog)
		{
			dialog->grab().save(shots + QStringLiteral("/boards-failures.png"));
			find<QPushButton>(dialog, "failureClose")->click();
		}
	});
	first.commands.clear();
	find<QPushButton>(&page, "groupWake")->click();
	wait(1500);
	check(first.commands.size() == 1 && first.commands[0].value(QStringLiteral("c")) == QStringLiteral("wake") && other.commands.isEmpty() && other.rejected >= 1,
		  "«Разбудить» ушло на оба устройства, второе отказало по ключу");
	check(find<QLabel>(&page, "boardsNotice")->text() == QStringLiteral("Разбудить: 1 из 2"), "итог группового действия в строке над списком");
	find<QPushButton>(&page, "boardsSelectNone")->click();
	check(bar->isHidden() && page.selected().isEmpty(), "«Снять выбор» прячет панель");

	// перезагрузка группы — только после подтверждения
	find<QCheckBox>(card, "boardSelect")->setChecked(true);
	first.commands.clear();
	QTimer::singleShot(300, &page, [&]() {
		auto dialog = modal();
		check(dialog && dialog->objectName() == QStringLiteral("confirmationDialog"), "«Перезагрузить» спрашивает подтверждение");
		if (dialog)
		{
			find<QPushButton>(dialog, "cancelConfirmation")->click();
		}
	});
	find<QPushButton>(&page, "groupReboot")->click();
	wait(400);
	check(first.commands.isEmpty(), "после «Отмена» перезагрузка не ушла");
	QTimer::singleShot(300, &page, [&]() {
		if (auto dialog = modal())
		{
			find<QPushButton>(dialog, "confirmAction")->click();
		}
	});
	find<QPushButton>(&page, "groupReboot")->click();
	wait(500);
	check(first.commands.size() == 1 && first.commands[0].value(QStringLiteral("c")) == QStringLiteral("reboot"), "после подтверждения перезагрузка ушла");

	// сообщение на экране для группы
	first.commands.clear();
	QTimer::singleShot(300, &page, [&]() {
		auto dialog = modal();
		if (dialog == nullptr)
		{
			check(false, "окно «Сообщение на экране» открыто");
			return;
		}
		check(find<QLabel>(dialog, "messageError")->isHidden(), "в окне сообщения пока нет ошибки");
		find<QPushButton>(dialog, "messageShow")->click();
		check(find<QLabel>(dialog, "messageError")->isVisible() && dialog->isVisible(), "пустое сообщение не отправляется, окно остаётся");
		find<QPlainTextEdit>(dialog, "messageText")->setPlainText(QStringLiteral("Урок окончен"));
		dialog->grab().save(shots + QStringLiteral("/boards-message.png"));
		find<QPushButton>(dialog, "messageShow")->click();
	});
	find<QPushButton>(&page, "groupMessage")->click();
	wait(500);
	check(first.commands.size() == 1 && first.commands[0].value(QStringLiteral("c")) == QStringLiteral("msg") &&
		  first.commands[0].value(QStringLiteral("t")) == QStringLiteral("Урок окончен") && first.commands[0].value(QStringLiteral("min")) == QStringLiteral("0"),
		  "сообщение «Урок окончен» ушло на выбранное устройство");
	find<QPushButton>(&page, "boardsSelectNone")->click();
	check(first.rejected == 0, "ни один запрос к доске с верным ключом не отвергнут (номера растут)");

	QVariantMap bad{{QStringLiteral("c"), QStringLiteral("rm -rf")}};
	QMap<QString, QString> params;
	check(BoardLink::build(bad, params).isEmpty() == false, "неизвестная команда не уходит на доску");
	check(BoardLink::build({{QStringLiteral("c"), QStringLiteral("msg")}, {QStringLiteral("t"), QStringLiteral("  ")}}, params).isEmpty() == false,
		  "пустое сообщение не уходит");

	// подключение по коду: окно «Подключить устройство»
	QTimer::singleShot(300, &page, [&]() {
		auto dialog = modal();
		check(dialog != nullptr, "«Подключить устройство» открывает окно");
		if (dialog == nullptr)
		{
			return;
		}
		check(find<QPushButton>(dialog, "connectModeHost")->isChecked(), "окно открывается на вкладке «Код на этом ПК»");
		find<QPushButton>(dialog, "connectModeCode")->click();
		auto list = find<QListWidget>(dialog, "connectList");
		auto code = find<QLineEdit>(dialog, "connectCode");
		auto error = find<QLabel>(dialog, "connectError");
		auto go = find<QPushButton>(dialog, "connectGo");
		const auto attempt = [&](const QString& text) {
			code->setText(text);
			go->click();
			wait(500);
			return error->isVisible() ? error->text() : QString();
		};
		check(find<QPushButton>(dialog, "connectModeCode")->isChecked() && find<QPushButton>(dialog, "connectModeNet") && find<QPushButton>(dialog, "connectModeUsb"),
			  "четыре способа подключения: код на ПК, код на доске, ADB по сети, ADB по USB");
		for (int i = 0; i < list->count(); ++i)
		{
			if (list->item(i)->data(Qt::UserRole).toString() == QStringLiteral("127.0.0.2"))
			{
				list->setCurrentRow(i);
			}
		}
		dialog->grab().save(shots + QStringLiteral("/boards-connect-code.png"));
		check(list->count() == 2 && list->currentItem() && list->currentItem()->data(Qt::UserRole).toString() == QStringLiteral("127.0.0.2"),
			  "в списке «Найдены в сети» обе доски");
		check(attempt(QStringLiteral("12")).contains(QStringLiteral("6 цифр")), "короткий код отвергнут сразу, на доску ничего не ушло");
		check(attempt(QStringLiteral("123456")).contains(QStringLiteral("нет действующего кода")), "код не показан на доске: понятная причина");
		other.pairCode = QStringLiteral("482913");
		check(attempt(QStringLiteral("111111")).contains(QStringLiteral("Неверный код")) && other.pairFails == 1, "неверный код: отказ, попытка посчитана");
		check(find<QPushButton>(dialog, "connectGo")->isEnabled(), "после отказа можно ввести код снова");
		check(attempt(QStringLiteral("482 913")).isEmpty() && closed(), "верный код (с пробелом) подключает, окно закрывается");
	});
	find<QPushButton>(&page, "boardsConnect")->click();
	wait(700);
	check(other.currentKey() == key && other.pairCode.isEmpty(), "доска получила ключ админа этого ПК, код сгорел");
	check(find<QLabel>(&page, "boardsNotice")->isVisible() && find<QLabel>(&page, "boardsNotice")->text().contains(QStringLiteral("Устройство подключено")),
		  "после подключения страница сообщает об успехе");
	strange->requestShot();
	wait(600);
	check(other.shots >= 1 && find<QLabel>(strange, "boardState")->text() != QStringLiteral("Ошибка") &&
		  strange->findChild<BoardShot*>()->placeholder().contains(QStringLiteral("не знает ключ")) == false,
		  "после подключения доска отдаёт снимок, ошибка «не знает ключ» ушла");

	// «Код на этом ПК»: имя и адрес ПК и код в одном окне, подтверждение привязки (CaspianScreen.exe подставлена ненастоящей)
	{
		FakeHostApp app;
		QDir().mkpath(BoardProtocol::directory());
		QFile urlFile(BoardHost::urlFile());
		if (urlFile.open(QIODevice::WriteOnly | QIODevice::Truncate))
		{
			urlFile.write(app.url().toUtf8());
			urlFile.close();
		}
		QTimer::singleShot(300, &page, [&]() {
			auto dialog = modal();
			if (dialog == nullptr)
			{
				check(false, "окно «Код на этом ПК» открыто");
				return;
			}
			wait(1800);
			check(find<QPushButton>(dialog, "connectModeHost")->isChecked() && find<QPushButton>(dialog, "connectGo")->isHidden(),
				  "первая вкладка — «Код на этом ПК», кнопки «Подключить» нет");
			check(find<QLabel>(dialog, "hostName")->text().contains(QStringLiteral("PK-TEACHER-605")), "показано имя ПК в сети");
			check(find<QLabel>(dialog, "hostAddress")->text().contains(QStringLiteral("192.168.1.20")), "показан IP-адрес ПК");
			check(app.open && app.opened == 1 && digitsOf(find<QLabel>(dialog, "hostCode")) == QStringLiteral("654321"), "код сопряжения открыт и показан рядом с именем");
			check(find<QLabel>(dialog, "hostTimer")->text().contains(QStringLiteral("5:00")), "видно, сколько действует код");
			check(app.forbidden == 0, "запросы к программе идут с токеном из window.url");
			dialog->grab().save(shots + QStringLiteral("/boards-connect-host.png"));
			app.sas = QStringLiteral("4821");
			wait(1500);
			check(find<QWidget>(dialog, "hostRequestBox")->isVisible() && digitsOf(find<QLabel>(dialog, "hostSas")) == QStringLiteral("4821") &&
				  find<QLabel>(dialog, "hostRequest")->text().contains(QStringLiteral("Кабинет 605")), "запрос доски: название, код сверки");
			dialog->grab().save(shots + QStringLiteral("/boards-connect-host-request.png"));
			find<QPushButton>(dialog, "hostApprove")->click();
			wait(500);
			check(app.approved == 1, "«Привязать» отправлено в программу");
		});
		find<QPushButton>(&page, "boardsConnect")->click();
		wait(500);
		check(closed(), "после привязки окно закрывается");
		check(find<QLabel>(&page, "boardsNotice")->text().contains(QStringLiteral("Кабинет 605")), "страница сообщает, какая доска привязана");

		// закрыли окно, не дождавшись доски: код закрывается, чтобы не висел
		app.open = false;
		app.closed = 0;
		QTimer::singleShot(300, &page, [&]() {
			auto dialog = modal();
			if (dialog)
			{
				wait(1500);
				find<QPushButton>(dialog, "connectCancel")->click();
			}
		});
		find<QPushButton>(&page, "boardsConnect")->click();
		wait(500);
		check(closed() && app.closed == 1 && app.open == false, "закрытие окна закрывает и окно сопряжения");

		// отклонили: код сгорел, показан новый
		QTimer::singleShot(300, &page, [&]() {
			auto dialog = modal();
			if (dialog)
			{
				wait(1500);
				app.sas = QStringLiteral("1357");
				wait(1500);
				find<QPushButton>(dialog, "hostDeny")->click();
				wait(1800);
				check(app.denied == 1 && app.open && digitsOf(find<QLabel>(dialog, "hostCode")) == QStringLiteral("654321"), "после «Отклонить» открыт новый код");
				find<QPushButton>(dialog, "connectCancel")->click();
			}
		});
		find<QPushButton>(&page, "boardsConnect")->click();
		wait(500);
		check(closed(), "окно закрыто");

		// программа не найдена и не запущена: понятное сообщение и выбор файла
		QFile::remove(BoardHost::urlFile());
		QTimer::singleShot(300, &page, [&]() {
			auto dialog = modal();
			if (dialog)
			{
				wait(800);
				check(find<QLabel>(dialog, "hostProblem")->isVisible() && find<QLabel>(dialog, "hostProblem")->text().contains(QStringLiteral("CaspianScreen.exe")) &&
					  find<QPushButton>(dialog, "hostPick")->isVisible(), "нет программы: написано, что делать, есть выбор файла");
				dialog->grab().save(shots + QStringLiteral("/boards-connect-host-missing.png"));
				find<QPushButton>(dialog, "connectCancel")->click();
			}
		});
		find<QPushButton>(&page, "boardsConnect")->click();
		wait(500);
		closed();
	}

	// подключение по сети: adb подставлен (сам mapcheck записывает свои аргументы в журнал и отвечает как adb)
	const auto adbLog = work + QStringLiteral("/adb.log");
	qputenv("MAPCHECK_ADBFAKE", adbLog.toUtf8());
	BoardAdb::setProgram(QCoreApplication::applicationFilePath());
	check(BoardAdb::isAddress(QStringLiteral("192.168.1.50")) && BoardAdb::isAddress(QStringLiteral("300.1.1.1")) == false &&
		  BoardAdb::isAddress(QStringLiteral("1.2.3")) == false && BoardAdb::isAddress(QStringLiteral("1.2.3.4; reboot")) == false,
		  "в adb попадает только настоящий IPv4-адрес");
	QTimer::singleShot(300, &page, [&]() {
		auto dialog = modal();
		if (dialog == nullptr)
		{
			check(false, "окно подключения по сети открыто");
			return;
		}
		find<QPushButton>(dialog, "connectModeNet")->click();
		auto address = find<QLineEdit>(dialog, "connectAddress");
		auto error = find<QLabel>(dialog, "connectError");
		dialog->grab().save(shots + QStringLiteral("/boards-connect-net.png"));
		auto go = find<QPushButton>(dialog, "connectGo");
		const auto attempt = [&](const QString& text, int milliseconds) {
			address->setText(text);
			go->click();
			wait(milliseconds);
			return error->isVisible() ? error->text() : QString();
		};
		check(attempt(QStringLiteral("300.1.1.1"), 200).contains(QStringLiteral("192.168.1.50")), "неверный адрес отвергнут до запуска adb");
		qputenv("MAPCHECK_ADBFAKE_FAIL", "connect");
		check(attempt(QStringLiteral("192.168.7.7"), 1500).contains(QStringLiteral("Не удалось подключиться")), "adb не подключился: понятная причина");
		qunsetenv("MAPCHECK_ADBFAKE_FAIL");
		attempt(QStringLiteral("192.168.7.7"), 100);
		check(closed(), "настройка по ADB завершилась, окно закрылось");
	});
	find<QPushButton>(&page, "boardsConnect")->click();
	QFile adbFile(adbLog);
	check(adbFile.open(QIODevice::ReadOnly), "журнал вызовов adb есть");
	const auto adbText = QString::fromUtf8(adbFile.readAll());
	const QString pkg = QLatin1String(BoardAdb::Package);
	check(adbText.count(QStringLiteral("connect 192.168.7.7:5555")) == 2 && adbText.count(QStringLiteral("PROJECT_MEDIA")) == 1,
		  "после неудачного connect дальше adb не шёл, после удачного — настроил один раз");
	check(adbText.contains(QStringLiteral("-s 192.168.7.7:5555 shell appops set %1 SYSTEM_ALERT_WINDOW allow").arg(pkg)) &&
		  adbText.contains(QStringLiteral("enabled_accessibility_services %1/%1.ControlService").arg(pkg)) &&
		  adbText.contains(QStringLiteral("accessibility_enabled 1")), "разрешения и служба управления включены");
	check(adbText.contains(QStringLiteral("am broadcast -f 32 -n %1/.SetupReceiver -a %1.SET_KEY --es key %2").arg(pkg, key)) &&
		  adbText.contains(QStringLiteral("am start -n %1/.MainActivity").arg(pkg)), "ключ админа передан доске, приложение запущено");
	// подключение по USB: тот же ввод ключа, но без адреса и без «connect»
	QTimer::singleShot(300, &page, [&]() {
		auto dialog = modal();
		if (dialog == nullptr)
		{
			check(false, "окно подключения по USB открыто");
			return;
		}
		find<QPushButton>(dialog, "connectModeUsb")->click();
		check(find<QLabel>(dialog, "connectUsbNote")->isVisible() && find<QLineEdit>(dialog, "connectAddress")->isVisible() == false, "вкладка «ADB по USB»: адрес не нужен");
		dialog->grab().save(shots + QStringLiteral("/boards-connect-usb.png"));
		find<QPushButton>(dialog, "connectGo")->click();
		wait(1500);
		check(closed(), "настройка по USB завершилась, окно закрылось");
	});
	find<QPushButton>(&page, "boardsConnect")->click();
	{
		QFile again(adbLog);
		again.open(QIODevice::ReadOnly);
		const auto usbText = QString::fromUtf8(again.readAll());
		check(usbText.count(QStringLiteral("PROJECT_MEDIA")) == 2 && usbText.contains(QRegularExpression(QStringLiteral("^shell appops set %1 PROJECT_MEDIA allow$").arg(pkg),
				QRegularExpression::MultilineOption)) && usbText.count(QStringLiteral("connect 192.168.7.7:5555")) == 2,
			  "по USB те же команды без «-s» и без «connect»");
	}

	// рабочее место устройства
	first.commands.clear();
	find<QPushButton>(card, "boardOpen")->click();
	wait(1200);
	auto space = page.workspace();
	check(space->isVisible() && find<QLabel>(space, "workTitle")->text() == QStringLiteral("Каб. 605 (Maxon)") &&
		  find<QLabel>(space, "workSubtitle")->text() == QStringLiteral("127.0.0.1 · Android 13 · 6 этаж") && find<QLabel>(space, "workState")->text() == QStringLiteral("Онлайн"),
		  "рабочее место: название, адрес, Android, группа и состояние");
	auto workShot = find<BoardShot>(space, "workShot");
	check(workShot->hasPicture() && find<QLabel>(space, "workSpeed")->text().contains(QStringLiteral("к/с")), "экран устройства и скорость «к/с · ответ мс»");
	check(find<QSlider>(space, "workVolume")->isEnabled() && find<QSlider>(space, "workVolume")->value() == 40 &&
		  find<QSlider>(space, "workBrightness")->isEnabled() && find<QSlider>(space, "workBrightness")->value() == 70, "громкость и яркость взяты с устройства");
	check(find<QComboBox>(space, "workApps")->count() == 3 && find<QComboBox>(space, "workApps")->itemText(1) == QStringLiteral("Калькулятор"), "список приложений устройства");
	bool hasAbi = false;
	for (auto text : space->findChildren<QLabel*>())
	{
		hasAbi = hasAbi || text->text() == QStringLiteral("arm64-v8a");
	}
	check(hasAbi, "«Об устройстве»: архитектура с устройства");
	space->grab().save(shots + QStringLiteral("/boards-workspace.png"));

	first.commands.clear();
	{
		const auto where = workShot->pictureRect();
		const auto point = [&where](double x, double y) { return QPointF(where.left() + x * where.width(), where.top() + y * where.height()); };
		auto down = mouseEvent(QEvent::MouseButtonPress, point(0.25, 0.5));
		auto up = mouseEvent(QEvent::MouseButtonRelease, point(0.25, 0.5));
		QApplication::sendEvent(workShot, &down);
		QApplication::sendEvent(workShot, &up);
		auto swipeDown = mouseEvent(QEvent::MouseButtonPress, point(0.8, 0.5));
		auto swipeUp = mouseEvent(QEvent::MouseButtonRelease, point(0.2, 0.5));
		QApplication::sendEvent(workShot, &swipeDown);
		QApplication::sendEvent(workShot, &swipeUp);
		wait(500);
		check(first.commands.size() == 2 && first.commands[0].value(QStringLiteral("c")) == QStringLiteral("tap") &&
			  qAbs(first.commands[0].value(QStringLiteral("x")).toDouble() - 0.25) < 0.01 && first.commands[1].value(QStringLiteral("c")) == QStringLiteral("swipe") &&
			  first.commands[1].value(QStringLiteral("x2")).toDouble() < 0.25, "щелчок по экрану — касание, перетаскивание — свайп");
	}

	first.commands.clear();
	find<QToolButton>(space, "workBackKey")->click();
	find<QToolButton>(space, "workHome")->click();
	find<QToolButton>(space, "workRecents")->click();
	wait(500);
	check(first.commands.size() == 3 && first.commands[0].value(QStringLiteral("c")) == QStringLiteral("back") &&
		  first.commands[1].value(QStringLiteral("c")) == QStringLiteral("home") && first.commands[2].value(QStringLiteral("c")) == QStringLiteral("recents"),
		  "«Назад», «Домой», «Приложения» слева от экрана");

	// клавиатура ПК печатает на устройстве
	first.commands.clear();
	{
		QKeyEvent letter(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier, QStringLiteral("я"));
		QKeyEvent erase(QEvent::KeyPress, Qt::Key_Backspace, Qt::NoModifier);
		QKeyEvent shortcut(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier, QStringLiteral("\x03"));
		QApplication::sendEvent(workShot, &letter);
		QApplication::sendEvent(workShot, &erase);
		QApplication::sendEvent(workShot, &shortcut);
		wait(500);
		check(first.commands.size() == 2 && first.commands[0].value(QStringLiteral("c")) == QStringLiteral("type") && first.commands[0].value(QStringLiteral("t")) == QStringLiteral("я") &&
			  first.commands[1].value(QStringLiteral("c")) == QStringLiteral("key") && first.commands[1].value(QStringLiteral("kc")) == QStringLiteral("Backspace"),
			  "клавиатура ПК: буква уходит текстом, Backspace — клавишей, Ctrl+C не уходит");
	}

	// питание: «Разбудить» сразу, «Перезагрузить» — после подтверждения
	first.commands.clear();
	find<QToolButton>(space, "workWake")->click();
	wait(400);
	check(first.commands.size() == 1 && first.commands[0].value(QStringLiteral("c")) == QStringLiteral("wake"), "«Разбудить»");
	QTimer::singleShot(300, &page, [&]() {
		if (auto dialog = modal())
		{
			find<QPushButton>(dialog, "cancelConfirmation")->click();
		}
	});
	find<QToolButton>(space, "workReboot")->click();
	wait(400);
	check(first.commands.size() == 1, "«Перезагрузить» без подтверждения не уходит");
	QTimer::singleShot(300, &page, [&]() {
		if (auto dialog = modal())
		{
			find<QPushButton>(dialog, "confirmAction")->click();
		}
	});
	find<QToolButton>(space, "workPowerOff")->click();
	wait(500);
	check(first.commands.size() == 2 && first.commands[1].value(QStringLiteral("c")) == QStringLiteral("poweroff"), "«Выключить» после подтверждения");

	// ввод текста, сайт, приложение, громкость
	first.commands.clear();
	find<QLineEdit>(space, "workText")->setText(QStringLiteral("привет"));
	find<QPushButton>(space, "workSendText")->click();
	wait(400);
	check(first.commands.size() == 1 && first.commands[0].value(QStringLiteral("c")) == QStringLiteral("text") &&
		  first.commands[0].value(QStringLiteral("t")) == QStringLiteral("привет") && find<QLineEdit>(space, "workText")->text().isEmpty(), "«Ввод текста» отправил и очистил поле");
	first.commands.clear();
	find<QLineEdit>(space, "workSite")->setText(QStringLiteral("school.ru"));
	find<QPushButton>(space, "workOpenSite")->click();
	find<QComboBox>(space, "workApps")->setCurrentIndex(1);
	find<QPushButton>(space, "workLaunch")->click();
	wait(500);
	check(first.commands.size() == 2 && first.commands[0].value(QStringLiteral("c")) == QStringLiteral("open") && first.commands[0].value(QStringLiteral("u")).contains(QStringLiteral("school.ru")) &&
		  first.commands[1].value(QStringLiteral("c")) == QStringLiteral("launch") && first.commands[1].value(QStringLiteral("p")) == QStringLiteral("com.calc"), "сайт и приложение");
	first.commands.clear();
	find<QSlider>(space, "workVolume")->setValue(60);
	find<QSlider>(space, "workVolume")->setValue(65);
	wait(800);
	check(first.commands.size() == 1 && first.commands[0].value(QStringLiteral("c")) == QStringLiteral("vol") && first.commands[0].value(QStringLiteral("v")) == QStringLiteral("65"),
		  "громкость уходит одной командой после паузы, а не на каждом шаге ползунка");

	// сообщение из рабочего места
	first.commands.clear();
	QTimer::singleShot(300, &page, [&]() {
		if (auto dialog = modal())
		{
			find<QPlainTextEdit>(dialog, "messageText")->setPlainText(QStringLiteral("Перемена"));
			find<QPushButton>(dialog, "messageShow")->click();
		}
	});
	find<QPushButton>(space, "workMessage")->click();
	wait(500);
	check(first.commands.size() == 1 && first.commands[0].value(QStringLiteral("t")) == QStringLiteral("Перемена"), "«Сообщение на экране…» из рабочего места");

	// проверка связи
	bool linkShown = false;
	auto poll = std::make_shared<std::function<void()>>();
	*poll = [&, poll]() {
		if (auto dialog = modal())
		{
			linkShown = find<QLabel>(dialog, "linkVerdict")->text().isEmpty() == false && find<QLabel>(dialog, "linkDetails")->text().contains(QStringLiteral("Потеряно запросов: 0 из 10"));
			find<QPushButton>(dialog, "linkClose")->click();
			return;
		}
		QTimer::singleShot(200, &page, *poll);
	};
	QTimer::singleShot(200, &page, *poll);
	find<QPushButton>(space, "workTest")->click();
	for (int i = 0; i < 100 && linkShown == false; ++i)
	{
		wait(100);
	}
	check(linkShown, "«Проверить связь»: потери, задержка и вывод");

	// название и группа из рабочего места
	QTimer::singleShot(300, &page, [&]() {
		if (auto dialog = modal())
		{
			find<QLineEdit>(dialog, "boardAlias")->setText(QStringLiteral("Доска 605"));
			find<QLineEdit>(dialog, "boardGroup")->setText(QStringLiteral("7 этаж"));
			find<QPushButton>(dialog, "saveInput")->click();
		}
	});
	find<QPushButton>(space, "workMeta")->click();
	wait(500);
	check(find<QLabel>(space, "workTitle")->text() == QStringLiteral("Доска 605") && find<QLabel>(space, "workSubtitle")->text().endsWith(QStringLiteral("7 этаж")) &&
		  find<QLabel>(card, "boardTitle")->text() == QStringLiteral("Доска 605"), "название и группа изменились в рабочем месте и в карточке");

	// выключение по ADB: после подтверждения — «reboot -p» по адресу устройства
	QTimer::singleShot(300, &page, [&]() {
		if (auto dialog = modal())
		{
			find<QPushButton>(dialog, "confirmAction")->click();
		}
	});
	find<QPushButton>(space, "workAdbOff")->click();
	wait(1500);
	{
		QFile last(adbLog);
		last.open(QIODevice::ReadOnly);
		check(QString::fromUtf8(last.readAll()).contains(QStringLiteral("-s 127.0.0.1:5555 shell reboot -p")), "«Выключить (ADB)» отправило reboot -p на адрес устройства");
	}

	// снимок экрана в «Изображения\CaspianScreen» (папка подставлена проверкой)
	BoardWorkspace::setScreenshotDirectory(work + QStringLiteral("/pictures"));
	find<QToolButton>(space, "workScreenshot")->click();
	wait(300);
	check(QDir(work + QStringLiteral("/pictures") + QStringLiteral("/CaspianScreen")).entryList({QStringLiteral("*.png")}).size() == 1, "«Снимок» сохранил картинку экрана в PNG");

	// «Весь экран» прячет правую часть
	find<QToolButton>(space, "workWide")->click();
	check(find<QScrollArea>(space, "workScroll")->isHidden(), "«Весь экран» прячет панели справа");
	find<QToolButton>(space, "workWide")->click();
	check(find<QScrollArea>(space, "workScroll")->isHidden() == false, "«Свернуть» возвращает панели");

	find<QPushButton>(space, "workBack")->click();
	check(page.workspace()->isHidden() && find<QPushButton>(&page, "boardsConnect")->isVisible(), "«Назад» возвращает к списку");

	// без яркости с устройства ползунок выключен и объясняет почему
	first.canBright = false;
	page.openWorkspace(QStringLiteral("127.0.0.1"));
	wait(900);
	bool hint = false;
	for (auto text : space->findChildren<QLabel*>())
	{
		hint = hint || (text->text().startsWith(QStringLiteral("Яркость недоступна")) && text->isVisible());
	}
	check(find<QSlider>(space, "workBrightness")->isEnabled() == false && hint, "яркость недоступна: ползунок выключен, причина написана");
	find<QPushButton>(space, "workBack")->click();

	qunsetenv("MAPCHECK_ADBFAKE");
	BoardAdb::setProgram(QString());

	// поиск
	auto search = find<QLineEdit>(&page, "boardsSearch");
	search->setText(QStringLiteral("604"));
	wait(100);
	check(card->isHidden() && strange->isHidden() == false, "поиск «604» оставляет одну карточку");
	search->setText(QStringLiteral("7 этаж"));
	wait(100);
	check(card->isHidden() == false && strange->isHidden(), "поиск по группе");
	search->setText(QStringLiteral("zzz"));
	wait(100);
	check(find<QLabel>(&page, "boardsEmpty")->text().contains(QStringLiteral("Ничего не найдено")), "ничего не найдено — подсказка");
	search->clear();
	wait(100);

	// переименование сохраняется в том же файле, что читает CaspianScreen.exe
	Board board;
	page.link().find(QStringLiteral("127.0.0.2"), board);
	page.link().rename(board, QStringLiteral("Кабинет 604 (запасная)"), QStringLiteral("6 этаж"));
	wait(100);
	QFile meta(work + QStringLiteral("/CaspianScreen/boards.json"));
	check(meta.open(QIODevice::ReadOnly), "boards.json читается");
	const auto saved = QJsonDocument::fromJson(meta.readAll()).object();
	check(find<QLabel>(strange, "boardTitle")->text() == QStringLiteral("Кабинет 604 (запасная)") &&
		  saved.value(QStringLiteral("def")).toObject().value(QStringLiteral("group")).toString() == QStringLiteral("6 этаж") &&
		  saved.contains(QStringLiteral("abc605")), "переименование записано в boards.json, чужие записи целы");

	for (const auto& width : {1100, 760})
	{
		page.resize(width, 700);
		wait(200);
		auto scroll = page.findChild<QScrollArea*>(QStringLiteral("boardsScroll"));
		check(scroll->horizontalScrollBar()->isVisible() == false &&
			  card->width() <= scroll->viewport()->width() && card->width() >= BoardsPage::MinimumCard, "карточки помещаются по ширине без горизонтальной прокрутки");
		page.grab().save(shots + QStringLiteral("/boards-%1.png").arg(width));
	}
	std::printf("%s\n", failures ? "ЕСТЬ ОШИБКИ" : "все проверки раздела «Android-устройства» пройдены");
	return failures ? 1 : 0;
}
