// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>

#include <QButtonGroup>
#include <QCheckBox>
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpinBox>
#include <QTemporaryFile>
#include <QVBoxLayout>

#include "FileCollectController.h"
#include "FileCollectDialog.h"
#include "FileTransferConfiguration.h"
#include "Filesystem.h"
#include "VeyonCore.h"
#include "VeyonMasterInterface.h"


using MapTheme::Icon;

static const auto HistoryKey = QStringLiteral("CollectFolders");
static const auto DestinationKey = QStringLiteral("CollectDestinations");
static const auto CustomSource = QStringLiteral("*");


namespace
{

// папки профиля вошедшего ученика: путь от его домашней папки, поэтому имя пользователя не важно
const QList<std::pair<QString, QString>>& presets()
{
	static const QList<std::pair<QString, QString>> list{
		{QStringLiteral("Desktop"), QStringLiteral("Рабочий стол")},
		{QStringLiteral("Documents"), QStringLiteral("Документы")},
		{QStringLiteral("Downloads"), QStringLiteral("Загрузки")}};
	return list;
}


QString sourceTitle(const QString& source)
{
	for (const auto& [path, title] : presets())
	{
		if (path.compare(source, Qt::CaseInsensitive) == 0)
		{
			return title;
		}
	}
	return source;
}


const QList<std::pair<QString, QString>>& categories()
{
	static const QList<std::pair<QString, QString>> list{
		{QStringLiteral("Все файлы"), QString()},
		{QStringLiteral("Документы"), QStringLiteral("docx doc odt rtf txt pdf")},
		{QStringLiteral("Изображения"), QStringLiteral("jpg jpeg png gif bmp webp tif tiff svg heic")},
		{QStringLiteral("Презентации"), QStringLiteral("pptx ppt pps ppsx odp")},
		{QStringLiteral("Таблицы"), QStringLiteral("xlsx xls ods csv")},
		{QStringLiteral("Архивы"), QStringLiteral("zip rar 7z tar gz")},
		{QStringLiteral("Программный код"),
		 QStringLiteral("py java c h cpp hpp cs js ts jsx tsx html css php sql kt swift go rs rb pas json xml ipynb sh bat ps1")}};
	return list;
}


QLabel* label(const QString& text, const char* kind = nullptr, QWidget* buddy = nullptr)
{
	auto widget = new QLabel(text);
	widget->setWordWrap(true);
	if (kind)
	{
		widget->setProperty("kind", QLatin1String(kind));
	}
	widget->setBuddy(buddy);
	return widget;
}


// переключаемая кнопка ряда: выбранная видна по заливке и обводке
QPushButton* chip(const QString& text, const QString& name)
{
	auto button = new QPushButton(text);
	button->setObjectName(name);
	button->setCheckable(true);
	button->setAutoDefault(false);
	button->setCursor(Qt::PointingHandCursor);
	button->setProperty("kind", QStringLiteral("chip"));
	return button;
}


// заголовок колонки: откуда и куда идут файлы
QWidget* direction(const QString& title, Icon icon)
{
	auto widget = new QWidget;
	auto row = new QHBoxLayout(widget);
	row->setContentsMargins(0, 0, 0, 0);
	row->setSpacing(8);
	auto picture = new QLabel;
	picture->setPixmap(MapTheme::badge(icon, MapTheme::PrimaryPressed, MapTheme::PrimaryLight).scaled(32, 32, Qt::KeepAspectRatio, Qt::SmoothTransformation));
	picture->setScaledContents(true);
	picture->setFixedSize(32, 32);
	row->addWidget(picture);
	row->addWidget(label(title, "heading"), 1);
	return widget;
}

}



bool FileCollectDialog::isAvailable(const ComputerControlInterface::Pointer& computer)
{
	// то же условие, что в FileCollectController::setInterfaces()
	return computer->state() == ComputerControlInterface::State::Connected && computer->userLoginName().isEmpty() == false;
}



