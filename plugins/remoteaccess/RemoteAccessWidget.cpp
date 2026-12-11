// SPDX-FileCopyrightText: 2006-2026 Tobias Junghans <tobydox@veyon.io>
// SPDX-License-Identifier: GPL-2.0-or-later

#include <QActionGroup>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QScreen>
#include <QStyle>
#include <QVBoxLayout>

#include "Computer.h"
#include "ComputerControlInterface.h"
#include "AdminCredential.h"
#include "MapTheme.h"
#include "PlatformCoreFunctions.h"
#include "RemoteAccessWidget.h"
#include "Screenshot.h"
#include "VeyonConfiguration.h"
#include "VeyonConnection.h"
#include "VncConnection.h"
#include "VeyonMasterInterface.h"
#include "VncViewWidget.h"


using MapTheme::Icon;


namespace
{

// если в «Настройках» пароль не сохранён: только в памяти, забывается при закрытии Master
QString adminPassword;

void applyTheme(QWidget* widget, const QString& extra)
{
	auto font = widget->font();
	font.setFamilies({QStringLiteral("Inter"), QStringLiteral("Segoe UI")});
	widget->setFont(font);
	widget->setPalette(MapTheme::palette());
	widget->setStyleSheet(MapTheme::styleSheet() + MapTheme::resolve(extra));
}


// щелчок мышью не забирает фокус у удалённого экрана, с клавиатуры кнопки достижимы по Tab
QPushButton* setup(QPushButton* button, const char* name, Icon icon)
{
	button->setObjectName(QLatin1String(name));
	button->setCursor(Qt::PointingHandCursor);
	button->setFocusPolicy(Qt::TabFocus);
	button->setAutoDefault(false);
	button->setIconSize({20, 20});
	MapTheme::setPicture(button, icon);
	return button;
}

}



