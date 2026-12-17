// SPDX-License-Identifier: GPL-2.0-or-later

#include <QComboBox>
#include <QDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>

#include "BoardDialogs.h"
#include "MapTheme.h"

using Icon = MapTheme::Icon;


namespace
{

QLabel* label(const QString& text, const char* kind = nullptr)
{
	auto widget = new QLabel(text);
	widget->setWordWrap(true);
	if (kind)
	{
		widget->setProperty("kind", QLatin1String(kind));
	}
	return widget;
}


QPushButton* button(const QString& text, const char* name, const char* kind)
{
	auto widget = new QPushButton(text);
	widget->setObjectName(QLatin1String(name));
	widget->setCursor(Qt::PointingHandCursor);
	widget->setAutoDefault(false);
	widget->setProperty("kind", QLatin1String(kind));
	return widget;
}


// окно с оранжевой плиткой значка, заголовком и пояснением; возвращает колонку для содержимого
QVBoxLayout* frame(QDialog& dialog, Icon icon, const QString& title, const QString& subtitle)
{
	dialog.setObjectName(QStringLiteral("textInputDialog"));
	dialog.setWindowTitle(title);
	dialog.setMinimumWidth(460);
	auto rows = new QVBoxLayout(&dialog);
	rows->setContentsMargins(20, 18, 20, 18);
	rows->setSpacing(12);

	auto head = new QHBoxLayout;
	head->setSpacing(12);
	auto mark = new QLabel;
	mark->setPixmap(MapTheme::badge(icon, MapTheme::PrimaryPressed, MapTheme::PrimaryLight));
	head->addWidget(mark, 0, Qt::AlignTop);
	auto titles = new QVBoxLayout;
	titles->setSpacing(2);
	titles->addWidget(label(title, "heading"));
	titles->addWidget(label(subtitle, "muted"));
	head->addLayout(titles, 1);
	rows->addLayout(head);
	return rows;
}

}


BoardDialogs::MessageAction BoardDialogs::message(QWidget* parent, int boards, QString& text, int& minutes)
{
	MapTheme::Scrim scrim(parent);
	QDialog dialog(parent);
	auto rows = frame(dialog, Icon::Message, QStringLiteral("Сообщение на экране"),
					  boards > 1 ? QStringLiteral("Текст крупно на весь экран %1 устройств, поверх всего. На устройстве его можно закрыть.").arg(boards)
								 : QStringLiteral("Текст крупно на весь экран устройства, поверх всего. На устройстве его можно закрыть."));

	auto input = new QPlainTextEdit(text);
	input->setObjectName(QStringLiteral("messageText"));
	input->setPlaceholderText(QStringLiteral("Например: Урок окончен"));
	input->setFixedHeight(92);
	rows->addWidget(label(QStringLiteral("Текст"), "subheading"));
	rows->addWidget(input);

	auto duration = new MapTheme::ComboBox;
	duration->setObjectName(QStringLiteral("messageMinutes"));
	for (const auto& [value, title] : {std::pair{0, QStringLiteral("Пока не уберут")}, std::pair{5, QStringLiteral("5 минут")},
									   std::pair{15, QStringLiteral("15 минут")}, std::pair{45, QStringLiteral("45 минут")}})
	{
		duration->addItem(title, value);
		if (value == minutes)
		{
			duration->setCurrentIndex(duration->count() - 1);
		}
	}
	rows->addWidget(label(QStringLiteral("Показывать"), "subheading"));
	rows->addWidget(duration);

	auto error = label(QString(), "error");
	error->setObjectName(QStringLiteral("messageError"));
	error->hide();
	rows->addWidget(error);

	auto actions = new QHBoxLayout;
	auto clear = button(QStringLiteral("Убрать сообщение"), "messageClear", "outline");
	auto cancel = button(QStringLiteral("Отмена"), "messageCancel", "cancel");
	auto show = button(QStringLiteral("Показать"), "messageShow", "primary");
	actions->addWidget(clear);
	actions->addStretch();
	actions->addWidget(cancel);
	actions->addWidget(show);
	rows->addLayout(actions);
	show->setDefault(true);

	auto action = MessageAction::Cancel;
	QObject::connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
	QObject::connect(clear, &QPushButton::clicked, &dialog, [&]() {
		action = MessageAction::Clear;
		dialog.accept();
	});
	QObject::connect(show, &QPushButton::clicked, &dialog, [&]() {
		if (input->toPlainText().trimmed().isEmpty())
		{
			error->setText(QStringLiteral("Введите текст сообщения."));
			error->show();
			return;
		}
		action = MessageAction::Show;
		dialog.accept();
	});
	input->setFocus();

	if (dialog.exec() != QDialog::Accepted)
	{
		return MessageAction::Cancel;
	}
	text = input->toPlainText().trimmed().left(300);
	minutes = duration->currentData().toInt();
	return action;
}