FileCollectDialog::FileCollectDialog(FileCollectController& controller, VeyonMasterInterface& master,
									 const ComputerControlInterfaceList& computers) :
	CommandDialog(Icon::Download, QStringLiteral("Собрать файлы"), QStringLiteral("Собрать файлы"), master, computers),
	m_controller(controller),
	m_scroll(new QScrollArea),
	m_content(new QWidget),
	m_sources(new QButtonGroup(this)),
	m_path(new QLineEdit),
	m_sourceHint(label({}, "muted")),
	m_recent(new QGridLayout),
	m_recentBox(new QWidget),
	m_categories(new QButtonGroup(this)),
	m_extensions(new QLineEdit),
	m_destination(new QLineEdit),
	m_destinationNote(label({}, "muted")),
	m_layoutBox(new MapTheme::ComboBox),
	m_name(new QLineEdit),
	m_dated(new MapTheme::CheckBox(QStringLiteral("Папка с датой и временем"))),
	m_preview(new QLabel),
	m_recursive(new MapTheme::CheckBox(QStringLiteral("Включать вложенные папки"))),
	m_keepStructure(new MapTheme::CheckBox(QStringLiteral("Сохранять структуру папок"))),
	m_skipTemporary(new MapTheme::CheckBox(QStringLiteral("Пропускать временные файлы"))),
	m_limit(new MapTheme::CheckBox(QStringLiteral("Не брать файлы больше"))),
	m_limitValue(new QSpinBox),
	m_conflict(new MapTheme::ComboBox)
{
	setSubtitle(QStringLiteral("Получение файлов с выбранных компьютеров"));
	actionButton()->setIcon(MapTheme::icon(Icon::Download, MapTheme::Surface));
	setMinimumWidth(900);
	setStyleSheet(styleSheet() + MapTheme::resolve(QStringLiteral(
		"QFrame#collectColumn { background: @Surface; border: 1px solid @Border; border-radius: 10px; }"
		"QPushButton[kind=\"chip\"] { padding: 4px; font-size: 13px; font-weight: 500; border-radius: 8px; }"
		"QPushButton[kind=\"chip\"]:checked { background: @SelectedBackground; border-color: @Primary; color: @PrimaryText; }"
		"QPushButton[source]:checked { background: @ActionFill; border-color: @ActionFill; color: @Surface; }"
		"QPushButton[kind=\"chip\"]:pressed { background: @SelectedBorder; }"
		"QLabel#preview { background: @Background; border: 1px solid @Border; border-radius: 10px; padding: 8px 12px;"
		" font-family: Consolas, 'Courier New'; font-size: 13px; }"
		"QScrollArea#collectScroll, QScrollArea#collectScroll > QWidget, QWidget#collectContent { background: transparent; border: none; }")));

	m_content->setObjectName(QStringLiteral("collectContent"));
	auto content = new QVBoxLayout(m_content);
	content->setContentsMargins(0, 0, 4, 0);
	content->setSpacing(12);

	auto columns = new QHBoxLayout;
	columns->setSpacing(5);
	auto arrow = new QLabel(QStringLiteral("→"));
	arrow->setObjectName(QStringLiteral("direction"));
	arrow->setAccessibleName(QStringLiteral("Файлы передаются на этот компьютер"));
	arrow->setStyleSheet(MapTheme::resolve(QStringLiteral("font-size: 19px; color: @PrimaryPressed;")));
	columns->addWidget(createSourceColumn(), 1);
	columns->addWidget(arrow, 0, Qt::AlignVCenter);
	columns->addWidget(createDestinationColumn(), 1);
	content->addLayout(columns);
	createAdvanced(content);
	content->addStretch();

	m_scroll->setObjectName(QStringLiteral("collectScroll"));
	m_scroll->setWidgetResizable(true);
	m_scroll->setWidget(m_content);
	m_scroll->setFrameShape(QFrame::NoFrame);
	m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	m_scroll->setFocusPolicy(Qt::NoFocus);
	body()->addWidget(m_scroll);
	// При появлении вертикальной полосы Qt заново рассчитывает переносы текста.
	// Учитываем реальный остаток после перекладки, пока окно может вырасти.
	connect(m_scroll->verticalScrollBar(), &QScrollBar::rangeChanged, this, [this](int, int maximum) {
		if (maximum > 0 && isVisible())
			QTimer::singleShot(0, this, [this]() {
				const auto area = screen()->availableGeometry();
				const int extra = m_scroll->verticalScrollBar()->maximum();
				if (extra <= 0 || height() >= area.height() - 48)
					return;
				resize(width(), std::min(height() + extra, area.height() - 48));
				if (frameGeometry().bottom() > area.bottom())
					move(x(), std::max(area.top(), area.bottom() - frameGeometry().height() + 1));
			});
	});

	summary();

	// начальные значения: прошлый выбор преподавателя, иначе настройки Veyon
	const auto sources = CommandHistory::read(userConfig(), HistoryKey);
	selectSource(sources.isEmpty() ? QStringLiteral("Documents") : sources.first());
	const auto destinations = CommandHistory::read(userConfig(), DestinationKey);
	m_destination->setText(QDir::toNativeSeparators(destinations.isEmpty() ? m_controller.destinationDirectory()
																		   : destinations.first()));
	m_dated->setChecked(m_controller.collectionDirectory() == FileCollectController::CollectionDirectory::DateTimeSubdirectory);
	m_recursive->setChecked(m_controller.configuration().collectFilesRecursively());
	showRecent();

	validate = [this]() {
		m_destinationTimer.stop();
		refresh();
		return actionButton()->isEnabled();
	};
	confirmed = [this]() { start(); };

	// компьютеры могут выключаться, пока окно открыто
	connect(&m_timer, &QTimer::timeout, this, &FileCollectDialog::refresh);
	m_timer.start(1000);
	m_destinationTimer.setSingleShot(true);
	m_destinationTimer.setInterval(300);
	connect(&m_destinationTimer, &QTimer::timeout, this, &FileCollectDialog::refresh);

	for (auto edit : {m_path, m_extensions, m_name})
	{
		connect(edit, &QLineEdit::textChanged, this, &FileCollectDialog::refresh);
	}
	connect(m_destination, &QLineEdit::textChanged, this, [this]() { m_destinationTimer.start(); });
	for (auto box : {m_dated, m_recursive, m_keepStructure, m_skipTemporary, m_limit})
	{
		connect(box, &QCheckBox::toggled, this, &FileCollectDialog::refresh);
	}
	connect(m_layoutBox, &QComboBox::currentIndexChanged, this, &FileCollectDialog::refresh);

	refresh();
}



