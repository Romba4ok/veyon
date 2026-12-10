// SPDX-FileCopyrightText: 2017-2026 Tobias Junghans <tobydox@veyon.io>
// SPDX-License-Identifier: GPL-2.0-or-later

#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QShortcut>
#include <QTextEdit>
#include <QVBoxLayout>

#include "Configuration/Object.h"
#include "PlatformPluginInterface.h"
#include "PlatformUserFunctions.h"
#include "TextMessageDialog.h"
#include "VeyonCore.h"


static const auto TemplatesKey = QStringLiteral("MessageTemplates");
static const auto TemplatesGroup = QStringLiteral("CommandDialogs");
static constexpr int TemplateLimit = 9;


TextMessageDialog::TextMessageDialog(VeyonMasterInterface& master, const ComputerControlInterfaceList& computers) :
	CommandDialog(MapTheme::Icon::Message, QStringLiteral("Отправить сообщение"), QStringLiteral("Отправить"),
				  master, computers),
	m_title(new QLineEdit),
	m_text(new QTextEdit),
	m_templates(new QGridLayout)
{
	auto username = VeyonCore::platform().userFunctions().queryCurrentUserProperty(PlatformUserFunctions::UserProperty::FullName);
	if (username.isEmpty())
	{
		username = VeyonCore::platform().userFunctions().queryCurrentUserProperty(PlatformUserFunctions::UserProperty::LoginName);
	}
	m_title->setText(username.isEmpty() ? tr("Message from teacher") : tr("Message from %1").arg(username));

	const auto addField = [this](const QString& caption, QWidget* field) {
		auto label = new QLabel(caption);
		label->setProperty("kind", QStringLiteral("subheading"));
		label->setBuddy(field);
		body()->addWidget(label);
		body()->addWidget(field);
	};
	m_title->setObjectName(QStringLiteral("messageTitle"));
	m_text->setObjectName(QStringLiteral("commandValue"));
	m_text->setPlaceholderText(QStringLiteral("Введите текст сообщения"));
	m_text->setTabChangesFocus(true);
	m_text->setMinimumHeight(120);
	addField(QStringLiteral("Заголовок"), m_title);
	addField(QStringLiteral("Сообщение"), m_text);
	auto error = addError(body(), "commandError");
	markField(error, m_text);
	connect(m_text, &QTextEdit::textChanged, error, &QWidget::hide);

	auto save = new QPushButton(QStringLiteral("Сохранить шаблон"));
	save->setObjectName(QStringLiteral("saveTemplate"));
	save->setProperty("kind", QStringLiteral("soft"));
	save->setAutoDefault(false);
	auto heading = new QLabel(QStringLiteral("Шаблоны"));
	heading->setProperty("kind", QStringLiteral("subheading"));
	auto templateHeader = new QHBoxLayout;
	templateHeader->addWidget(heading, 1);
	templateHeader->addWidget(save);
	body()->addLayout(templateHeader);
	body()->addLayout(m_templates);

	const auto checkText = [this, error]() {
		const auto empty = m_text->toPlainText().trimmed().isEmpty();
		showError(error, empty ? QStringLiteral("Введите текст сообщения") : QString());
		return empty == false;
	};
	connect(save, &QPushButton::clicked, this, [this, checkText]() {
		if (checkText())
		{
			auto list = templates();
			const auto text = m_text->toPlainText().trimmed();
			list.removeAll(text);
			list.prepend(text);
			setTemplates(list.mid(0, TemplateLimit));
			showTemplates();
		}
	});
	validate = checkText;

	showTemplates();
	m_text->setFocus();
}



QString TextMessageDialog::message() const
{
	return m_text->toPlainText().trimmed().isEmpty() ? QString{} : m_text->toHtml();
}



QString TextMessageDialog::title() const
{
	return m_title->text().trimmed();
}



QStringList TextMessageDialog::templates() const
{
	QStringList list;
	const auto stored = userConfig().value(TemplatesKey, TemplatesGroup, QVariant()).toJsonArray();
	for (const auto& item : stored)
	{
		list.append(item.toString());
	}
	return list;
}



void TextMessageDialog::setTemplates(const QStringList& templates)
{
	userConfig().setValue(TemplatesKey, QJsonArray::fromStringList(templates), TemplatesGroup);
	userConfig().flushStore();
}



void TextMessageDialog::showTemplates()
{
	// новый ряд шаблонов не должен срезать ссылку под ним: окно подрастает после раскладки
	// не adjustSize(): он не даёт окну стать выше 2/3 экрана и ссылка сжимается в ноль
	QMetaObject::invokeMethod(this, [this]() { resize(width(), std::max(height(), sizeHint().height())); }, Qt::QueuedConnection);

	while (auto item = m_templates->takeAt(0))
	{
		if (item->widget())
		{
			item->widget()->hide();
			item->widget()->deleteLater();
		}
		delete item;
	}

	// чипы одной ширины, даже когда шаблон один
	for (int column = 0; column < 3; ++column)
	{
		m_templates->setColumnStretch(column, 1);
	}

	const auto list = templates();
	if (list.isEmpty())
	{
		auto empty = new QLabel(QStringLiteral("Сохранённых шаблонов нет"));
		empty->setProperty("kind", QStringLiteral("muted"));
		m_templates->addWidget(empty, 0, 0);
		return;
	}

	int index = 0;
	for (const auto& text : list)
	{
		const auto line = text.simplified();
		auto chip = new QPushButton(QString(line.size() > 22 ? line.left(21) + QChar(0x2026) : line)
										.replace(QLatin1Char('&'), QStringLiteral("&&")));
		chip->setObjectName(QStringLiteral("messageTemplate"));
		chip->setToolTip(text.toHtmlEscaped() + QStringLiteral("<br><i>Delete — удалить шаблон</i>"));
		chip->setAutoDefault(false);
		chip->setContextMenuPolicy(Qt::CustomContextMenu);
		connect(chip, &QPushButton::clicked, this, [this, text]() { m_text->setPlainText(text); });
		connect(chip, &QWidget::customContextMenuRequested, this, [this, chip, text](const QPoint& position) {
			QMenu menu(this);
			const auto remove = menu.addAction(QStringLiteral("Удалить шаблон"));
			if (menu.exec(chip->mapToGlobal(position)) == remove)
			{
				removeTemplate(text);
			}
		});
		auto shortcut = new QShortcut(QKeySequence::Delete, chip);
		shortcut->setContext(Qt::WidgetShortcut);
		connect(shortcut, &QShortcut::activated, this, [this, text]() { removeTemplate(text); });
		m_templates->addWidget(chip, index / 3, index % 3);
		chip->show(); // иначе Qt покажет его позже и размер окна посчитается без него
		++index;
	}
}



void TextMessageDialog::removeTemplate(const QString& text)
{
	auto list = templates();
	list.removeAll(text);
	setTemplates(list);
	showTemplates();
}
