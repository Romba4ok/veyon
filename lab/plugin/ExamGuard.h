// SPDX-License-Identifier: GPL-2.0-or-later
// Режим экзамена на ученическом ПК: сайт в Edge на весь экран, из которого нельзя переключиться.
#pragma once

#include <QProcess>
#include <QTimer>
#include <QUrl>

#include <functional>

class ExamGuard : public QObject
{
public:
	explicit ExamGuard(QObject* parent = nullptr);
	~ExamGuard() override;

	static bool isAllowedUrl(const QUrl& url);
	// vk — виртуальный код клавиши Windows
	static bool isBlockedKey(unsigned int vk, bool ctrl, bool alt);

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