QWidget* FileCollectDialog::createSourceColumn()
{
	auto column = new QFrame;
	column->setObjectName(QStringLiteral("collectColumn"));
	auto rows = new QVBoxLayout(column);
	rows->setContentsMargins(10, 10, 10, 10);
	rows->setSpacing(8);
	rows->addWidget(direction(QStringLiteral("1. Что собрать?"), Icon::Monitor));

	rows->addWidget(label(QStringLiteral("Папка на компьютерах"), "subheading"));
	auto folders = new QHBoxLayout;
	folders->setSpacing(4);
	auto options = presets();
	options.append({CustomSource, QStringLiteral("Своя папка")});
	for (int i = 0; i < options.size(); ++i)
	{
		auto button = chip(options[i].second, QStringLiteral("source%1").arg(i));
		button->setProperty("source", options[i].first);
		m_sources->addButton(button, i);
		folders->addWidget(button, 1);
	}
	rows->addLayout(folders);
	m_path->setObjectName(QStringLiteral("commandValue"));
	m_path->setPlaceholderText(QStringLiteral("Например, Desktop\\Задания или D:\\Работы"));
	m_path->setAccessibleName(QStringLiteral("Путь к папке на компьютерах студентов"));
	rows->addWidget(m_path);
	m_sourceError = addError(rows, "commandError");
	markField(m_sourceError, m_path);
	rows->addWidget(m_sourceHint);
	connect(m_sources, &QButtonGroup::buttonClicked, this, [this](QAbstractButton* button) {
		selectSource(button->property("source").toString() == CustomSource ? m_path->text()
																		   : button->property("source").toString());
		button->setChecked(true);
		if (button->property("source").toString() == CustomSource)
		{
			m_path->show();
			m_path->setFocus();
		}
		refresh();
	});

	auto recent = new QVBoxLayout(m_recentBox);
	recent->setContentsMargins(0, 0, 0, 0);
	recent->setSpacing(4);
	auto top = new QHBoxLayout;
	top->addWidget(label(QStringLiteral("Недавние"), "muted"), 1);
	auto clear = new QPushButton(QStringLiteral("Очистить"));
	clear->setObjectName(QStringLiteral("recentClear"));
	clear->setProperty("kind", QStringLiteral("link"));
	clear->setAutoDefault(false);
	clear->setCursor(Qt::PointingHandCursor);
	top->addWidget(clear);
	recent->addLayout(top);
	m_recent->setSpacing(4);
	recent->addLayout(m_recent);
	rows->addWidget(m_recentBox);
	connect(clear, &QPushButton::clicked, this, [this]() {
		CommandHistory::clear(userConfig(), HistoryKey);
		showRecent();
		fitHeight();
	});

	rows->addWidget(label(QStringLiteral("Типы файлов"), "subheading"));
	auto types = new QGridLayout;
	types->setSpacing(4);
	m_categories->setExclusive(false);
	const auto& list = categories();
	for (int i = 0; i < list.size(); ++i)
	{
		auto button = chip(list[i].first, QStringLiteral("category%1").arg(i));
		m_categories->addButton(button, i);
		types->addWidget(button, i / 3, i % 3, 1, i + 1 == list.size() ? 3 - i % 3 : 1);
	}
	m_categories->button(0)->setChecked(true);
	rows->addLayout(types);
	m_extensions->setObjectName(QStringLiteral("pattern"));
	m_extensions->setPlaceholderText(QStringLiteral("Другие расширения: .psd .blend"));
	m_extensions->setAccessibleName(QStringLiteral("Другие расширения"));
	rows->addWidget(m_extensions);
	m_extensionsError = addError(rows, "extensionsError");
	markField(m_extensionsError, m_extensions);
	rows->addStretch();

	// «Все файлы» и категории исключают друг друга
	connect(m_categories, &QButtonGroup::idClicked, this, [this](int id) {
		const auto buttons = m_categories->buttons();
		if (id == 0)
		{
			for (auto button : buttons)
			{
				button->setChecked(m_categories->id(button) == 0);
			}
			m_extensions->clear();
		}
		else
		{
			m_categories->button(0)->setChecked(false);
		}
		refresh();
	});

	return column;
}



