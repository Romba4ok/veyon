// SPDX-License-Identifier: GPL-2.0-or-later
// Список программ, установленных на выбранных компьютерах, с поиском. Компьютеры спрашивает lab.dll:
// окно находит его среди загруженных плагинов, поэтому один и тот же список работает в разных DLL.

#pragma once

#include <functional>

#include <QMap>
#include <QSet>
#include <QWidget>

#include "ComputerControlInterface.h"

class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QTimer;

class ProgramPicker : public QWidget
{
	Q_OBJECT
public:
	explicit ProgramPicker(const ComputerControlInterfaceList& computers, QWidget* parent = nullptr);

	std::function<void(const QString& name, const QString& path)> picked;

	// Выбор с отметками: щелчок ставит и снимает галочку, а набранное, чего нет в списке, добавляется
	// строкой «Добавить» или Enter. parse разбирает набранное; пустой ответ — не принято.
	void setCheckable(const std::function<QStringList(const QString& typed)>& parse);
	// известные заранее записи (недавние): показываются сверху без галочки
	void offer(const QStringList& values);
	QStringList chosen() const
	{
		return m_chosen;
	}
	void setChosen(const QStringList& values);
	// убрать из списка предложенное и не отмеченное
	void forget();
	// набранное и ещё не добавленное — перед запуском команды; false — parse его не принял
	bool commit();

	bool quotePaths = false;	// пути из списка — в кавычках, как их запускает команда
	std::function<void()> changed;

protected:
	bool eventFilter(QObject* watched, QEvent* event) override;

public Q_SLOTS:
	// programs — строки «название\tпуть к .exe»
	void receive(const QString& host, const QStringList& programs);

private:
	struct Program {
		QString path;
		QSet<QString> hosts;
	};

	void refresh();
	void refreshChecks(const QString& needle);
	void activate(const QListWidgetItem* item);
	QString title(const QString& value) const;

	std::function<QStringList(const QString&)> m_parse;	// есть только в выборе с отметками
	QStringList m_pinned;	// порядок верхних строк: не меняется от щелчков, чтобы список не прыгал
	QStringList m_chosen;
	QMap<QString, Program> m_programs;	// по названию, в порядке алфавита
	QSet<QString> m_expected;
	QSet<QString> m_answered;
	QLineEdit* m_search;
	QListWidget* m_list;
	QLabel* m_status;
	QTimer* m_timeout;
};
