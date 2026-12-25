// SPDX-License-Identifier: GPL-2.0-or-later
// Картинка экрана устройства: в карточке — тёмная плитка, в рабочем месте — экран в рамке, по которому можно
// щёлкать (касание), перетаскивать (свайп) и печатать с клавиатуры ПК.

#pragma once

#include <QPixmap>
#include <QWidget>

class BoardShot : public QWidget
{
	Q_OBJECT
public:
	explicit BoardShot(QWidget* parent = nullptr);

	// карточка списка: плитка 16:9, касаний нет
	void setCompact();
	// рабочее место: рамка вокруг экрана, касания и клавиатура
	void setInteractive();

	void setPicture(const QPixmap& picture);
	bool hasPicture() const { return m_picture.isNull() == false; }
	QPixmap picture() const { return m_picture; }
	void setPlaceholder(const QString& text);
	QString placeholder() const { return m_placeholder; }
	void setDim(bool dim);

	// область, занятая картинкой внутри виджета
	QRectF pictureRect() const;

	bool hasHeightForWidth() const override { return m_compact; }
	int heightForWidth(int width) const override { return width * 9 / 16; }
	QSize minimumSizeHint() const override;

signals:
	// координаты 0..1 внутри картинки
	void gesture(double x0, double y0, double x1, double y1, int milliseconds);
	// то же нажатие по ходу дела (окно «Экран доски» рисует ими непрерывный штрих): нажали, ведут, координаты 0..1
	void pressed(double x, double y);
	void dragged(double x, double y);
	// клавиатура ПК: напечатанный текст и клавиши (имена как у KeyboardEvent: Backspace, Enter, ArrowLeft…)
	void typed(const QString& text);
	void keyPressed(const QString& key);
	// колесо мыши над картинкой: точка 0..1 и шаги (по 120 единиц колеса; вверх - положительные), horizontal - Shift или колесо вбок
	void wheeled(double x, double y, double steps, bool horizontal);
	// правая и средняя кнопки мыши (в окне «Экран доски» - «Назад» и «Домой»)
	void otherButton(Qt::MouseButton button);
	void pasteRequested();
	// карточка списка: двойной щелчок по картинке (открыть экран устройства)
	void activated();

protected:
	void paintEvent(QPaintEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void mouseReleaseEvent(QMouseEvent* event) override;
	void keyPressEvent(QKeyEvent* event) override;
	void wheelEvent(QWheelEvent* event) override;
	void mouseMoveEvent(QMouseEvent* event) override;
	void mouseDoubleClickEvent(QMouseEvent* event) override;

private:
	QPixmap m_picture;
	QString m_placeholder;
	bool m_dim = false;
	bool m_compact = true;
	QPointF m_start;
	qint64 m_startTime = 0;
};
