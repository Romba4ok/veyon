// SPDX-License-Identifier: GPL-2.0-or-later
// Android-устройства (интерактивные доски с CaspianScreen): поиск по объявлениям в сети, подписанные запросы,
// свои названия и группы. Протокол и файлы — те же, что у CaspianScreen.exe (lab/boards/pc/admin.py),
// поэтому ключ админа и названия общие, а доски настраивать заново не нужно.

#pragma once

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QDateTime>
#include <QMap>
#include <QObject>
#include <QString>
#include <QVariantMap>

#include <functional>

class QNetworkAccessManager;
class QNetworkReply;
class QUrl;
class QUdpSocket;

namespace BoardProtocol
{

constexpr quint16 AnnouncePort = 41235;
// секунд без объявлений — устройство пропало из сети
constexpr int LostAfter = 10;

struct Announce
{
	int port = 0;
	QString flags, android, name, id;
};

// b"CSBOARD2:8790:ca:13:<id>:Имя" или старое b"CSBOARD:8790:ca:13:Имя"; имя последним: в нём может быть двоеточие
bool parseAnnounce(const QByteArray& data, Announce& out);

// «Кабинет 605» -> номер «605», остальное «Кабинет»; без отдельного числа номера нет
QPair<QString, QString> plate(const QString& name);

// путь + "\n" + параметры (вместе с n) по алфавиту через &, HMAC-SHA256 hex строчными
QString sign(const QString& path, const QMap<QString, QString>& params, const QString& key);
// параметры + n и s, готовые к запросу
QMap<QString, QString> signed_(const QString& path, QMap<QString, QString> params, const QString& key, qint64 number);
// строка запроса: проценты вместо «+»: Android Uri не превращает «+» в пробел
QByteArray queryString(const QMap<QString, QString>& params);

// каталог %APPDATA%\CaspianScreen (APPDATA подменяет проверка)
QString directory();
// общий ключ админа: читается из admin_key.txt, при первом запуске создаётся
QString adminKey();

}


struct Board
{
	QString ip, name, id, flags, android;
	int port = 0;
	QDateTime seen;
	QString error;

	// под этим ключом лежат своё название и группа
	QString key() const
	{
		return id.isEmpty() ? QStringLiteral("name:") + name : id;
	}
	bool isLost() const
	{
		return seen.secsTo(QDateTime::currentDateTime()) > BoardProtocol::LostAfter;
	}
};


class BoardLink : public QObject
{
	Q_OBJECT
public:
	// kind статуса — ключ MapTheme::status: "online", "waiting", "failed", "offline"
	struct State { QString kind, detail; };

	explicit BoardLink(QObject* parent = nullptr);

	// слушает ли порт объявлений; ошибка, если нет
	bool isListening() const { return m_listening; }
	QString listenError() const { return m_listenError; }

	QList<Board> boards() const;
	bool find(const QString& ip, Board& out) const;

	State state(const Board& board) const;
	QString title(const Board& board) const;
	QString group(const Board& board) const;
	// только своё название (без подстановки «Кабинет 605»)
	QString alias(const Board& board) const;
	// «Онлайн», «Проблема», «Офлайн» по виду состояния
	static QString stateTitle(const QString& kind);
	void rename(const Board& board, const QString& alias, const QString& group);

	// подписанный GET; ответ приходит один раз, error пуст при успехе
	using Reply = std::function<void(const QByteArray& body, const QString& error)>;
	void get(const QString& ip, const QString& path, QMap<QString, QString> params, int timeoutMs, Reply done);
	// снимок экрана шириной width; ошибка запоминается в карточке
	void shot(const QString& ip, int width, Reply done);
	// команда /cmd: {"c":"back"} и т. п.; build проверяет команду заранее
	void command(const QString& ip, const QVariantMap& command, Reply done);

	// громкость, яркость, экран, архитектура и версия приложения доски
	void state(const QString& ip, std::function<void(const QJsonObject& state, const QString& error)> done);
	// приложения доски, которые можно запустить: [{label, pkg}]
	void apps(const QString& ip, std::function<void(const QJsonArray& apps, const QString& error)> done);

	// проверка связи ПК — доска: задержка и потери на 10 коротких запросах, скорость на 1 МБ
	struct LinkTest
	{
		int sent = 10, lost = 0;
		int rttAverage = -1, rttMin = -1, rttMax = -1;
		double mbps = -1;
		QString verdict;
	};
	void linkTest(const QString& ip, std::function<void(const LinkTest&)> done);

	// подключение по коду с экрана доски: единственный запрос без подписи, он передаёт ключ админа
	void pair(const QString& ip, const QString& code, Reply done);
	// ключ админа этого ПК (для ADB-настройки)
	QString key() const { return m_key; }
	// запросили снимок заново: после подключения картинка нужна сразу
	void forgetError(const QString& ip);

	// проверка и перевод команды в параметры запроса; пустая строка ошибки — всё хорошо
	static QString build(const QVariantMap& command, QMap<QString, QString>& params);

signals:
	void changed();

private:
	// GET по готовому адресу: ответ и «сырая» причина (пусто, если доска не ответила)
	void fetch(const QUrl& url, int timeoutMs, std::function<void(const QByteArray&, int status)> done);
	void onDatagram();
	void tick();
	QString friendly(const QString& raw) const;

	QUdpSocket* m_socket;
	QNetworkAccessManager* m_network;
	QMap<QString, Board> m_boards;
	QString m_key;
	bool m_listening = false;
	QString m_listenError;
	qint64 m_lastNumber = 0;
};
