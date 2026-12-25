// SPDX-License-Identifier: GPL-2.0-or-later
// Раздел «Android-устройства»: интерактивные доски с CaspianScreen. Список — счётчики, группы, карточки с живой
// картинкой экрана и групповые действия; щелчок по стрелке карточки открывает рабочее место устройства.

#pragma once

#include <QFrame>
#include <QHash>
#include <QSet>
#include <QTimer>
#include <QWidget>

#include "BoardLink.h"

class BoardShot;
class BoardWorkspace;
class QBoxLayout;
class QCheckBox;
class QGridLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QStackedWidget;


class BoardCard : public QFrame
{
	Q_OBJECT
public:
	BoardCard(BoardLink& link, const QString& ip, QWidget* parent = nullptr);

	QString ip() const { return m_ip; }
	void refresh(const Board& board);
	// нужно ли снимать экран: на связи, картинка включена, предыдущий снимок получен
	bool wantsShot() const;
	void requestShot();
	bool isSelected() const;
	void setSelected(bool selected);

signals:
	void openRequested(const QString& ip);
	void selectionChanged(const QString& ip, bool selected);

private:
	BoardLink& m_link;
	QString m_ip;
	BoardShot* m_shot;
	QCheckBox* m_select;
	QLabel* m_state;
	QLabel* m_group;
	QLabel* m_android;
	QLabel* m_title;
	QLabel* m_address;
	bool m_busy = false;
	bool m_capture = false;
	bool m_reachable = false;
};


class BoardsPage : public QWidget
{
	Q_OBJECT
public:
	explicit BoardsPage(QWidget* parent = nullptr);

	// карточки в сетке по ширине окна
	static constexpr int MinimumCard = 300;
	// значение фильтра «Без группы»
	static QString noGroup();

	BoardLink& link() { return m_link; }
	BoardWorkspace* workspace() const { return m_workspace; }
	int cardCount() const { return m_cards.size(); }
	BoardCard* card(const QString& ip) const { return m_cards.value(ip); }
	QStringList selected() const;

	void refresh();
	// окно «Подключить устройство»; ip — устройство, выбранное заранее
	void connectDevice(const QString& ip = QString());
	// окно «Показать мой экран»; boards — id устройств, на которых показ начинается сразу
	void castScreen(const QStringList& boards = {});
	// рабочее место устройства и возврат к списку
	void openWorkspace(const QString& ip);
	void showList();

protected:
	void resizeEvent(QResizeEvent* event) override;
	bool eventFilter(QObject* object, QEvent* event) override;

private:
	void rebuild();
	void rebuildChips(const QList<Board>& boards);
	void layoutCards();
	void updateSelection();
	void setNotice(const QString& text);
	// команда на все выбранные устройства; итог — одной строкой, а при отказах — окном со списком
	void runGroup(const QString& action, const QVariantMap& command);
	void groupMessage();
	void groupConfirm(const QString& action, const QString& text, const QVariantMap& command, const QString& confirm);

	BoardLink m_link;
	QTimer m_shots;
	QStackedWidget* m_pages;
	BoardWorkspace* m_workspace;
	QLineEdit* m_search;
	QLabel* m_notice;
	QTimer m_noticeTimer;
	QLabel* m_stats[4];
	QLabel* m_listTitle;
	QBoxLayout* m_chips;
	QString m_group;
	QFrame* m_bar;
	QLabel* m_barCount;
	QList<QPushButton*> m_barActions;
	QStackedWidget* m_stack;
	QLabel* m_emptyText;
	QScrollArea* m_scroll;
	QWidget* m_grid;
	QGridLayout* m_gridLayout;
	QHash<QString, BoardCard*> m_cards;
	QStringList m_order;
	QSet<QString> m_selected;
	int m_columns = 0;
	bool m_running = false;
};