QWidget* FileCollectDialog::createDestinationColumn()
{
	auto column = new QFrame;
	column->setObjectName(QStringLiteral("collectColumn"));
	auto rows = new QVBoxLayout(column);
	rows->setContentsMargins(10, 10, 10, 10);
	rows->setSpacing(8);
	rows->addWidget(direction(QStringLiteral("2. Куда сохранить?"), Icon::Download));

	m_destination->setObjectName(QStringLiteral("destination"));
	rows->addWidget(label(QStringLiteral("Папка на компьютере преподавателя"), "subheading", m_destination));
	auto row = new QHBoxLayout;
	row->setSpacing(8);
	auto browse = new QPushButton(QStringLiteral("Обзор"));
	browse->setObjectName(QStringLiteral("browse"));
	browse->setAutoDefault(false);
	browse->setIcon(MapTheme::icon(Icon::Folder, MapTheme::PrimaryPressed));
	row->addWidget(m_destination, 1);
	row->addWidget(browse);
	rows->addLayout(row);
	m_destinationNote->setObjectName(QStringLiteral("destinationNote"));
	rows->addWidget(m_destinationNote);
	m_destinationError = addError(rows, "destinationError");
	markField(m_destinationError, m_destination);
	connect(browse, &QPushButton::clicked, this, [this]() {
		const auto directory = QFileDialog::getExistingDirectory(this, QStringLiteral("Куда сохранить"), m_destination->text());
		if (directory.isEmpty() == false)
		{
			m_destination->setText(QDir::toNativeSeparators(directory));
		}
	});

	m_layoutBox->setObjectName(QStringLiteral("collectLayout"));
	// порядок как в CollectOptions::Layout
	m_layoutBox->addItems({QStringLiteral("Своя папка для каждого компьютера"),
						   QStringLiteral("Кабинет, внутри — компьютеры"),
						   QStringLiteral("Все файлы в одну папку")});
	auto organization = addSection(QStringLiteral("Организация файлов"), "collectOrganization", rows);
	connect(column->findChild<QPushButton*>(QStringLiteral("collectOrganization")), &QPushButton::toggled,
			this, &FileCollectDialog::fitHeight);
	organization->setContentsMargins(0, 4, 0, 4);
	organization->addWidget(label(QStringLiteral("Как разложить файлы"), "subheading", m_layoutBox));
	organization->addWidget(m_layoutBox);

	const auto nameRequired = m_controller.collectionDirectory() == FileCollectController::CollectionDirectory::PromptUserForName;
	m_name->setObjectName(QStringLiteral("collectName"));
	m_name->setPlaceholderText(nameRequired ? QStringLiteral("Название сбора")
											: QStringLiteral("Название сбора, например Работы группы"));
	m_name->setAccessibleName(QStringLiteral("Название сбора"));
	auto nameLayout = nameRequired ? rows : organization;
	nameLayout->addWidget(m_name);
	m_nameError = addError(nameLayout, "nameError");
	markField(m_nameError, m_name);
	organization->addWidget(m_dated);

	auto preview = addSection(QStringLiteral("Предпросмотр структуры"), "collectPreview", rows);
	connect(column->findChild<QPushButton*>(QStringLiteral("collectPreview")), &QPushButton::toggled,
			this, &FileCollectDialog::fitHeight);
	preview->setContentsMargins(0, 4, 0, 4);
	m_preview->setObjectName(QStringLiteral("preview"));
	m_preview->setTextFormat(Qt::PlainText);
	// длинные имена обрезаются, а не растягивают окно
	m_preview->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Minimum);
	preview->addWidget(m_preview);
	rows->addStretch();

	return column;
}



