// SPDX-License-Identifier: GPL-2.0-or-later
// «Подключить устройство»: код на этом ПК (доска вводит его в приложении), по коду с экрана доски (ключ уходит по сети),
// по ADB по сети (порт 5555) или по USB.

#pragma once

#include <QDialog>

#include "BoardHost.h"
#include "BoardLink.h"

class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QStackedWidget;

class BoardConnectDialog : public QDialog
{
	Q_OBJECT
public:
	enum Mode { HostMode, CodeMode, NetworkMode, UsbMode };

	// ip — доска, выбранная заранее (из меню карточки)
	BoardConnectDialog(BoardLink& link, const QString& ip, QWidget* parent = nullptr);

	// что сообщить после успеха
	QString message() const { return m_message; }

protected:
	void done(int result) override;

private:
	void setMode(Mode mode);
	void updateHost();
	void fillList();
	void run();
	void fail(const QString& text);
	void succeed(const QString& text);
	QString selectedIp() const;

	BoardLink& m_link;
	QString m_message;
	Mode m_mode = HostMode;
	QString m_preselected;
	QPushButton* m_modes[4];
	QStackedWidget* m_pages;
	QListWidget* m_list;
	QLineEdit* m_code;
	QLineEdit* m_address;
	QLabel* m_adbNote;
	QLabel* m_usbNote;
	QLabel* m_error;
	QPushButton* m_go;
	QPushButton* m_cancel;
	bool m_running = false;

	// «Код на этом ПК»
	BoardHost m_host;
	QLabel* m_hostName;
	QLabel* m_hostAddress;
	QLabel* m_hostCode;
	QLabel* m_hostTimer;
	QLabel* m_hostNote;
	QLabel* m_hostProblem;
	QLabel* m_hostRequest;
	QLabel* m_hostSas;
	QWidget* m_hostCodeBox;
	QWidget* m_hostRequestBox;
	QPushButton* m_hostRenew;
	QPushButton* m_hostPick;
};