RemoteAccessWidgetToolBar::RemoteAccessWidgetToolBar(RemoteAccessWidget* parent, bool showViewOnlyToggleButton) :
	QFrame(parent),
	m_parent(parent),
	m_screenSelectActions(new QActionGroup(this))
{
	setObjectName(QStringLiteral("remoteHeader"));

	auto layout = new QHBoxLayout(this);
	layout->setContentsMargins(16, 8, 16, 8);
	layout->setSpacing(8);

	auto computerIcon = new QLabel;
	computerIcon->setObjectName(QStringLiteral("remoteComputer"));
	computerIcon->setAlignment(Qt::AlignCenter);
	computerIcon->setFixedSize(40, 40);
	computerIcon->setPixmap(MapTheme::icon(Icon::Monitor, MapTheme::PrimaryText).pixmap(24, 24));
	layout->addWidget(computerIcon);

	const auto computerControlInterface = parent->computerControlInterface();

	auto name = new QLabel(computerControlInterface->computerName());
	name->setObjectName(QStringLiteral("remoteName"));
	name->setToolTip(computerControlInterface->computer().location());
	auto identity = new QVBoxLayout;
	identity->setSpacing(0);
	identity->addWidget(name);
	m_statusDot = new QLabel(QStringLiteral("●"));
	m_statusText = new QLabel;
	m_statusText->setObjectName(QStringLiteral("connectionState"));
	auto connection = new QHBoxLayout;
	connection->setSpacing(4);
	connection->addWidget(m_statusDot);
	connection->addWidget(m_statusText);
	connection->addStretch();
	identity->addLayout(connection);
	layout->addLayout(identity);
	layout->addSpacing(8);

	m_modeBadge = new QFrame;
	m_modeBadge->setObjectName(QStringLiteral("modeBadge"));
	auto badge = new QHBoxLayout(m_modeBadge);
	badge->setContentsMargins(12, 6, 12, 6);
	badge->setSpacing(8);
	m_modeIcon = new QLabel;
	m_modeText = new QLabel;
	m_modeText->setObjectName(QStringLiteral("modeText"));
	badge->addWidget(m_modeIcon);
	badge->addWidget(m_modeText);
	layout->addWidget(m_modeBadge);
	layout->addStretch();

	auto vncView = parent->vncView();

	m_screenButton = setup(new MapTheme::MenuButton(QStringLiteral("Все экраны")), "screens", Icon::Monitor);
	m_screenButton->setAccessibleName(QStringLiteral("Выбор экрана"));
	m_screenButton->setMenu(new QMenu(m_screenButton));
	layout->addWidget(m_screenButton);

	m_fullScreenButton = setup(new QPushButton(QStringLiteral("На весь экран")), "fullScreen", Icon::Fullscreen);
	m_fullScreenButton->setCheckable(true);
	connect(m_fullScreenButton, &QPushButton::toggled, parent, &RemoteAccessWidget::toggleFullScreen);
	connect(m_fullScreenButton, &QPushButton::toggled, this, [this](bool on) {
		m_fullScreenButton->setText(on ? QStringLiteral("  В окне") : QStringLiteral("  На весь экран"));
	});
	layout->addWidget(m_fullScreenButton);

	auto tools = setup(new MapTheme::MenuButton(QStringLiteral("Инструменты       ")), "tools", Icon::Gear);
	auto toolsMenu = new QMenu(tools);
	toolsMenu->setObjectName(QStringLiteral("toolsMenu"));
	auto screenshot = toolsMenu->addAction(MapTheme::icon(Icon::Camera), QStringLiteral("Снимок экрана"),
										   parent, &RemoteAccessWidget::takeScreenshot);
	screenshot->setObjectName(QStringLiteral("screenshot"));
	auto shortcutMenu = toolsMenu->addMenu(MapTheme::icon(Icon::Keyboard), QStringLiteral("Сочетания клавиш"));
	m_shortcuts = shortcutMenu->menuAction();
	m_shortcuts->setObjectName(QStringLiteral("shortcuts"));
	const std::pair<const char*, VncView::Shortcut> shortcuts[] = {
		{"Ctrl+Alt+Del", VncView::ShortcutCtrlAltDel},
		{"Ctrl+Esc", VncView::ShortcutCtrlEscape},
		{"Alt+Tab", VncView::ShortcutAltTab},
		{"Alt+F4", VncView::ShortcutAltF4},
		{"Win+Tab", VncView::ShortcutWinTab},
		{"Win", VncView::ShortcutWin},
		{"Menu", VncView::ShortcutMenu},
		{"Alt+Ctrl+F1", VncView::ShortcutAltCtrlF1}};
	for (const auto& [title, shortcut] : shortcuts)
	{
		shortcutMenu->addAction(QLatin1String(title), this, [vncView, shortcut = shortcut]() { vncView->sendShortcut(shortcut); });
	}
	auto passwordMenu = toolsMenu->addMenu(MapTheme::icon(Icon::Keyboard), QStringLiteral("Пароль админа"));
	m_password = passwordMenu->menuAction();
	m_password->setObjectName(QStringLiteral("adminPassword"));
	passwordMenu->addAction(QStringLiteral("Ввести и нажать Enter"), this, &RemoteAccessWidgetToolBar::typeAdminPassword);
	passwordMenu->addAction(QStringLiteral("Забыть пароль"), this, []() { adminPassword.clear(); });
	tools->setMenu(toolsMenu);
	layout->addWidget(tools);

	if (showViewOnlyToggleButton)
	{
		auto take = new QPushButton(QStringLiteral("Взять управление"));
		take->setProperty("kind", QStringLiteral("primary"));
		m_controlButton = setup(take, "takeControl", Icon::Cursor);
		connect(m_controlButton, &QPushButton::clicked, parent, [parent]() { parent->setViewOnly(parent->isViewOnly() == false); });
		layout->addWidget(m_controlButton);
	}

	applyTheme(this, QStringLiteral(
		"#remoteHeader { background: @Surface; border: none; border-bottom: 1px solid @Border; }"
		"#remoteName { font-family: Manrope; font-size: 19px; font-weight: 800; }"
		"#remoteComputer { background: @PrimaryLight; border-radius: 10px; }"
		"#connectionState { font-size: 13px; color: @TextSecondary; }"
		"#remoteHeader QMenu { font-size: 15px; }"
		"#modeBadge { background: @Neutral; border-radius: 8px; }"
		"#modeBadge QLabel { color: @TextPrimary; font-weight: 600; background: transparent; }"
		"#remoteHeader QPushButton[kind=\"primary\"]:focus { border-color: @Primary; }"
		"#modeBadge[control=\"true\"] { background: @PrimaryLight; border-left: 3px solid @ActionFill; }"
		"#modeBadge[control=\"true\"] QLabel { color: @PrimaryText; }"));

	updateScreens();
	connect(computerControlInterface.data(), &ComputerControlInterface::screensChanged,
			this, &RemoteAccessWidgetToolBar::updateScreens);
}