void FileCollectDialog::createAdvanced(QVBoxLayout* into)
{
	auto section = addSection(QStringLiteral("Дополнительные параметры"), "collectOptions", into);
	auto content = section->parentWidget();
	auto grid = new QGridLayout;
	grid->setHorizontalSpacing(24);
	grid->setVerticalSpacing(8);

	m_recursive->setObjectName(QStringLiteral("recursive"));
	m_keepStructure->setObjectName(QStringLiteral("keepStructure"));
	m_keepStructure->setChecked(true);
	m_skipTemporary->setObjectName(QStringLiteral("skipTemporary"));
	m_skipTemporary->setChecked(true);
	m_limit->setObjectName(QStringLiteral("sizeLimit"));
	m_limitValue->setObjectName(QStringLiteral("sizeLimitValue"));
	m_limitValue->setRange(1, 100000);
	m_limitValue->setButtonSymbols(QAbstractSpinBox::NoButtons);
	m_limitValue->setValue(100);
	m_limitValue->setSuffix(QStringLiteral(" МБ"));
	m_limitValue->setAccessibleName(QStringLiteral("Наибольший размер файла"));
	m_limitValue->setEnabled(false);
	connect(m_limit, &QCheckBox::toggled, m_limitValue, &QWidget::setEnabled);

	m_conflict->setObjectName(QStringLiteral("conflict"));
	// порядок как в CollectOptions::Conflict
	m_conflict->addItems({QStringLiteral("Переименовать новый"), QStringLiteral("Не брать новый"),
						  QStringLiteral("Заменить прежний")});

	auto limitRow = new QHBoxLayout;
	limitRow->addWidget(m_limit);
	limitRow->addWidget(m_limitValue);
	limitRow->addStretch();
	auto conflictRow = new QHBoxLayout;
	conflictRow->addWidget(label(QStringLiteral("Если файл уже есть"), nullptr, m_conflict));
	conflictRow->addWidget(m_conflict, 1);

	grid->addWidget(m_recursive, 0, 0);
	grid->addWidget(m_keepStructure, 1, 0);
	grid->addWidget(m_skipTemporary, 2, 0);
	grid->addLayout(limitRow, 0, 1);
	grid->addLayout(conflictRow, 1, 1);
	grid->addWidget(label(QStringLiteral("Скрытые файлы и ярлыки не собираются никогда."), "muted"), 2, 1);
	grid->setColumnStretch(0, 1);
	grid->setColumnStretch(1, 1);
	section->addLayout(grid);

	// окно растёт вместе с блоком, пока помещается на экране; сам блок раскрывается плавно
	connect(m_content->findChild<QPushButton*>(QStringLiteral("collectOptions")), &QPushButton::toggled, this,
			[this, content](bool open) {
		fitHeight();
		if (open && MapTheme::motion())
		{
			auto animation = new QPropertyAnimation(content, "maximumHeight", content);
			animation->setDuration(160);
			animation->setStartValue(0);
			animation->setEndValue(content->sizeHint().height());
			connect(animation, &QPropertyAnimation::finished, this, [this, content]() {
				content->setMaximumHeight(QWIDGETSIZE_MAX);
				// высота блока окончательна только после отложенной перекладки
				QTimer::singleShot(0, this, [this, content]() {
					fitHeight();
					m_scroll->ensureWidgetVisible(content);
				});
			});
			animation->start(QAbstractAnimation::DeleteWhenStopped);
		}
	});
}



void FileCollectDialog::showRecent()
{
	while (auto item = m_recent->takeAt(0))
	{
		if (item->widget())
		{
			item->widget()->hide();
			item->widget()->deleteLater();
		}
		delete item;
	}

	const auto values = CommandHistory::read(userConfig(), HistoryKey).mid(0, 4);
	for (int i = 0; i < values.size(); ++i)
	{
		const auto value = values[i];
		auto item = new QPushButton;
		item->setObjectName(QStringLiteral("recentFolder"));
		item->setProperty("kind", QStringLiteral("link"));
		item->setCursor(Qt::PointingHandCursor);
		item->setAutoDefault(false);
		item->setToolTip(value);
		item->setText(item->fontMetrics().elidedText(sourceTitle(value), Qt::ElideMiddle, 180)
						  .replace(QLatin1Char('&'), QStringLiteral("&&")));
		connect(item, &QPushButton::clicked, this, [this, value]() { selectSource(value); });
		m_recent->addWidget(item, i / 2, i % 2, Qt::AlignLeft);
	}
	m_recentBox->setVisible(values.isEmpty() == false);
}



