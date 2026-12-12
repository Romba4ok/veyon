// SPDX-License-Identifier: GPL-2.0-or-later
// Режим экзамена на ученическом ПК: сайт в Chrome (нет его — в Edge) на весь экран, из которого нельзя переключиться.
#pragma once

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
	static bool isBlockedKey(unsigned int vk, bool ctrl, bool alt);

	// политика Chrome и Edge: открывается только сайт экзамена (и его поддомены), остальное блокируется.
	// Ключ «имя/номер» — подраздел реестра со списком. Ученик не может писать в HKLM\...\Policies,
	// поэтому applyPolicy() и clearPolicy() вызывает veyon-server (права системы), а не ученический worker.
	using PolicyValues = QList<QPair<QString, QVariant>>;
	static PolicyValues policyValues(const QUrl& url);
	static QStringList policyKeys();
	static void applyPolicy(const QUrl& url);
	static void clearPolicy();

	bool start(const QUrl& url);
	void stop();

private:
	void launchBrowser();
	void enforce();

	QProcess m_browser;
	QTimer m_timer;
	QUrl m_url;
	QString m_profile;
};