void RemoteAccessWidgetToolBar::showMode(bool viewOnly)
{
	m_modeText->setText(viewOnly ? QStringLiteral("Только просмотр") : QStringLiteral("Управление"));
	m_modeIcon->setPixmap(MapTheme::icon(viewOnly ? Icon::Eye : Icon::Cursor,
										 viewOnly ? MapTheme::TextPrimary : MapTheme::PrimaryText).pixmap(20, 20));
	m_modeBadge->setProperty("control", viewOnly == false);
	for (QWidget* widget : {static_cast<QWidget*>(m_modeBadge), static_cast<QWidget*>(m_modeText)})
	{
		widget->style()->unpolish(widget);
		widget->style()->polish(widget);
	}

	m_shortcuts->setVisible(viewOnly == false);
	m_password->setVisible(viewOnly == false);

	if (m_controlButton)
	{
		m_controlButton->setText(viewOnly ? QStringLiteral("  Взять управление") : QStringLiteral("  Вернуться к просмотру"));
		MapTheme::setPicture(m_controlButton, viewOnly ? Icon::Cursor : Icon::Eye);
	}
}



void RemoteAccessWidgetToolBar::typeAdminPassword()
{
	auto password = AdminCredential::password();
	if (password.isEmpty() && adminPassword.isEmpty())
	{
		adminPassword = QInputDialog::getText(this, QStringLiteral("Пароль админа"),
											  QStringLiteral("Пароль админа ученических ПК (запомнится до закрытия Veyon):"),
											  QLineEdit::Password);
	}

	const auto connection = m_parent->vncView()->connection();
	if (connection == nullptr)
	{
		return;
	}

	if (password.isEmpty())
	{
		password = adminPassword;
	}
	for (const auto character : std::as_const(password))
	{
		const VncConnection::KeyCode code = character.unicode();
		const auto key = code <= 0xFF ? code : 0x01000000 | code;
		connection->keyEvent(key, true);
		connection->keyEvent(key, false);
	}
	// сразу подтверждаем окно, чтобы не нажимать Enter на каждом ПК
	constexpr VncConnection::KeyCode Return = 0xff0d;
	connection->keyEvent(Return, true);
	connection->keyEvent(Return, false);
}



void RemoteAccessWidgetToolBar::showNextScreen(int step)
{
	const auto actions = m_screenSelectActions->actions();
	if (actions.size() > 1)
	{
		const auto current = actions.indexOf(m_screenSelectActions->checkedAction());
		actions[(current + step + actions.size()) % actions.size()]->trigger();
	}
}



void RemoteAccessWidgetToolBar::leaveFullScreen()
{
	m_fullScreenButton->setChecked(false);
}



void RemoteAccessWidgetToolBar::showConnection(const QString& text, const QColor& color)
{
	m_statusText->setText(text);
	m_statusDot->setStyleSheet(QStringLiteral("color: %1;").arg(color.name()));
}



void RemoteAccessWidgetToolBar::updateScreens()
{
	const auto checkedScreenName = m_screenSelectActions->checkedAction() ?
		m_screenSelectActions->checkedAction()->text() :
		QString{};

	const auto screens = m_parent->vncView()->computerControlInterface()->screens();
	m_screenButton->setVisible(screens.size() > 1);

	const auto menu = m_screenButton->menu();
	menu->clear();

	if (screens.size() <= 1)
	{
		m_parent->vncView()->setViewport({});
		return;
	}

	QPoint minimumScreenPosition{};
	for (const auto& screen : screens)
	{
		minimumScreenPosition.setX(qMin(minimumScreenPosition.x(), screen.geometry.x()));
		minimumScreenPosition.setY(qMin(minimumScreenPosition.y(), screen.geometry.y()));
	}

	const auto add = [this, menu](const QString& title, QRect viewport) {
		const auto action = menu->addAction(title);
		action->setCheckable(true);
		m_screenSelectActions->addAction(action);
		connect(action, &QAction::triggered, this, [this, action, viewport]() {
			action->setChecked(true);
			m_screenButton->setText(QStringLiteral("  %1       ").arg(action->text()));
			m_parent->vncView()->setViewport(viewport);
		});
		return action;
	};

	auto selected = add(QStringLiteral("Все экраны"), {});
	menu->addSeparator();

	int number = 0;
	for (const auto& screen : screens)
	{
		const auto action = add(QStringLiteral("Экран %1").arg(++number), screen.geometry.translated(-minimumScreenPosition));
		action->setToolTip(screen.name);
		if (action->text() == checkedScreenName)
		{
			selected = action;
		}
	}

	selected->trigger();
}