void FileCollectDialog::selectSource(const QString& source)
{
	auto id = int(presets().size());
	for (int i = 0; i < presets().size(); ++i)
	{
		if (presets()[i].first.compare(source, Qt::CaseInsensitive) == 0)
		{
			id = i;
		}
	}
	m_sources->button(id)->setChecked(true);
	if (id == presets().size())
	{
		m_path->setText(source);
	}
	m_path->setVisible(id == presets().size());
	m_sourceHint->setText(id == presets().size()
							  ? QStringLiteral("Полный путь или путь от профиля вошедшего ученика.")
							  : QStringLiteral("Из профиля вошедшего ученика. Папки, перенесённые в OneDrive, не находятся."));
	refresh();
}



QString FileCollectDialog::source() const
{
	const auto selected = m_sources->checkedButton()->property("source").toString();
	if (selected != CustomSource)
	{
		return selected;
	}
	auto path = m_path->text().trimmed();
	// ученический ПК сравнивает полный путь буквально, поэтому без «/», «..» и хвостовой черты
	return path.isEmpty() ? path : QDir::toNativeSeparators(QDir::cleanPath(path));
}



CollectOptions FileCollectDialog::options() const
{
	CollectOptions options;
	QStringList extensions;
	const auto buttons = m_categories->buttons();
	for (auto button : buttons)
	{
		if (button->isChecked())
		{
			extensions.append(categories()[m_categories->id(button)].second);
		}
	}
	extensions.append(m_extensions->text());
	options.extensions = CollectOptions::parseExtensions(extensions.join(QLatin1Char(' ')));
	options.recursive = m_recursive->isChecked();
	options.keepStructure = m_keepStructure->isChecked();
	options.skipTemporary = m_skipTemporary->isChecked();
	options.maximumFileSize = m_limit->isChecked() ? qint64(m_limitValue->value()) * 1024 * 1024 : 0;
	options.layout = CollectOptions::Layout(m_layoutBox->currentIndex());
	options.conflict = CollectOptions::Conflict(m_conflict->currentIndex());
	return options;
}



QString FileCollectDialog::collectionName(const QDateTime& now) const
{
	QStringList parts;
	if (m_name->text().trimmed().isEmpty() == false)
	{
		parts.append(m_name->text().trimmed());
	}
	if (m_dated->isChecked())
	{
		parts.append(now.toString(QStringLiteral("yyyy-MM-dd_HH-mm")));
	}
	return parts.join(QLatin1Char('/'));
}



QString FileCollectDialog::checkDestination(QString* note) const
{
	const auto path = m_destination->text().trimmed();
	if (path.isEmpty() || QDir::isRelativePath(path))
	{
		return QStringLiteral("Укажите полный путь к папке на этом компьютере");
	}

	auto existing = QDir::cleanPath(path);
	while (QFileInfo::exists(existing) == false && QFileInfo(existing).path() != existing)
	{
		existing = QFileInfo(existing).path();
	}
	if (QFileInfo(existing).isDir() == false)
	{
		return QFileInfo::exists(existing) ? QStringLiteral("Это файл, а не папка")
										   : QStringLiteral("Такого диска или сетевой папки нет");
	}

	// права на Windows надёжно показывает только попытка записи
	QTemporaryFile probe(existing + QStringLiteral("/.veyon-XXXXXX"));
	if (probe.open() == false)
	{
		return QStringLiteral("Нет прав на запись в эту папку");
	}

	*note = existing == QDir::cleanPath(path) ? QStringLiteral("Папка есть, запись разрешена.")
											  : QStringLiteral("Папки ещё нет — она будет создана.");
	return {};
}



