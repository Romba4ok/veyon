// SPDX-License-Identifier: GPL-2.0-or-later
// Рабочее место одного Android-устройства: экран в рамке, быстрые кнопки, питание, ввод текста, звук и яркость,
// сообщение, сайт, приложения, обслуживание и сведения об устройстве.

#pragma once

#include <QElapsedTimer>
#include <QFrame>
#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QTimer>

#include "BoardLink.h"
#include "MapTheme.h"

class BoardShot;
class QBoxLayout;
class QComboBox;
class QGridLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QSlider;
class QToolButton;

class BoardWorkspace : public QWidget
{
	Q_OBJECT
public:
	explicit BoardWorkspace(BoardLink& link, QWidget* parent = nullptr);

	// каталог для «Снимок» (проверка подставляет свой; по умолчанию «Изображения»)
	static void setScreenshotDirectory(const QString& path);

	// открыть устройство; пока открыто, идёт обновление картинки
	void open(const QString& ip);
	void stop();
	QString ip() const { return m_ip; }

	// устройство или его состояние изменились
	void refresh();

signals:
	void backRequested();
	// вывести сообщение на странице списка (подключено, сохранено…)
	void notice(const QString& text);
	// «Показать экран этого ПК»; board — id устройства
	void castRequested(const QString& board);

protected:
	void resizeEvent(QResizeEvent* event) override;

private:
	// карточка с заголовком; содержимое добавляется в её QVBoxLayout
	QFrame* panel(const QString& title, MapTheme::Icon icon);
	void send(const QVariantMap& command, const QString& done);
	void showNote(const QString& text, bool ok);
	void requestShot();
	void requestState();
	void applyState(const QJsonObject& state);
	void fillApps(const QJsonArray& apps);
	void rename();
	void testLink();
	void powerOffAdb();
	void saveScreenshot();
	void showMessageDialog();
	void arrange();
	void setCommandsEnabled(bool enabled);

	BoardLink& m_link;
	QString m_ip;
	QJsonObject m_state;
	BoardShot* m_shot;
	QLabel* m_title;
	QLabel* m_subtitle;
	QLabel* m_stateBadge;
	QLabel* m_note;
	QLabel* m_speed;
	QToolButton* m_keyboard;
	QToolButton* m_wide;
	QWidget* m_rail;
	QWidget* m_side;
	QScrollArea* m_scroll = nullptr;
	QBoxLayout* m_columns;
	QSlider* m_volume;
	QSlider* m_brightness;
	QLabel* m_volumeValue;
	QLabel* m_brightnessValue;
	QLabel* m_brightnessHint;
	QLineEdit* m_text;
	QLineEdit* m_site;
	QComboBox* m_apps;
	QGridLayout* m_about;
	QList<QWidget*> m_commands;
	QTimer m_loop;
	QTimer m_stateTimer;
	QTimer m_noteTimer;
	QTimer m_volumeTimer;
	QTimer m_brightnessTimer;
	QList<qint64> m_frames;
	QElapsedTimer m_roundTrip;
	int m_rtt = -1;
	bool m_busy = false;
	bool m_appsLoaded = false;
	bool m_reachable = false;
	bool m_capture = false;
	bool m_syncing = false;
};