RemoteAccessWidget::RemoteAccessWidget(const ComputerControlInterface::Pointer& computerControlInterface,
									   bool startViewOnly, bool showViewOnlyToggleButton) :
	QWidget(nullptr),
	m_computerControlInterface(computerControlInterface),
	m_stage(new QWidget(this)),
	m_vncView(new VncViewWidget(computerControlInterface, {}, m_stage)),
	m_toolBar(new RemoteAccessWidgetToolBar(this, showViewOnlyToggleButton))
{
	setObjectName(QStringLiteral("remoteAccessWindow"));
	// Veyon Master добавляет под панель окна свою панель команд: ему нужен этот ПК
	setProperty("computerControlInterface", QVariant::fromValue(computerControlInterface));

	m_stage->setObjectName(QStringLiteral("remoteStage"));
	m_stage->setAttribute(Qt::WA_StyledBackground);
	m_stage->setStyleSheet(MapTheme::resolve(QStringLiteral("#remoteStage { background: @TextPrimary; }")));
	m_stage->installEventFilter(this);

	auto layout = new QVBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(0);
	layout->addWidget(m_toolBar);
	layout->addWidget(m_stage, 1);

	const auto openOnMasterScreen = VeyonCore::config().showFeatureWindowsOnSameScreen();
	const auto master = VeyonCore::instance()->findChild<VeyonMasterInterface*>();
	if (master && openOnMasterScreen)
	{
		const auto masterWindow = master->mainWindow();
		move(masterWindow->x(), masterWindow->y());
	}
	else
	{
		move(0, 0);
	}

	connect(m_computerControlInterface.data(), &ComputerControlInterface::userChanged, this, &RemoteAccessWidget::updateRemoteAccessTitle);

	setWindowIcon(MapTheme::icon(Icon::Monitor, MapTheme::Primary));
	setAttribute(Qt::WA_DeleteOnClose, true);

	m_vncView->installEventFilter(this);
	connect(m_vncView, &VncViewWidget::sizeHintChanged, this, &RemoteAccessWidget::updateSize);
	connect(m_vncView, &VncViewWidget::sizeHintChanged, this, &RemoteAccessWidget::placeView);
	if (m_vncView->connection())
	{
		// после обработчика самого VncViewWidget, который меняет размер при подключении
		connect(m_vncView->connection(), &VncConnection::stateChanged, this, &RemoteAccessWidget::updateConnectionState);
	}
	updateConnectionState();

	showMaximized();
	VeyonCore::platform().coreFunctions().raiseWindow(this, false);

	showNormal();

	updateSize();

	setViewOnly(startViewOnly);
	m_vncView->setFocus();
}



RemoteAccessWidget::~RemoteAccessWidget()
{
	delete m_vncView;
}



VncView* RemoteAccessWidget::vncView() const
{
	return m_vncView;
}



bool RemoteAccessWidget::eventFilter(QObject* object, QEvent* event)
{
	if (object == m_stage)
	{
		if (event->type() == QEvent::Resize)
		{
			placeView();
		}
		return false;
	}

	// иначе VncViewWidget при получении фокуса сам вернул бы управление после выбора «только просмотр»
	if (event->type() == QEvent::FocusIn && m_viewOnly)
	{
		return true;
	}

	if (event->type() == QEvent::KeyRelease &&
		dynamic_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape &&
		(m_vncView->connection() == nullptr || m_vncView->connection()->isConnected() == false))
	{
		close();
		return true;
	}

	if (event->type() == QEvent::KeyPress && m_vncView->viewOnly())
	{
		const auto key = static_cast<QKeyEvent*>(event)->key();
		if (key == Qt::Key_Escape && isFullScreen())
		{
			m_toolBar->leaveFullScreen();
			return true;
		}

		if (m_computerControlInterface->screens().size() > 1 && (key == Qt::Key_Tab || key == Qt::Key_Backtab))
		{
			m_toolBar->showNextScreen(key == Qt::Key_Tab ? 1 : -1);
			return true;
		}

		return false;
	}

	return QWidget::eventFilter(object, event);
}



void RemoteAccessWidget::placeView()
{
	// вписываем экран по центру с сохранением пропорций; увеличивать VncViewWidget не умеет
	const auto margin = isFullScreen() ? 0 : StageMargin;
	const auto area = m_stage->size().shrunkBy({margin, margin, margin, margin});
	auto size = m_vncView->effectiveFramebufferSize();
	if (size.isEmpty())
	{
		size = area;
	}
	else if (size.width() > area.width() || size.height() > area.height())
	{
		size.scale(area, Qt::KeepAspectRatio);
	}

	m_vncView->setFixedSize(size);
	m_vncView->move((m_stage->width() - size.width()) / 2, (m_stage->height() - size.height()) / 2);
}



