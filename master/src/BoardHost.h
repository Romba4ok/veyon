// SPDX-License-Identifier: GPL-2.0-or-later
// ПК как источник показа для доски: код сопряжения, имя и адрес этого ПК. Всё делает программа трансляции
// (caspian-host.exe из lab/boards/host или прежняя CaspianScreen.exe из lab/boards/pc),
// Master только запускает его (если не запущен) и говорит с его окном по локальному API: адрес и токен лежат в
// %APPDATA%\CaspianScreen\window.url. Протокол сопряжения (DH, код сверки, подтверждение) остаётся целиком в программе.

#pragma once

#include <QObject>
#include <QString>

#include <functional>

class QJsonObject;
class QNetworkAccessManager;
class QNetworkReply;
class QTimer;

class BoardHost : public QObject
{
	Q_OBJECT
public:
	struct Request
	{
		QString id, name, model, ip, app, sas;
	};

	struct State
	{
		bool ready = false;		// программа отвечает
		QString name, ip;		// как этот ПК виден доске
		int port = 0;
		bool open = false;		// окно сопряжения открыто
		QString code;			// 6 цифр
		int secondsLeft = 0;
		bool hasRequest = false;
		Request request;
	};

	explicit BoardHost(QObject* parent = nullptr);

	// caspian-host.exe / CaspianScreen.exe: рядом с veyon-master.exe, в папках программ или выбранный вручную; пусто — не найден
	static QString exePath();
	// версия только для показа: рядом с Master лежит caspian-host.exe — вместо раздела устройств страница «Трансляция»
	static bool castOnly();
	static void setExePath(const QString& path);
	static QString urlFile();

	// запустить программу при необходимости; pairing — открыть окно сопряжения и следить за ним
	void begin(bool pairing = true);
	// запрос к локальному API готовой программы (пустое body — GET)
	void call(const QString& path, const QByteArray& body, std::function<void(const QJsonObject&, const QString&)> done, int timeoutMs = 5000);
	// то же, но ответ - как есть (снимок экрана доски, image/jpeg); ошибка программы приходит JSON-ом и разбирается
	void callRaw(const QString& path, const QByteArray& body, std::function<void(const QByteArray&, const QString&)> done, int timeoutMs = 8000);
	// закрыть окно сопряжения (если доску не привязали) и перестать следить
	void end();
	// новый код (прошлый истёк или отклонён)
	void renew();
	void approve();
	void deny();

	const State& state() const { return m_state; }
	// почему не получилось (пусто — всё хорошо)
	const QString& problem() const { return m_problem; }
	bool waiting() const { return m_running && m_state.ready == false && m_problem.isEmpty(); }

signals:
	void changed();
	void paired(const QString& boardName);

private:
	bool readUrl();
	void request(const QString& path, const QByteArray& body, std::function<void(const QJsonObject&, const QString&)> done, int timeoutMs = 5000);
	void connectNow();
	void poll();
	void open();
	void apply(const QJsonObject& host);
	void fail(const QString& text);

	QNetworkAccessManager* m_network;
	QTimer* m_timer;
	QString m_base, m_token;
	State m_state;
	QString m_problem;
	bool m_running = false;
	bool m_pairing = true;
	bool m_launched = false;
	bool m_opening = false;
	bool m_deciding = false;
	int m_attempts = 0;
	QString m_askedFor;		// запрос, по которому уже нажали кнопку
};
