// Veyon - ShareHost.h
// Временная общая папка на ПК преподавателя для установки программ по сети. SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QObject>
#include <QStringList>

class QTimer;

// Помощник с правами администратора открывает папку только на чтение под временной записью и закрывает её по сигналу
// или при выходе Master. Пароль записи живёт только в памяти этого объекта.
class ShareHost : public QObject
{
	Q_OBJECT
public:
	struct Info {
		QString user;
		QString password;
		QString share;
		QString computer;
		QStringList addresses;
	};

	explicit ShareHost(QObject* parent = nullptr);
	~ShareHost() override;

	// открыть папку (запрос прав администратора); дальше сигнал ready или failed
	void start(const QString& folder);
	// закрыть папку; сигнал stopped придёт, когда помощник действительно всё убрал
	void stop();
	bool active() const
	{
		return m_active;
	}

	// осталось от прошлого раза (аварийное завершение): открытая папка или запись
	static bool hasLeftovers();
	// убрать остатки (запрос прав администратора)
	void cleanupLeftovers();

Q_SIGNALS:
	void ready(const ShareHost::Info& info);
	void failed(const QString& error);
	void stopped();

private:
	static QString stateDirectory();
	bool launch(const QString& mode, const QString& folder);
	void pollResult();
	void pollClosed();

	QTimer* m_timer;
	int m_waited = 0;
	bool m_active = false;
	bool m_stopping = false;
};
