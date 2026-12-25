// SPDX-License-Identifier: GPL-2.0-or-later
// «Экран доски» в версии только для показа (страница «Трансляция»): картинка экрана привязанной доски и управление ею
// мышью и клавиатурой ПК. Снимки и команды идут через программу трансляции (caspian-host: /api/board/shot|cmd -> доске
// /h/shot|cmd с подписью этого ПК), новых привязок не нужно. На доске один раз включают «Спец. возможности → CaspianScreen».

#pragma once

#include <QDialog>
#include <QTimer>
#include <QVariantMap>

#include "BoardHost.h"

class BoardShot;
class QLabel;

class BoardScreenDialog : public QDialog
{
	Q_OBJECT
public:
	BoardScreenDialog(const QString& devId, const QString& name, QWidget* parent = nullptr);

protected:
	void showEvent(QShowEvent* event) override;
	void hideEvent(QHideEvent* event) override;

private:
	void next();
	void send(const QVariantMap& command);
	void scroll(double x, double y, double dx, double dy); // прокрутка на доске: свайп пальцем на dx, dy долей экрана
	// непрерывный штрих (рисование, перетаскивание): нажатие держится, пока нажата кнопка мыши; команды уходят по одной
	void queue(const QVariantMap& command);
	void pump();
	void flushStroke();

	QString m_dev;
	BoardHost m_host;
	BoardShot* m_shot;
	QLabel* m_status;
	QTimer m_timer;
	bool m_waiting = false;
	QTimer m_wheelTimer;			// колесо мыши: шаги копятся 120 мс и уходят одним свайпом
	double m_wheelX = 0.5, m_wheelY = 0.5, m_wheelSteps = 0;
	bool m_wheelHorizontal = false;
	bool m_running = false;
	QList<QVariantMap> m_queue;
	bool m_sending = false;
	bool m_stroking = false;		// палец на доске (отправлено down)
	QPointF m_pressPoint;
	QStringList m_strokePoints;		// ещё не отправленные точки штриха
	QTimer m_strokeTimer;
};
