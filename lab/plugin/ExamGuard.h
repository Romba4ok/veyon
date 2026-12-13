// SPDX-License-Identifier: GPL-2.0-or-later
// Режим экзамена на ученическом ПК: сайт в Chrome (нет его — в Edge) на весь экран, из которого нельзя переключиться.
#pragma once

#include <QElapsedTimer>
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
	static bool isBlockedKey(unsigned int vk, bool ctrl, bool alt, bool programs = false);

	// политика Chrome и Edge: открывается только сайт экзамена (и его поддомены), остальное блокируется.
	// Ключ «имя/номер» — подраздел реестра со списком. Ученик не может писать в HKLM\...\Policies,
	// поэтому applyPolicy() и clearPolicy() вызывает veyon-server (права системы), а не ученический worker.
	using PolicyValues = QList<QPair<QString, QVariant>>;
	static PolicyValues policyValues(const QUrl& url);
	static QStringList policyKeys();
	static void applyPolicy(const QUrl& url);
	static void clearPolicy();

	// url может быть пустым, если экзамен только в программах (пути к .exe или их имена)
	bool start(const QUrl& url, const QStringList& programs = {});
	void stop();

private:
	void launchBrowser();
	void enforce();
	void enforcePrograms();
	void launchPrograms();

	QProcess m_browser;
	QTimer m_timer;
	QUrl m_url;
	QString m_profile;
	QStringList m_programs;
	QStringList m_names;	// имена разрешённых .exe
	QList<qint64> m_started;
	QElapsedTimer m_launched;
	void* m_lastWindow = nullptr;
};
