// SPDX-FileCopyrightText: 2006-2026 Tobias Junghans <tobydox@veyon.io>
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QFrame>

#include "ComputerControlInterface.h"

class QAction;
class QActionGroup;
class QLabel;
class QPushButton;

class VncView;
class VncViewWidget;
class RemoteAccessWidget;

// clazy:excludeall=ctor-missing-parent-argument

// единственная панель окна: компьютер, режим, состояние подключения и команды
class RemoteAccessWidgetToolBar : public QFrame
{
	Q_OBJECT
public:
	RemoteAccessWidgetToolBar(RemoteAccessWidget* parent, bool showViewOnlyToggleButton);
	~RemoteAccessWidgetToolBar() override = default;

	void showMode(bool viewOnly);
	void showNextScreen(int step);
	void leaveFullScreen();
	void showConnection(const QString& text, const QColor& color);

private:
	void updateScreens();
	void typeAdminPassword();

	RemoteAccessWidget* m_parent;

	QFrame* m_modeBadge{nullptr};
	QLabel* m_modeIcon{nullptr};
	QLabel* m_modeText{nullptr};
	QLabel* m_statusDot{nullptr};
	QLabel* m_statusText{nullptr};
	QPushButton* m_screenButton{nullptr};
	QAction* m_shortcuts{nullptr};
	QAction* m_password{nullptr};
	QPushButton* m_fullScreenButton{nullptr};
	QPushButton* m_controlButton{nullptr};

	QActionGroup* m_screenSelectActions{nullptr};
};



class RemoteAccessWidget : public QWidget
{
	Q_OBJECT
public:
	explicit RemoteAccessWidget(const ComputerControlInterface::Pointer& computerControlInterface,
								bool startViewOnly, bool showViewOnlyToggleButton);
	~RemoteAccessWidget() override;

	ComputerControlInterface::Pointer computerControlInterface() const
	{
		return m_computerControlInterface;
	}

	VncView* vncView() const;

	// выбранный режим; сам VncViewWidget временно становится «только просмотр», пока не в фокусе
	bool isViewOnly() const
	{
		return m_viewOnly;
	}

	void toggleFullScreen(bool);
	void setViewOnly(bool viewOnly);
	void takeScreenshot();

protected:
	bool eventFilter(QObject* object, QEvent* event) override;

private:
	static constexpr int StageMargin = 16;

	void placeView();
	void updateSize();
	void updateRemoteAccessTitle();
	void updateConnectionState();

	ComputerControlInterface::Pointer m_computerControlInterface;
	QWidget* m_stage;
	VncViewWidget* m_vncView;
	RemoteAccessWidgetToolBar* m_toolBar;
	bool m_viewOnly{true};
};
