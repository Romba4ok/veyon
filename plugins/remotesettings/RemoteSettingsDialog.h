// SPDX-License-Identifier: GPL-2.0-or-later
// Окно «Панели управления». Все значения — только из ответов компьютеров: окно ничего о них не знает
// само, список настроек и их названия присылает agent.ps1.

#pragma once

#include <QDateTime>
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
class ShareHost;
class QCloseEvent;
class VeyonMasterInterface;

// изменения разрешены только администратору компьютера преподавателя
bool currentUserIsAdministrator();


class RemoteSettingsDialog : public QDialog
{
	Q_OBJECT
public:
	RemoteSettingsDialog(RemoteSettingsManager& manager, VeyonMasterInterface& master,
						 const ComputerControlInterfaceList& computers);

	void setTargets(const ComputerControlInterfaceList& computers);
	// «Установить программу» / «Обновить Veyon» на панели команд: открыть вкладку установки из папки (заявку оставляет lab.dll)
	void applyStartRequest();

protected:
	void closeEvent(QCloseEvent* event) override;

private:
	struct Answer {
		bool pending = true;
		QString error;
		QJsonObject data;
		QDateTime at;	// когда прочитано: прежние данные видны, пока идёт новое чтение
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
		// опасное изменение: подтверждение с красной кнопкой
		bool danger = false;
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
	// долгое читается только по кнопке: запрос по перечисленным настройкам и таблицам
	void loadDeep(const QString& id, const QStringList& ids);
	bool loading(const QString& id) const;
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
	void renderTabs(QVBoxLayout* page);
	// скрыта ли группа или таблица вкладкой (при поиске вкладки не прячут ничего)
	bool hiddenByTab(const QString& group, const QString& table = {}) const;
	void renderPassword(QVBoxLayout* page);
	void changePassword();
	void renderHome(QVBoxLayout* page);
	void renderProfiles(QVBoxLayout* page);
	void renderHistory(QVBoxLayout* page);
	void renderSavedSet(QVBoxLayout* page);
	void renderTiles(QVBoxLayout* page);
	Match compare(const QString& host, const QJsonArray& settings) const;
	void remember(const QMap<QString, Change>& changes);
	void forget(const QStringList& ids);
	void applySet();
	// профиль или набор: показывает, что изменится на каких ПК, и отправляет только отличающееся
	void applySettings(const QString& name, const QJsonArray& settings, const QString& scope);
	void addRow(QVBoxLayout* card, const QString& id, const QList<Item>& items);
	void setChange(const QString& id, const QJsonObject& setting, const QJsonValue& value, const QString& shown,
				   QLabel* note, bool same);

	void chooseTargets();
	// выбран другой раздел (пункт меню или вкладка «Администратора»): прочитать и показать
	void openCurrentCategory();
	static bool isAdminCategory(const QString& id);
	// remember — дописать отправленное в «Мой набор»
	void applyChanges(bool remember);
	void runAction(const QString& id, const QJsonObject& setting);
	// changes — по адресу компьютера
	bool send(const QHash<QString, QJsonArray>& changes, const QString& scope, const QString& question,
			  bool destructive);
	void restorePrevious(const QList<int>& rows);
	void retryFailed();
	// неудачные операции одной задачи журнала (из её записей; у текущей - точно как отправлено)
	void retryBatch(const QString& batch);
	void exportHistory();
	void captureProfile();
	void finishCapture();
	void applyProfile(const QString& name);
	void editProfile(const QString& name);
	void applyMode(const QString& mode);
	void renderModes(QVBoxLayout* page);
	// установка из временной общей папки на ПК преподавателя
	void renderShareInstall(QVBoxLayout* page);
	void startShareInstall();
	void shareProgress();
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
	// журнал: открытая задача (пусто - список задач)
	QString m_historyBatch;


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
	QPushButton* m_addToSet;
	QListWidgetItem* m_adminHeader = nullptr;
	QString m_adminCategory = QStringLiteral("accounts"); // открытая вкладка «Администратора»
	// короткое сообщение в полосе изменений
	QString m_note;
	// выбранная вкладка в каждом разделе
	QHash<QString, int> m_tabs;
	ShareHost* m_share = nullptr;
	QString m_shareFolder;
	QString m_shareFile;
	int m_shareMode = 0;
	QString m_shareArgs;
	QString m_shareStatus;
	bool m_shareSent = false;
	// «Обновить Veyon»: установщик запускается отдельной задачей на ПК, папка держится открытой, пока он читает файл
	bool m_shareUpdate = false;
	QDateTime m_shareHoldUntil;
	QTimer* m_render;
};
