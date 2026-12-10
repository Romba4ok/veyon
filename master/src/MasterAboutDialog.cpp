// SPDX-License-Identifier: GPL-2.0-or-later
#include "MasterAboutDialog.h"
#include "MapTheme.h"

#include <QDialogButtonBox>
#include <QFrame>
#include <QGridLayout>
#include <QLabel>
#include <QPushButton>
#include <QTabBar>
#include <QTabWidget>

MasterAboutDialog::MasterAboutDialog(QWidget* parent) : AboutDialog(parent)
{
	auto root = static_cast<QVBoxLayout*>(layout());
	root->setContentsMargins(15, 15, 15, 15);
	auto originalHeader = static_cast<QHBoxLayout*>(root->takeAt(0));
	// значок, название и подпись по центру, без волн
	auto band = new QFrame;
	auto header = new QVBoxLayout(band);
	header->setContentsMargins(8, 10, 8, 10);
	header->setSpacing(10);
	header->setAlignment(Qt::AlignHCenter);
	root->insertWidget(0, band);
	auto logo = findChild<QLabel*>(QStringLiteral("label"));
	auto title = findChild<QLabel*>(QStringLiteral("label_2"));
	delete originalHeader;
	auto symbol = new QLabel;
	symbol->setObjectName(QStringLiteral("aboutSymbol"));
	symbol->setPixmap(MapTheme::icon(MapTheme::Icon::Monitor, MapTheme::Primary).pixmap(QSize(40, 40)));
	symbol->setFixedSize(72, 72);
	symbol->setAlignment(Qt::AlignCenter);
	header->addWidget(symbol, 0, Qt::AlignHCenter);
	title->setAlignment(Qt::AlignCenter);
	header->addWidget(title);
	auto subtitle = new QLabel(tr("Инструмент для управления компьютерами в сети"));
	subtitle->setProperty("kind", QStringLiteral("muted"));
	subtitle->setWordWrap(true);
	subtitle->setAlignment(Qt::AlignCenter);
	header->addWidget(subtitle);

	auto tabs = findChild<QTabWidget*>();
	tabs->tabBar()->setExpanding(true);
	auto page = tabs->widget(0);
	auto grid = static_cast<QGridLayout*>(page->layout());
	while (auto item = grid->takeAt(0))
		delete item;
	grid->setContentsMargins(18, 18, 18, 18);
	grid->setHorizontalSpacing(12);
	grid->setVerticalSpacing(7);
	grid->setColumnStretch(1, 0);
	grid->setColumnStretch(2, 1);

	logo->setObjectName(QStringLiteral("aboutLogo"));
	logo->setAlignment(Qt::AlignCenter);
	logo->setFixedSize(108, 120);
	grid->addWidget(logo, 0, 0, 5, 1, Qt::AlignVCenter);
	auto label = [page](const char* name) { return page->findChild<QLabel*>(QLatin1String(name)); };
	grid->addWidget(label("label_3"), 0, 1, 1, 2);
	grid->addWidget(label("label_6"), 1, 1);
	grid->addWidget(label("versionLabel"), 1, 2, Qt::AlignLeft);
	auto copyright = label("label_8");
	copyright->setText(copyright->text().remove(QStringLiteral("Copyright ")));
	copyright->setWordWrap(true);
	grid->addWidget(new QLabel(QStringLiteral("Copyright")), 2, 1);
	grid->addWidget(copyright, 2, 2);
	grid->addWidget(label("label_9"), 3, 1);
	grid->addWidget(label("label_4"), 3, 2);
	auto donate = page->findChild<QPushButton*>(QStringLiteral("donateButton"));
	donate->setIcon(MapTheme::icon(MapTheme::Icon::Heart, MapTheme::PrimaryPressed));
	grid->addWidget(donate, 4, 1, 1, 2);

	auto ok = findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok);
	if (ok)
		ok->setIcon(MapTheme::icon(MapTheme::Icon::Check, MapTheme::Surface));
	setStyleSheet(MapTheme::resolve(QStringLiteral(R"(
		QDialog#AboutDialog { background: @Surface; }
			QLabel#aboutSymbol { background: @PrimaryLight; border-radius: 18px; }
		QLabel#label_2 { font-family: Manrope; font-size: 26px; font-weight: 800; color: @TextPrimary; }
			QLabel#label_3 { font-family: Manrope; font-size: 19px; font-weight: 800; color: @TextPrimary; }
		QLabel#aboutLogo { background: @PrimaryLight; border-radius: 12px; }
		QLabel#versionLabel { background: @SelectedBackground; color: @PrimaryText; padding: 4px 10px; border-radius: 8px; font-weight: 700; }
		QTabBar::tab { background: @Surface; color: @TextSecondary; padding: 8px 12px; border: none; }
		QTabBar::tab:selected { background: @PrimaryLight; color: @PrimaryText; border-bottom: 2px solid @Primary; }
		QPushButton#donateButton { background: @PrimaryLight; border: 1px solid @SelectedBorder; }
		QPushButton#donateButton:hover { background: @SelectedBackground; }
	)")));
}