void RemoteAccessWidget::updateSize()
{
	// don't resize or move maximized or fullscreen windows
	if (isMaximized() || isFullScreen())
	{
		return;
	}

	const QSize bars(2 * StageMargin, m_toolBar->sizeHint().height() + property("extraBarHeight").toInt() + 2 * StageMargin);
	auto video = m_vncView->sizeHint();

	// the size hint may span multiple screens, so don't exceed the available area of the current screen
	const auto* windowScreen = screen();
	const auto frameExtra = frameSize() - size();
	if (windowScreen)
	{
		const auto maximumVideo = windowScreen->availableGeometry().size() - frameExtra - bars;
		if (video.width() > maximumVideo.width() || video.height() > maximumVideo.height())
		{
			video.scale(maximumVideo, Qt::KeepAspectRatio);
		}
	}

	const auto newSize = (video + bars).expandedTo(minimumSizeHint());
	resize(newSize);

	// also keep the window within the available area of the screen, e.g. if it has been
	// moved to the position of the master window
	if (windowScreen)
	{
		const auto availableGeometry = windowScreen->availableGeometry();
		QRect frame{frameGeometry().topLeft(), newSize + frameExtra};
		frame.moveRight(qMin(frame.right(), availableGeometry.right()));
		frame.moveBottom(qMin(frame.bottom(), availableGeometry.bottom()));
		frame.moveLeft(qMax(frame.left(), availableGeometry.left()));
		frame.moveTop(qMax(frame.top(), availableGeometry.top()));
		if (frame.topLeft() != frameGeometry().topLeft())
		{
			move(frame.topLeft());
		}
	}
}



void RemoteAccessWidget::toggleFullScreen(bool _on)
{
	// верхняя панель остаётся, чтобы из полноэкранного режима всегда можно было выйти
	if (_on)
	{
		setWindowState(windowState() | Qt::WindowFullScreen);
	}
	else
	{
		setWindowState(windowState() & ~Qt::WindowFullScreen);
	}
}



void RemoteAccessWidget::setViewOnly(bool viewOnly)
{
	m_viewOnly = viewOnly;
	m_vncView->setViewOnly(viewOnly);
	if (viewOnly == false)
	{
		m_vncView->setFocus();
	}
	m_toolBar->showMode(viewOnly);
	updateRemoteAccessTitle();
}



void RemoteAccessWidget::takeScreenshot()
{
	Screenshot().take(m_computerControlInterface);
}



void RemoteAccessWidget::updateRemoteAccessTitle()
{
	const auto username = m_computerControlInterface->userFullName().isEmpty() ?
		VeyonCore::stripDomain(m_computerControlInterface->userLoginName()) :
		m_computerControlInterface->userFullName();

	auto title = QStringLiteral("%1 · %2").arg(m_computerControlInterface->computerName(),
											   m_viewOnly ? QStringLiteral("Удалённый просмотр")
														  : QStringLiteral("Удалённое управление"));
	if (username.isEmpty() == false)
	{
		title += QStringLiteral(" · ") + username;
	}
	setWindowTitle(title);
}



void RemoteAccessWidget::updateConnectionState()
{
	const auto state = m_vncView->connection() ? m_vncView->connection()->state() : VncConnection::State::None;

	QString text;
	switch (state)
	{
	case VncConnection::State::Connected: text = QStringLiteral("Подключено"); break;
	case VncConnection::State::Disconnected: text = QStringLiteral("Отключено, подключаемся снова…"); break;
	case VncConnection::State::HostOffline: text = QStringLiteral("Компьютер не в сети"); break;
	case VncConnection::State::HostNameResolutionFailed: text = QStringLiteral("Имя компьютера не найдено"); break;
	case VncConnection::State::ServerNotRunning: text = QStringLiteral("Veyon на компьютере не запущен"); break;
	case VncConnection::State::AuthenticationFailed: text = QStringLiteral("Ошибка проверки подлинности"); break;
	case VncConnection::State::AccessControlFailed: text = QStringLiteral("Доступ запрещён"); break;
	case VncConnection::State::ConnectionFailed: text = QStringLiteral("Не удалось подключиться"); break;
	default: text = QStringLiteral("Подключение…"); break;
	}

	m_toolBar->showConnection(text, state == VncConnection::State::Connected ? MapTheme::Success :
								state == VncConnection::State::Connecting ? MapTheme::Warning :
								state == VncConnection::State::HostOffline || state == VncConnection::State::Disconnected ||
								state == VncConnection::State::None ? MapTheme::Offline : MapTheme::Error);

	placeView();
}
