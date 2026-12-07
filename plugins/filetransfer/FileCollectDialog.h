// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QTimer>

#include "CollectOptions.h"
#include "CommandDialog.h"

class FileCollectController;
class QButtonGroup;
class QCheckBox;
class QComboBox;
class QGridLayout;
class QLineEdit;
class QScrollArea;
class QSpinBox;

// настройка сбора: слева — что берём с ученических ПК, справа — куда кладём у себя
class FileCollectDialog : public CommandDialog
{
	Q_OBJECT
public:
	FileCollectDialog(FileCollectController& controller, VeyonMasterInterface& master,
					  const ComputerControlInterfaceList& computers);

	// сколько из выбранных ПК сейчас можно опросить
	static bool isAvailable(const ComputerControlInterface::Pointer& computer);

	void setVisible(bool visible) override;

protected:
	void showEvent(QShowEvent* event) override;

private:
	QWidget* createSourceColumn();
	QWidget* createDestinationColumn();
	void createAdvanced(QVBoxLayout* into);
	void showRecent();
	void selectSource(const QString& source);
	// путь, который уйдёт ученическому ПК
	QString source() const;
	CollectOptions options() const;
	QString collectionName(const QDateTime& now) const;
	// пустая строка — всё в порядке
	QString checkDestination(QString* note) const;
	void refresh();
	void refreshPreview();
	void fitHeight();
	void start();

	FileCollectController& m_controller;
	QScrollArea* m_scroll;
	QWidget* m_content;
	QButtonGroup* m_sources;
	QLineEdit* m_path;
	QLabel* m_sourceHint;
	QLabel* m_sourceError;
	QGridLayout* m_recent;
	QWidget* m_recentBox;
	QButtonGroup* m_categories;
	QLineEdit* m_extensions;
	QLabel* m_extensionsError;
	QLineEdit* m_destination;
	QLabel* m_destinationNote;
	QLabel* m_destinationError;
	QComboBox* m_layoutBox;
	QLineEdit* m_name;
	QLabel* m_nameError;
	QCheckBox* m_dated;
	QLabel* m_preview;
	QCheckBox* m_recursive;
	QCheckBox* m_keepStructure;
	QCheckBox* m_skipTemporary;
	QCheckBox* m_limit;
	QSpinBox* m_limitValue;
	QComboBox* m_conflict;
	QTimer m_timer;
	// проверка папки пишет пробный файл, поэтому не на каждую букву
	QTimer m_destinationTimer;
	QString m_destinationProblem;
};