void FileCollectDialog::refresh()
{
	if (m_destinationTimer.isActive() == false)
	{
		QString note;
		m_destinationProblem = checkDestination(&note);
		showError(m_destinationError, m_destinationProblem);
		m_destinationNote->setText(note);
		m_destinationNote->setVisible(m_destinationProblem.isEmpty());
	}

	const auto custom = m_sources->checkedButton() &&
						m_sources->checkedButton()->property("source").toString() == CustomSource;
	static const QRegularExpression controls(QStringLiteral("[\\x00-\\x1F\\x7F\"<>|*?]"));
	const auto sourceProblem = custom && m_path->text().trimmed().isEmpty() ? QStringLiteral("Укажите папку") :
							   custom && m_path->text().contains(controls) ? QStringLiteral("Недопустимые символы в пути") :
																			 QString();
	showError(m_sourceError, sourceProblem);

	QString invalid;
	CollectOptions::parseExtensions(m_extensions->text(), &invalid);
	const auto extensionProblem = invalid.isEmpty() ? QString() : QStringLiteral("Не похоже на расширение: %1").arg(invalid);
	showError(m_extensionsError, extensionProblem);

	// набранное расширение отменяет «Все файлы»; без единого выбора берётся всё
	const auto typed = m_extensions->text().trimmed().isEmpty() == false;
	const auto buttons = m_categories->buttons();
	const auto any = std::any_of(buttons.cbegin(), buttons.cend(), [this](QAbstractButton* button) {
		return m_categories->id(button) != 0 && button->isChecked();
	});
	m_categories->button(0)->setChecked(typed == false && any == false);

	const auto name = m_name->text().trimmed();
	const auto nameRequired = m_controller.collectionDirectory() == FileCollectController::CollectionDirectory::PromptUserForName;
	const auto nameProblem = name.isEmpty() ? (nameRequired ? QStringLiteral("По настройкам Veyon нужно название сбора")
															: QString()) :
							 Filesystem::isSafePathComponent(name) ? QString() :
																	 QStringLiteral("Такое имя нельзя дать папке");
	showError(m_nameError, nameProblem);

	const auto all = computers();
	const auto available = int(std::count_if(all.cbegin(), all.cend(), &FileCollectDialog::isAvailable));
	const auto unavailable = int(all.size()) - available;
	if (auto target = findChild<QLabel*>(QStringLiteral("target")))
	{
		target->setText(targetText(all, master().selectedComputerControlInterfaces().isEmpty()) +
						QStringLiteral(" · доступно: %1").arg(available) +
						(unavailable ? QStringLiteral(" · недоступно: %1").arg(unavailable) : QString()));
	}

	// в раскрытом списке видно, почему ПК недоступен
	if (auto names = findChild<QListWidget*>(QStringLiteral("targets")))
	{
		for (int i = 0; i < std::min(names->count(), int(all.size())); ++i)
		{
			const auto reason = all[i]->state() != ComputerControlInterface::State::Connected ? QStringLiteral(" — не в сети") :
								isAvailable(all[i]) ? QString() : QStringLiteral(" — никто не вошёл");
			names->item(i)->setText(all[i]->computerName() + reason);
		}
	}

	QStringList types;
	for (auto button : buttons)
	{
		if (button->isChecked())
		{
			types.append(button->text().toLower());
		}
	}
	if (typed)
	{
		types.append(QStringLiteral("другие расширения"));
	}

	const auto problem = available == 0 ? QStringLiteral("Ни на одном ПК нет связи или вошедшего ученика") :
						 sourceProblem.isEmpty() == false ? sourceProblem :
						 extensionProblem.isEmpty() == false ? extensionProblem :
						 nameProblem.isEmpty() == false ? nameProblem : m_destinationProblem;
	summary()->setText(problem.isEmpty() ? QStringLiteral("ПК: %1 · доступно: %2 · %3")
											   .arg(all.size()).arg(available).arg(types.join(QStringLiteral(", ")))
										 : problem);
	summary()->setStyleSheet(problem.isEmpty() ? QString() : QStringLiteral("color: %1;").arg(MapTheme::ErrorText.name()));
	actionButton()->setText(available ? QStringLiteral("Собрать файлы с %1 ПК").arg(available) : QStringLiteral("Собрать файлы"));
	actionButton()->setEnabled(problem.isEmpty());

	refreshPreview();
}



