// SPDX-License-Identifier: GPL-2.0-or-later

#include <QApplication>
#include <QListWidget>
#include <QMainWindow>
#include <QShowEvent>

#include "ConfiguratorTheme.h"
#include "MapTheme.h"


void ConfiguratorTheme::apply()
{
	MapTheme::apply();
	QApplication::setWindowIcon(QIcon(QStringLiteral(":/brand/logo.png")));

	// то, чего нет в Master: разделы слева, группы настроек, вкладки, таблицы и строка меню
	qApp->setStyleSheet(qApp->styleSheet() + MapTheme::resolve(QStringLiteral(R"(
QMainWindow, #centralwidget { background: @Background; }
QListWidget#pageSelector { background: @Surface; color: @TextPrimary; border: 1px solid @Border; border-radius: 12px;
	padding: 6px; outline: 0; font-size: 14px; font-weight: 500; }
QListWidget#pageSelector::item { border-radius: 10px; padding: 8px 4px; margin: 1px 0; }
QListWidget#pageSelector::item:hover { background: @PrimaryLight; }
QListWidget#pageSelector::item:selected { background: @SelectedBackground; color: @PrimaryText; }
#configPages > QWidget, #configPages QScrollArea, #configPages QScrollArea > QWidget > QWidget {
	background: transparent; color: @TextPrimary; border: none; }
QGroupBox { background: @Surface; border: 1px solid @Border; border-radius: 12px; margin-top: 30px;
	padding: 10px; font-size: 14px; }
QGroupBox::title { subcontrol-origin: margin; subcontrol-position: top left; left: 4px; top: 6px;
	color: @TextPrimary; font-weight: 700; }
QTabWidget::pane { background: @Surface; border: 1px solid @Border; border-radius: 12px; top: -1px; }
QTabBar::tab { background: transparent; color: @TextSecondary; border: 1px solid transparent; border-radius: 10px;
	padding: 7px 14px; margin: 0 2px 4px 0; font-weight: 600; }
QTabBar::tab:hover { background: @Neutral; }
QTabBar::tab:selected { background: @SelectedBackground; border-color: @SelectedBorder; color: @PrimaryText; }
QMainWindow QLineEdit, QMainWindow QComboBox, QMainWindow QSpinBox { font-size: 14px; }
QMainWindow QLineEdit, QMainWindow QComboBox { padding: 5px 10px; min-height: 22px; }
QMainWindow QLineEdit:focus { padding: 5px 10px; }
QMainWindow QPushButton { font-size: 14px; padding: 6px 12px; }
QMainWindow QPushButton:focus { padding: 5px 11px; }
QMainWindow QLabel, QMainWindow QCheckBox, QMainWindow QRadioButton { font-size: 14px; }
QTableView, QTreeView, QListView, QPlainTextEdit, QTextEdit { background: @Surface; color: @TextPrimary;
	border: 1px solid @Border; border-radius: 10px; selection-background-color: @SelectedBackground;
	selection-color: @TextPrimary; }
QHeaderView::section { background: @Neutral; color: @TextSecondary; border: none; border-bottom: 1px solid @Border;
	padding: 6px 8px; font-weight: 600; }
QMenuBar { background: @Surface; color: @TextPrimary; border-bottom: 1px solid @Border; padding: 2px; }
QMenuBar::item { background: transparent; border-radius: 8px; padding: 5px 10px; }
QMenuBar::item:selected { background: @SelectedBackground; color: @PrimaryText; }
QDialogButtonBox QPushButton { min-width: 96px; }
QCheckBox::indicator:checked { image: url(:/check.png); }
QComboBox::down-arrow { image: url(:/arrow-down.png); width: 10px; height: 7px; }
QSpinBox, QDoubleSpinBox { padding-right: 24px; }
QSpinBox::up-button, QDoubleSpinBox::up-button { subcontrol-origin: border; subcontrol-position: top right;
	width: 22px; border: none; }
QSpinBox::down-button, QDoubleSpinBox::down-button { subcontrol-origin: border; subcontrol-position: bottom right;
	width: 22px; border: none; }
QSpinBox::up-arrow, QDoubleSpinBox::up-arrow { image: url(:/arrow-up.png); width: 10px; height: 7px; }
QSpinBox::down-arrow, QDoubleSpinBox::down-arrow { image: url(:/arrow-down.png); width: 10px; height: 7px; }
)")));

	const auto windows = QApplication::topLevelWidgets();
	for (auto widget : windows)
	{
		auto window = qobject_cast<QMainWindow*>(widget);
		if (window == nullptr)
		{
			continue;
		}
		window->setWindowIcon(QApplication::windowIcon());
		// названия разделов длиннее, чем официальное окно им отводит
		if (auto pages = window->findChild<QListWidget*>(QStringLiteral("pageSelector")))
		{
			pages->setIconSize({28, 28});
			pages->setFixedWidth(270);
		}
		window->resize(window->size().expandedTo({1180, 780}));
		// окно уже показано: белую шапку тема ставит при показе
		QShowEvent shown;
		QApplication::sendEvent(window, &shown);
	}
}
