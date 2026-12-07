// SPDX-License-Identifier: GPL-2.0-or-later
// Раздел «Настройки».

#pragma once

#include <optional>

#include <QWidget>

#include "ComputerCsv.h"

class MapData;
class MapWidget;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QVBoxLayout;
class QWidget;

class SettingsPage : public QWidget
{
	Q_OBJECT
public:
	// controls — скрытая строка состояния с прежними элементами управления
	SettingsPage(MapData& data, MapWidget& map, QWidget* controls, QWidget* parent = nullptr);

	// при каждом открытии раздела
	void refresh();

	// действия без диалогов; ими же пользуется проверка
	std::optional<QList<ComputerCsv::Row>> collectComputers(bool onlineOnly, int timeoutMs);
	bool savePlans(const QString& path);
	bool loadPlans(const QString& path, int& unmatched, QString& error);
	void setRecordingsFolder(const QString& folder);
	QStringList oldRecordings(int days) const;
	static QString importParameters(const QString& file);
	static QString credentialScript();
	static QString labSettingsFile();

private:
	// раздел списка: заголовок и строки; с именем — сворачиваемый, сначала закрыт
	std::pair<QWidget*, QVBoxLayout*> section(int icon, const QString& heading, const char* name = nullptr) const;
	QWidget* createMonitoring(QWidget* controls);
	QWidget* createAdministration();
	QWidget* createList();
	QWidget* createPlans();
	QWidget* createRecordings();
	QWidget* createExam();
	QWidget* createInstall();
	QWidget* createAbout();

	void exportComputers(bool onlineOnly);
	void importComputers();
	void reloadComputers();
	void deleteOldRecordings();
	bool hasFeature(const char* name) const;

	MapData& m_data;
	MapWidget& m_map;

	QString m_recordingsFolder;
	QLabel* m_recordingsInfo{nullptr};
	QComboBox* m_recordingsAge{nullptr};
	QLineEdit* m_examUrl{nullptr};
	QLabel* m_passwordState{nullptr};
	QPushButton* m_passwordButton{nullptr};
};