bool BoardDialogs::rename(QWidget* parent, const QString& placeholder, QString& alias, QString& group)
{
	MapTheme::Scrim scrim(parent);
	QDialog dialog(parent);
	auto rows = frame(dialog, Icon::Tag, QStringLiteral("Название и группа"),
					  QStringLiteral("Хранятся на этом ПК и переживают смену адреса устройства. Пусто — как задано на самом устройстве."));
	auto name = new QLineEdit(alias);
	name->setObjectName(QStringLiteral("boardAlias"));
	name->setPlaceholderText(placeholder);
	auto groupEdit = new QLineEdit(group);
	groupEdit->setObjectName(QStringLiteral("boardGroup"));
	groupEdit->setPlaceholderText(QStringLiteral("Группа, например «3 этаж»"));
	rows->addWidget(name);
	rows->addWidget(groupEdit);

	auto actions = new QHBoxLayout;
	actions->addStretch();
	auto cancel = button(QStringLiteral("Отмена"), "cancelInput", "cancel");
	auto save = button(QStringLiteral("Сохранить"), "saveInput", "primary");
	actions->addWidget(cancel);
	actions->addWidget(save);
	rows->addLayout(actions);
	QObject::connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
	QObject::connect(save, &QPushButton::clicked, &dialog, &QDialog::accept);
	save->setDefault(true);
	name->setFocus();

	if (dialog.exec() != QDialog::Accepted)
	{
		return false;
	}
	alias = name->text();
	group = groupEdit->text();
	return true;
}


void BoardDialogs::linkTest(QWidget* parent, const QString& title, const BoardLink::LinkTest& result)
{
	MapTheme::Scrim scrim(parent);
	QDialog dialog(parent);
	auto rows = frame(dialog, Icon::Pulse, QStringLiteral("Проверка связи"), title);

	QStringList lines;
	lines << QStringLiteral("Потеряно запросов: %1 из %2").arg(result.lost).arg(result.sent);
	if (result.rttAverage >= 0)
	{
		lines << QStringLiteral("Задержка: в среднем %1 мс (от %2 до %3)").arg(result.rttAverage).arg(result.rttMin).arg(result.rttMax);
	}
	lines << (result.mbps >= 0 ? QStringLiteral("Скорость: %1 Мбит/с").arg(result.mbps, 0, 'f', 1) : QStringLiteral("Скорость: не удалось измерить"));

	auto verdict = label(result.verdict, "heading");
	verdict->setObjectName(QStringLiteral("linkVerdict"));
	auto details = label(lines.join(QLatin1Char('\n')));
	details->setObjectName(QStringLiteral("linkDetails"));
	rows->addWidget(verdict);
	rows->addWidget(details);

	auto actions = new QHBoxLayout;
	actions->addStretch();
	auto close = button(QStringLiteral("Закрыть"), "linkClose", "primary");
	actions->addWidget(close);
	rows->addLayout(actions);
	QObject::connect(close, &QPushButton::clicked, &dialog, &QDialog::accept);
	close->setDefault(true);
	dialog.exec();
}


void BoardDialogs::failures(QWidget* parent, const QString& action, int ok, int total, const QStringList& lines)
{
	MapTheme::Scrim scrim(parent);
	QDialog dialog(parent);
	auto rows = frame(dialog, Icon::Warning, QStringLiteral("%1: %2 из %3").arg(action).arg(ok).arg(total),
					  QStringLiteral("На этих устройствах не получилось:"));
	auto list = label(lines.join(QLatin1Char('\n')));
	list->setObjectName(QStringLiteral("failureList"));
	list->setTextFormat(Qt::PlainText);
	rows->addWidget(list);

	auto actions = new QHBoxLayout;
	actions->addStretch();
	auto close = button(QStringLiteral("Понятно"), "failureClose", "primary");
	actions->addWidget(close);
	rows->addLayout(actions);
	QObject::connect(close, &QPushButton::clicked, &dialog, &QDialog::accept);
	close->setDefault(true);
	dialog.exec();
}
