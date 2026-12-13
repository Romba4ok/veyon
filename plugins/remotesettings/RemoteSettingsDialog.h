// SPDX-License-Identifier: GPL-2.0-or-later
// Окно «Панели управления». Все значения — только из ответов компьютеров: окно ничего о них не знает
// само, список настроек и их названия присылает agent.ps1.

#pragma once

#include <QDialog>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QUuid>

#include "ComputerControlInterface.h"

class QCheckBox;
class QFrame;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QScrollArea;
class QTimer;
class QVBoxLayout;
class QComboBox;
class RemoteSettingsManager;
class VeyonMasterInterface;

class RemoteSettingsDialog : public QDialog
{
	Q_OBJECT
public:
	RemoteSettingsDialog(RemoteSettingsManager& manager, VeyonMasterInterface& master,
						 const ComputerControlInterfaceList& computers);

	void setTargets(const ComputerControlInterfaceList& computers);

private:
	struct Answer {
		bool pending = true;
		QString error;
		QJsonObject data;
	};
	// что ответил один компьютер об одной настройке
	struct Item {
		QString computer;
		QJsonObject setting;
	};
	struct Change {
		QJsonValue value;
		QString title;
		QString shown;
		bool user = false;
		QString category;
	};
	// сравнение одного компьютера с набором настроек
	struct Match {
		bool pending = false;
		QString error;
		int matched = 0;
		// строки «настройка, в наборе, на компьютере»
		QList<QStringList> differences;
	};

	QString category() const;
	void showCategory(const QString& id);
	void load(const QString& id, bool force);
	// все разделы сразу, чтобы данные были готовы к моменту, когда их откроют
	void loadAll(bool force);
	// хоть один компьютер уже прислал этот раздел
	bool answered(const QString& id) const;
	// что писать вместо значения, пока его нет
	QString waiting(const QString& id) const;
	void received(const QString& host, const QString& category, const QString& error, const QJsonObject& answer);
	void scheduleRender();
	void render();
	void updateHeader();
	void updateFooter();

	void renderSettings(QVBoxLayout* page);
	void renderTables(QVBoxLayout* page);
	void renderPassword(QVBoxLayout* page);
	void renderCleanup(QVBoxLayout* page);
	void changePassword();
	void cleanUp();
	void renderHome(QVBoxLayout* page);
	void renderProfiles(QVBoxLayout* page);
	void renderHistory(QVBoxLayout* page);
	void renderSavedSet(QVBoxLayout* page);
	void renderTiles(QVBoxLayout* page);
	Match compare(const QString& host, const QJsonArray& settings) const;
	void remember(const QMap<QString, Change>& changes);
	void forget(const QStringList& ids);
	void applySet();
	void addRow(QVBoxLayout* card, const QString& id, const QList<Item>& items);
	void setChange(const QString& id, const QJsonObject& setting, const QJsonValue& value, const QString& shown,
				   QLabel* note, bool same);

	void chooseTargets();
	// remember — дописать отправленное в «Мой набор»
	void applyChanges(bool remember);
	void runAction(const QString& id, const QJsonObject& setting);
	// changes — по адресу компьютера
	bool send(const QHash<QString, QJsonArray>& changes, const QString& scope, const QString& question,
			  bool destructive);
	void restorePrevious(const QList<int>& rows);
	void retryFailed();
	void exportHistory();
	void captureProfile();
	void finishCapture();
	void applyProfile(const QString& name);
	bool mayChange();

	ComputerControlInterface::Pointer computer(const QString& host) const;

	RemoteSettingsManager& m_manager;
	VeyonMasterInterface& m_master;
	ComputerControlInterfaceList m_targets;
	const bool m_isAdministrator;

	QHash<QString, QHash<QString, Answer>> m_answers;
	QMap<QString, Change> m_changes;
	QHash<QString, QByteArray> m_previews;

	// последняя отправка: для повтора неудачных
	QHash<QString, QJsonArray> m_sent;
	QString m_sentScope;
	QUuid m_batch;

	// что входит в уборку после пары
	bool m_cleanSignOut = true;
	bool m_cleanPasswords = false;
	bool m_cleanWallpaper = true;

	QString m_captureName;
	QString m_captureHost;
	QString m_checkProfile;
	QString m_selectedProfile;

	QListWidget* m_nav;
	QPushButton* m_computers;
	QLabel* m_title;
	QFrame* m_bar;
	QLabel* m_summary;
	QLineEdit* m_search;
	QScrollArea* m_scroll;
	QLabel* m_status;
	QComboBox* m_scope;
	QPushButton* m_apply;
	QPushButton* m_revert;
	QCheckBox* m_remember;
	QTimer* m_render;
};