void FileCollectDialog::refreshPreview()
{
	const auto current = options();
	const auto name = collectionName(QDateTime::currentDateTime());
	const auto destination = QDir::cleanPath(m_destination->text().trimmed());
	auto root = destination.section(QLatin1Char('/'), -1);
	root = root.isEmpty() ? destination : root;

	QStringList lines{root + QLatin1Char('/')};
	int depth = 1;
	const auto add = [&lines, &depth](const QString& text) { lines.append(QString(depth * 3, QLatin1Char(' ')) + text); };
	const auto parts = name.split(QLatin1Char('/'), Qt::SkipEmptyParts);
	for (const auto& part : parts)
	{
		add(part + QLatin1Char('/'));
		++depth;
	}

	const auto files = [&]() {
		const auto extension = current.extensions.value(0, QStringLiteral("docx"));
		add(QStringLiteral("Работа.") + extension);
		if (current.recursive && current.keepStructure)
		{
			add(QStringLiteral("Задание/"));
			++depth;
			add(QStringLiteral("Отчёт.") + extension);
			--depth;
		}
	};

	if (current.layout == CollectOptions::Layout::SingleFolder)
	{
		files();
		if (current.conflict == CollectOptions::Conflict::Rename)
		{
			add(QStringLiteral("Работа (2).%1").arg(current.extensions.value(0, QStringLiteral("docx"))));
		}
	}
	else
	{
		// настоящие имена кабинетов и компьютеров, для примера первые два
		QString room;
		const auto all = computers();
		for (int i = 0; i < std::min(2, int(all.size())); ++i)
		{
			const auto computerRoom = all[i]->computer().location();
			const auto byRoom = current.layout == CollectOptions::Layout::PerRoomAndComputer && computerRoom.isEmpty() == false;
			if (byRoom && computerRoom != room)
			{
				depth = int(parts.size()) + 1;
				add(computerRoom + QLatin1Char('/'));
				room = computerRoom;
			}
			depth = int(parts.size()) + (byRoom ? 2 : 1);
			add(all[i]->computerName() + QLatin1Char('/'));
			if (i == 0)
			{
				++depth;
				files();
			}
		}
		if (all.size() > 2)
		{
			depth = int(parts.size()) + 1;
			add(QStringLiteral("…"));
		}
	}

	const auto resized = m_preview->text().count(QLatin1Char('\n')) != lines.size() - 1;
	m_preview->setText(lines.join(QLatin1Char('\n')));
	// число строк изменилось — окно подстраивается, чтобы низ не уезжал за край
	if (resized && isVisible())
	{
		QTimer::singleShot(0, this, &FileCollectDialog::fitHeight);
	}
}



void FileCollectDialog::fitHeight()
{
	m_content->layout()->activate();
	layout()->activate();
	// всё, кроме прокручиваемой части
	const auto chrome = std::max(0, height() - m_scroll->height());
	const auto content = m_content->layout();
	auto wanted = content->totalSizeHint().height();
	if (content->hasHeightForWidth())
		wanted = std::max(wanted, content->totalHeightForWidth(m_scroll->viewport()->width()));
	const auto area = screen()->availableGeometry();
	resize(width(), std::min(area.height() - 48, chrome + wanted));
	if (isVisible() && frameGeometry().bottom() > area.bottom())
	{
		move(x(), std::max(area.top(), y() - (frameGeometry().bottom() - area.bottom())));
	}
}



void FileCollectDialog::showEvent(QShowEvent* event)
{
	CommandDialog::showEvent(event);
	fitHeight();
}



void FileCollectDialog::setVisible(bool visible)
{
	// первый фокус — выбранная папка, а не необязательное поле расширений
	if (visible && isVisible() == false && focusWidget() == nullptr)
	{
		m_sources->checkedButton()->setFocus(Qt::OtherFocusReason);
	}
	CommandDialog::setVisible(visible);
}



void FileCollectDialog::start()
{
	const auto name = collectionName(QDateTime::currentDateTime());
	m_controller.setInterfaces(computers());
	if (m_controller.collections().isEmpty())
	{
		showError(m_sourceError, QStringLiteral("Ни на одном из этих ПК сейчас нет вошедшего пользователя"));
		return;
	}

	const auto destination = QDir::cleanPath(m_destination->text().trimmed());
	m_controller.setOptions(options());
	m_controller.setCollectSourceDirectory(source());
	m_controller.setDestinationDirectory(destination);
	m_controller.setCollectionName(name);

	if (VeyonCore::filesystem().ensurePathExists(m_controller.outputDirectory()) == false)
	{
		showError(m_destinationError, QStringLiteral("Не удалось создать папку %1")
										  .arg(QDir::toNativeSeparators(m_controller.outputDirectory())));
		return;
	}

	CommandHistory::add(userConfig(), HistoryKey, source());
	CommandHistory::add(userConfig(), DestinationKey, destination);
	QDialog::accept();
}
