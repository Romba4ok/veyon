// SPDX-License-Identifier: GPL-2.0-or-later
// Режим экзамена на ученическом ПК: сайты в Chrome (нет его — в Edge). Один сайт открывается на весь экран,
// несколько — вкладками одного окна; в другие окна переключиться нельзя.
#pragma once

#include <QElapsedTimer>
#include <QList>
#include <QProcess>
#include <QTimer>
#include <QPair>
#include <QUrl>
#include <QVariant>

#include <functional>

class ExamGuard : public QObject
{
public:
	explicit ExamGuard(QObject* parent = nullptr);
	~ExamGuard() override;

	static bool isAllowedUrl(const QUrl& url);
	// vk — виртуальный код клавиши Windows
	// programs — экзамен в программах: переключаться между ними и их горячие клавиши можно
	// inBrowser — активно окно браузера экзамена: в нём и при экзамене с программами действуют правила сайта
	// открыто ли меню «Пуск»; вынесено ради selftest: вызов системы уже ронял обработчик экзамена
	static bool isStartMenuOpen();
	static bool isBlockedKey(unsigned int vk, bool ctrl, bool alt, bool programs = false, bool inBrowser = false);

	// политика Chrome и Edge: открываются только сайты экзамена (и их поддомены), остальное блокируется.
	// Ключ «имя/номер» — подраздел реестра со списком. Ученик не может писать в HKLM\...\Policies,
	// поэтому applyPolicy() и clearPolicy() вызывает veyon-server (права системы), а не ученический worker.
	using PolicyValues = QList<QPair<QString, QVariant>>;
	static PolicyValues policyValues(const QList<QUrl>& sites);
	static QStringList policyKeys();
	static void applyPolicy(const QList<QUrl>& sites);
	static void clearPolicy();

	// сайтов может не быть, если экзамен только в программах (пути к .exe или их имена)
	bool start(const QList<QUrl>& sites, const QStringList& programs = {});
	void stop();

private:
	void launchBrowser();
	void enforce();
	void enforcePrograms();
	void launchPrograms();
	qint64 launchProgram(const QString& program);
	void reopenClosedPrograms();

	QProcess m_browser;
	QTimer m_timer;
	QList<QUrl> m_sites;
	QString m_profile;
	QStringList m_programs;
	QStringList m_names;	// имена разрешённых .exe
	QList<qint64> m_started;	// по одному на программу, 0 — не запустилась
	QList<bool> m_seen;	// программа уже работала: только такую открываем снова
	QElapsedTimer m_launched;
	void* m_lastWindow = nullptr;
};
