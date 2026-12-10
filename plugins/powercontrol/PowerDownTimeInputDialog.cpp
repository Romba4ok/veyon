// SPDX-FileCopyrightText: 2019-2026 Tobias Junghans <tobydox@veyon.io>
// SPDX-License-Identifier: GPL-2.0-or-later

#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSpinBox>

#include "MapTheme.h"
#include "PowerDownTimeInputDialog.h"

#include "ui_PowerDownTimeInputDialog.h"


PowerDownTimeInputDialog::PowerDownTimeInputDialog(QWidget* parent) :
	QDialog(parent),
	ui(new Ui::PowerDownTimeInputDialog),
	m_seconds(0)
{
	ui->setupUi(this);

	// два поля со степперами «− 5 +» и быстрые значения вместо крошечных счётчиков
	while (auto item = ui->horizontalLayout->takeAt(0))
	{
		if (item->spacerItem())
		{
			delete item;
		}
	}
	ui->verticalLayout->removeItem(ui->horizontalLayout);
	delete ui->horizontalLayout;

	const auto stepper = [this](QSpinBox* spin, const QString& caption, QLabel* captionLabel, QGridLayout* grid, int column) {
		captionLabel->setText(caption);
		captionLabel->setProperty("kind", QStringLiteral("subheading"));
		spin->setButtonSymbols(QAbstractSpinBox::NoButtons);
		spin->setAlignment(Qt::AlignCenter);
		auto change = [spin](const QString& text, int delta) {
			auto button = new QPushButton(text);
			button->setProperty("kind", QStringLiteral("soft"));
			button->setFixedSize(48, 46);
			connect(button, &QPushButton::clicked, spin, [spin, delta]() { spin->setValue(spin->value() + delta); });
			return button;
		};
		grid->addWidget(captionLabel, 0, column * 4, 1, 3);
		grid->addWidget(change(QStringLiteral("−"), -1), 1, column * 4);
		grid->addWidget(spin, 1, column * 4 + 1);
		grid->addWidget(change(QStringLiteral("+"), 1), 1, column * 4 + 2);
	};
	auto grid = new QGridLayout;
	grid->setHorizontalSpacing(6);
	grid->setVerticalSpacing(6);
	stepper(ui->minutesSpinBox, QStringLiteral("Минуты"), ui->label, grid, 0);
	stepper(ui->secondsSpinBox, QStringLiteral("Секунды"), ui->label_2, grid, 1);
	grid->setColumnMinimumWidth(3, 16);
	grid->setColumnStretch(1, 1);
	grid->setColumnStretch(5, 1);
	ui->verticalLayout->insertLayout(1, grid);

	auto quick = new QHBoxLayout;
	quick->setSpacing(8);
	auto quickCaption = new QLabel(QStringLiteral("Быстро:"));
	quickCaption->setProperty("kind", QStringLiteral("muted"));
	quick->addWidget(quickCaption);
	for (const int minutes : {1, 5, 10, 15})
	{
		auto chip = new QPushButton(QStringLiteral("%1 мин").arg(minutes));
		chip->setProperty("kind", QStringLiteral("outline"));
		connect(chip, &QPushButton::clicked, this, [this, minutes]() {
			ui->minutesSpinBox->setValue(minutes);
			ui->secondsSpinBox->setValue(0);
		});
		quick->addWidget(chip);
	}
	quick->addStretch();
	ui->verticalLayout->insertLayout(2, quick);
	auto note = new QLabel(QStringLiteral("Ученик увидит обратный отсчёт и сможет сохранить работу."));
	note->setProperty("kind", QStringLiteral("muted"));
	note->setWordWrap(true);
	ui->verticalLayout->insertWidget(3, note);

	updateSeconds();

	connect(ui->minutesSpinBox, QOverload<int>::of(&QSpinBox::valueChanged), this, &PowerDownTimeInputDialog::updateSeconds);
	connect(ui->secondsSpinBox, QOverload<int>::of(&QSpinBox::valueChanged), this, &PowerDownTimeInputDialog::updateSeconds);
}



PowerDownTimeInputDialog::~PowerDownTimeInputDialog()
{
	delete ui;
}



int PowerDownTimeInputDialog::seconds() const
{
	return m_seconds;
}



void PowerDownTimeInputDialog::updateSeconds()
{
	m_seconds = ui->minutesSpinBox->value() * 60 + ui->secondsSpinBox->value();

	ui->buttonBox->button(QDialogButtonBox::Ok)->setEnabled(m_seconds > 0);
}
