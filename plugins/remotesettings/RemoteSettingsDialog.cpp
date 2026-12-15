// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>

#include <QAbstractButton>
#include <QBuffer>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHeaderView>
#include <QImageReader>
#include <QInputDialog>
#include <QIntValidator>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QScrollArea>
#include <QScrollBar>
#include <QTableWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "AdminCredential.h"

#include "FeatureManager.h"
#include "MapTheme.h"
#include "PlatformCoreFunctions.h"
#include "PlatformPluginInterface.h"
#include "PlatformUserFunctions.h"
#include "RemoteSettingsDialog.h"
#include "RemoteSettingsManager.h"
#include "VeyonCore.h"
#include "VeyonMasterInterface.h"

using MapTheme::Icon;


namespace
{

struct Category {
	const char* id;
	const char* title;
	Icon icon;
	// по этим словам поиск открывает раздел
	const char* words;
};

// читаются заранее, открытый раздел — первым. «Обновлений» здесь нет: там поиск в Windows Update
const char* const Prefetch[] = {"home", "defaults", "personalization", "power", "system", "network", "accounts",
								"devices", "security", "restrictions", "services", "programs", "storage"};


// список функций без значений: по нему раздел виден сразу (обновляется lab/panel/catalog.ps1)
const QJsonObject& catalog()
{
	static const auto value = []() {
		QFile file(QStringLiteral(":/remotesettings/catalog.json"));
		return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject{};
	}();
	return value;
}


const Category Categories[] = {
	{"home", "Главная", Icon::Grid, "обзор состояние"},
	{"personalization", "Персонализация", Icon::Image, "обои фон тема цвет акцент заставка блокировка панель задач значки"},
	{"power", "Электропитание", Icon::Power, "сон монитор гибернация схема кнопка крышка usb процессор диск"},
	{"system", "Система", Icon::Monitor, "имя компьютер windows процессор память видеокарта bios дата время часовой пояс язык регион разрешение масштаб уведомления"},
	{"programs", "Программы", Icon::Window, "приложения удалить автозагрузка компоненты версия"},
	{"defaults", "По умолчанию", Icon::Layers, "по умолчанию браузер pdf фото видео музыка открывать чем"},
	{"network", "Сеть", Icon::Globe, "адаптер ip mac dns шлюз dhcp прокси wi-fi wake"},
	{"accounts", "Учётные записи", Icon::Person, "пользователи группы сеансы пароль администратор"},
	{"devices", "Устройства", Icon::Keyboard, "принтер usb монитор звук драйвер"},
	{"security", "Безопасность", Icon::Shield, "брандмауэр defender антивирус uac политика пароли"},
	{"updates", "Обновления Windows", Icon::Refresh, "обновление перезагрузка активные часы wsus"},
	{"restrictions", "Ограничения", Icon::Lock, "запретить диспетчер реестр панель управления usb накопители установка"},
	{"storage", "Хранилище", Icon::Folder, "диск место временные файлы корзина накопитель"},
	{"services", "Службы", Icon::Gear, "служба запуск остановить"},
	{"profiles", "Профили", Icon::Layers, "профиль конфигурация соответствие экзамен учебный"},
	{"history", "Результаты и журнал", Icon::Info, "журнал история результаты откат восстановить очередь"},
};

// «Мой набор» — профиль, в который сам складывается всё применённое: новому ПК он ставится одной кнопкой
const auto SavedSet = QStringLiteral("Мой набор");
const auto PowerFirst = QStringList{QStringLiteral("power.scheme"), QStringLiteral("power.hibernation")};
// профиль не переносит то, что у каждого ПК своё
const auto ProfileCategories = QStringList{QStringLiteral("personalization"), QStringLiteral("power"),
										   QStringLiteral("restrictions")};


class Switch : public QAbstractButton
{
public:
	Switch()
	{
		setCheckable(true);
		setCursor(Qt::PointingHandCursor);
		setFocusPolicy(Qt::StrongFocus);
	}
	// на компьютерах по-разному: ползунок посередине
	void setMixed(bool mixed)
	{
		m_mixed = mixed;
		update();
	}
	QSize sizeHint() const override
	{
		return {46, 26};
	}

protected:
	void nextCheckState() override
	{
		m_mixed = false;
		QAbstractButton::nextCheckState();
	}
	void paintEvent(QPaintEvent*) override
	{
		QPainter painter(this);
		painter.setRenderHint(QPainter::Antialiasing);
		const QRectF track(1, 1, width() - 2, height() - 2);
		const auto on = isChecked() && m_mixed == false;
		painter.setPen(hasFocus() ? QPen(MapTheme::Primary, 2) : QPen(Qt::NoPen));
		painter.setBrush(isEnabled() == false ? MapTheme::Border : on ? MapTheme::ActionFill : MapTheme::BorderStrong);
		painter.drawRoundedRect(track, track.height() / 2, track.height() / 2);
		const auto knob = track.height() - 6;
		const auto x = m_mixed ? (width() - knob) / 2 : on ? track.right() - knob - 3 : track.left() + 3;
		painter.setPen(Qt::NoPen);
		painter.setBrush(MapTheme::Surface);
		painter.drawEllipse(QRectF(x, track.top() + 3, knob, knob));
	}

private:
	bool m_mixed = false;
};


QLabel* label(const QString& text, const char* kind = nullptr)
{
	auto result = new QLabel(text);
	result->setTextFormat(Qt::PlainText);
	result->setWordWrap(true);
	if (kind)
	{
		result->setProperty("kind", QLatin1String(kind));
	}
	return result;
}


QPushButton* button(const QString& text, const char* kind = nullptr)
{
	auto result = new QPushButton(text);
	result->setCursor(Qt::PointingHandCursor);
	result->setAutoDefault(false);
	if (kind)
	{
		result->setProperty("kind", QLatin1String(kind));
	}
	return result;
}


QVBoxLayout* card(QVBoxLayout* page, const QString& title)
{
	auto frame = new QFrame;
	frame->setProperty("kind", QStringLiteral("card"));
	// карточка по высоте содержимого, свободное место остаётся снизу
	frame->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
	auto layout = new QVBoxLayout(frame);
	layout->setContentsMargins(20, 14, 20, 14);
	layout->setSpacing(10);
	if (title.isEmpty() == false)
	{
		layout->addWidget(label(title, "heading"));
	}
	page->addWidget(frame);
	return layout;
}


QTableWidget* table(const QStringList& columns, int rows)
{
	auto result = new QTableWidget(rows, int(columns.size()));
	result->setHorizontalHeaderLabels(columns);
	result->setEditTriggers(QAbstractItemView::NoEditTriggers);
	result->setSelectionBehavior(QAbstractItemView::SelectRows);
	result->verticalHeader()->hide();
	result->horizontalHeader()->setStretchLastSection(true);
	result->setWordWrap(false);
	result->setFixedHeight(std::min(460, 44 + rows * 32 + 18));
	return result;
}


void setCell(QTableWidget* view, int row, int column, const QString& text, const QString& tip = {})
{
	auto item = new QTableWidgetItem(text);
	item->setToolTip(tip.isEmpty() ? text : tip);
	view->setItem(row, column, item);
}


void fitColumns(QTableWidget* view, int limit)
{
	view->resizeColumnsToContents();
	for (int column = 0; column < view->columnCount(); ++column)
	{
		view->setColumnWidth(column, std::min(view->columnWidth(column) + 12, limit));
	}
}


QString optionLabel(const QJsonObject& setting, const QString& value)
{
	const auto options = setting.value(QStringLiteral("options")).toArray();
	for (const auto& option : options)
	{
		if (option.toObject().value(QStringLiteral("value")).toString() == value)
		{
			return option.toObject().value(QStringLiteral("label")).toString();
		}
	}
	return value;
}


QString plain(const QJsonValue& value)
{
	if (value.isBool())
	{
		return value.toBool() ? QStringLiteral("включено") : QStringLiteral("выключено");
	}
	if (value.isDouble())
	{
		return QString::number(value.toDouble());
	}
	// прежние значения, запомненные по пользователям
	if (value.isObject())
	{
		const auto users = value.toObject().value(QStringLiteral("perUser")).toObject();
		QStringList values;
		for (const auto& item : users)
		{
			const auto text = plain(item);
			if (values.contains(text) == false)
			{
				values.append(text);
			}
		}
		return values.size() == 1 ? values.first() : QStringLiteral("у каждого своё: ") + values.join(QStringLiteral(", "));
	}
	return value.toString();
}


// «мин (0 — никогда)» в значениях сокращается до «мин»
QString unit(const QJsonObject& setting)
{
	return setting.value(QStringLiteral("unit")).toString().section(QLatin1Char(' '), 0, 0);
}


// у числа есть значение «никогда» (ноль): время до сна, до выключения экрана и т. п.
bool hasNever(const QJsonObject& setting)
{
	return setting.value(QStringLiteral("min")).toInt() == 0 &&
		   setting.value(QStringLiteral("unit")).toString().contains(QStringLiteral("никогда"));
}


QString numberText(const QJsonObject& setting, const QString& text, int result, bool ok)
{
	return ok && result == 0 && hasNever(setting) ? QStringLiteral("никогда") : text + QLatin1Char(' ') + unit(setting);
}


// как значение показывать человеку
QString shown(const QJsonObject& setting)
{
	const auto type = setting.value(QStringLiteral("type")).toString();
	const auto value = setting.value(QStringLiteral("value"));
	if (type == QStringLiteral("choice"))
	{
		return optionLabel(setting, value.toString());
	}
	if (type == QStringLiteral("number"))
	{
		return numberText(setting, plain(value), value.toInt(), value.isDouble());
	}
	if ((type == QStringLiteral("image") || type == QStringLiteral("text")) && value.toString().isEmpty())
	{
		return QStringLiteral("не задано");
	}
	return plain(value);
}


QString stateText(const QString& status)
{
	return status == QStringLiteral("unsupported") ? QStringLiteral("не поддерживается") :
		   status == QStringLiteral("denied") ? QStringLiteral("недостаточно прав") :
												QStringLiteral("ошибка");
}


QString csv(QString value)
{
	value.replace(QLatin1Char('"'), QStringLiteral("\"\""));
	// чтобы Excel не принял значение за формулу
	if (value.startsWith(QLatin1Char('=')) || value.startsWith(QLatin1Char('+')) || value.startsWith(QLatin1Char('@')))
	{
		value.prepend(QLatin1Char('\''));
	}
	return QLatin1Char('"') + value + QLatin1Char('"');
}


// значок строки настройки: по смыслу там, где он есть, иначе значок раздела
Icon rowIcon(const QString& id, Icon section)
{
	static const QList<std::pair<const char*, Icon>> Prefixes{
		{"def.browser", Icon::Globe}, {"def.mail", Icon::Message}, {"def.maps", Icon::Building},
		{"def.audio", Icon::Play}, {"def.photo", Icon::Image}, {"def.video", Icon::Camera},
		{"def.open", Icon::External}, {"def.", Icon::Folder}};
	for (const auto& [prefix, icon] : Prefixes)
	{
		if (id.startsWith(QLatin1String(prefix)))
		{
			return icon;
		}
	}
	return section;
}


}


bool currentUserIsAdministrator()
{
	auto& users = VeyonCore::platform().userFunctions();
	const auto groups = users.groupsOfUser(users.queryCurrentUserProperty(PlatformUserFunctions::UserProperty::LoginName), false);
	for (const auto& group : groups)
	{
		if (users.userGroupSecurityIdentifier(group) == QStringLiteral("S-1-5-32-544"))
		{
			return true;
		}
	}
	return VeyonCore::platform().coreFunctions().isRunningAsAdmin();
}




RemoteSettingsDialog::RemoteSettingsDialog(RemoteSettingsManager& manager, VeyonMasterInterface& master,
										   const ComputerControlInterfaceList& computers) :
	QDialog(master.mainWindow(), Qt::Window),
	m_manager(manager),
	m_master(master),
	m_isAdministrator(currentUserIsAdministrator())
{
	setObjectName(QStringLiteral("remoteSettings"));
	setWindowTitle(QStringLiteral("Панель управления"));
	resize(1220, 800);
	// расположение как в «Параметрах» Windows: слева компьютеры, поиск и разделы, справа страница с карточками
	setStyleSheet(MapTheme::resolve(QStringLiteral(
		"#remoteSettings { background: @Background; }"
		"#remoteSettingsNav { background: transparent; border: none; outline: 0; font-weight: 600; }"
		"#remoteSettingsNav::item { height: 38px; padding-left: 8px; border-radius: 8px; border-left: 3px solid transparent;"
		" color: @TextPrimary; }"
		"#remoteSettingsNav::item:hover { background: @Neutral; }"
		"#remoteSettingsNav::item:selected { background: @Surface; color: @TextPrimary; border-left: 3px solid @Primary; }"
		"#remoteSettingsPage, QScrollArea { background: @Background; border: none; }"
		"#remoteSettings QPushButton#panelTargets { text-align: left; padding: 10px 12px; min-height: 42px;"
		" background: transparent; border: 1px solid transparent; border-radius: 10px; color: @TextPrimary; }"
		"#remoteSettings QPushButton#panelTargets:hover { background: @Neutral; }"
		"#remoteSettings QPushButton#panelTargets:focus { border: 1px solid @Primary; }"
		"#remoteSettings QFrame[kind=\"row\"] { background: @Surface; border: 1px solid @Border; border-radius: 8px; }"
		"#remoteSettings QLabel[kind=\"group\"] { font-weight: 800; padding: 12px 2px 2px 2px; }"
		"#remoteSettings QLabel[kind=\"page\"] { font-family: Manrope; font-size: 28px; font-weight: 800; }"
		"#remoteSettings QPushButton[tile=\"true\"] { text-align: left; padding: 12px 14px; }")));

	auto layout = new QHBoxLayout(this);
	layout->setContentsMargins(12, 14, 16, 14);
	layout->setSpacing(18);

	auto side = new QVBoxLayout;
	side->setSpacing(10);
	m_computers = button({});
	m_computers->setObjectName(QStringLiteral("panelTargets"));
	m_computers->setToolTip(QStringLiteral("Изменить список компьютеров"));
	m_computers->setIcon(QIcon(MapTheme::badge(Icon::Monitor, MapTheme::ActionFill, MapTheme::PrimaryLight)));
	m_computers->setIconSize({40, 40});
	side->addWidget(m_computers);
	m_search = new QLineEdit;
	m_search->setObjectName(QStringLiteral("panelSearch"));
	m_search->setPlaceholderText(QStringLiteral("Найти настройку"));
	m_search->setClearButtonEnabled(true);
	m_search->addAction(MapTheme::icon(Icon::Search), QLineEdit::LeadingPosition);
	side->addWidget(m_search);
	m_nav = new QListWidget;
	m_nav->setObjectName(QStringLiteral("remoteSettingsNav"));
	m_nav->setIconSize({20, 20});
	for (const auto& item : Categories)
	{
		auto entry = new QListWidgetItem(MapTheme::icon(item.icon, MapTheme::ActionFill), QString::fromUtf8(item.title), m_nav);
		entry->setData(Qt::UserRole, QString::fromUtf8(item.id));
	}
	side->addWidget(m_nav, 1);
	auto sidebar = new QWidget;
	sidebar->setFixedWidth(252);
	side->setContentsMargins(0, 0, 0, 0);
	sidebar->setLayout(side);
	layout->addWidget(sidebar);

	auto main = new QVBoxLayout;
	main->setSpacing(8);
	auto header = new QHBoxLayout;
	m_title = label({}, "page");
	m_title->setObjectName(QStringLiteral("panelTitle"));
	header->addWidget(m_title, 1);
	auto restore = button(QStringLiteral("Восстановить прежние"));
	restore->setObjectName(QStringLiteral("panelRestore"));
	restore->setToolTip(QStringLiteral("Вернуть значения, которые были до последней отправки"));
	auto refresh = button(QStringLiteral("Обновить"));
	refresh->setObjectName(QStringLiteral("panelRefresh"));
	header->addWidget(restore);
	header->addWidget(refresh);
	main->addLayout(header);
	m_summary = label({}, "muted");
	m_summary->setObjectName(QStringLiteral("panelSummary"));
	main->addWidget(m_summary);
	m_scroll = new QScrollArea;
	m_scroll->setWidgetResizable(true);
	main->addWidget(m_scroll, 1);
	layout->addLayout(main, 1);

	// полоса изменений появляется, только когда есть что применить или операции ещё идут
	m_bar = new QFrame;
	m_bar->setObjectName(QStringLiteral("panelBar"));
	m_bar->setProperty("kind", QStringLiteral("card"));
	auto footer = new QHBoxLayout(m_bar);
	footer->setContentsMargins(16, 10, 16, 10);
	m_status = label({}, "muted");
	m_status->setObjectName(QStringLiteral("panelStatus"));
	footer->addWidget(m_status, 1);
	m_scope = new MapTheme::ComboBox;
	m_scope->setObjectName(QStringLiteral("panelScope"));
	m_scope->addItem(QStringLiteral("Только вошедший пользователь"), QStringLiteral("user"));
	m_scope->addItem(QStringLiteral("Все пользователи и новые"), QStringLiteral("all"));
	m_scope->setToolTip(QStringLiteral("Для обоев, темы и других личных настроек"));
	footer->addWidget(m_scope);
	m_remember = new MapTheme::CheckBox;
	m_remember->setObjectName(QStringLiteral("panelRemember"));
	m_remember->setText(QStringLiteral("Запомнить для новых ПК"));
	m_remember->setToolTip(QStringLiteral("Дописать эти настройки в «Мой набор» на главной странице"));
	m_remember->setChecked(true);
	footer->addWidget(m_remember);
	m_revert = button(QStringLiteral("Отменить изменения"));
	m_revert->setObjectName(QStringLiteral("panelRevert"));
	m_apply = button(QStringLiteral("Применить"), "primary");
	m_apply->setObjectName(QStringLiteral("panelApply"));
	footer->addWidget(m_revert);
	footer->addWidget(m_apply);
	main->addWidget(m_bar);

	m_render = new QTimer(this);
	m_render->setSingleShot(true);
	connect(m_render, &QTimer::timeout, this, &RemoteSettingsDialog::render);

	connect(m_computers, &QPushButton::clicked, this, &RemoteSettingsDialog::chooseTargets);
	connect(refresh, &QPushButton::clicked, this, [this]() {
		m_answers.clear();
		loadAll(true);
		scheduleRender();
	});
	connect(m_revert, &QPushButton::clicked, this, [this]() {
		m_changes.clear();
		m_previews.clear();
		updateFooter();
		scheduleRender();
	});
	connect(restore, &QPushButton::clicked, this, [this]() { restorePrevious({}); });
	connect(m_apply, &QPushButton::clicked, this, [this]() { applyChanges(m_remember->isChecked()); });
	connect(m_nav, &QListWidget::currentRowChanged, this, [this]() {
		m_scroll->verticalScrollBar()->setValue(0);
		// открытый раздел читается первым, даже если другие уже стоят в очереди
		m_manager.focus(category());
		if (const auto item = m_nav->currentItem())
		{
			m_title->setText(item->text());
		}
		load(category(), false);
		render();
	});
	connect(m_search, &QLineEdit::textChanged, this, [this](const QString& text) {
		// раздел по словам; внутри раздела строки отбирает render()
		const auto needle = text.trimmed().toLower();
		if (needle.size() > 1)
		{
			for (const auto& item : Categories)
			{
				const auto words = QString::fromUtf8(item.title).toLower() + QLatin1Char(' ') + QString::fromUtf8(item.words);
				if (words.contains(needle))
				{
					showCategory(QString::fromUtf8(item.id));
					break;
				}
			}
		}
		scheduleRender();
	});
	connect(&m_manager, &RemoteSettingsManager::queried, this, &RemoteSettingsDialog::received);
	connect(&m_manager, &RemoteSettingsManager::historyChanged, this, [this]() {
		updateFooter();
		if (category() == QStringLiteral("history"))
		{
			scheduleRender();
		}
	});
	connect(&m_manager, &RemoteSettingsManager::progressChanged, this, [this]() {
		updateHeader();
		updateFooter();
	});

	setTargets(computers);
	if (m_nav->currentRow() < 0)
	{
		m_nav->setCurrentRow(0);
	}
	// без явного выбора компьютеров панель сначала спрашивает, а не берёт все
	if (m_targets.isEmpty())
	{
		QTimer::singleShot(0, this, &RemoteSettingsDialog::chooseTargets);
	}
}



QString RemoteSettingsDialog::category() const
{
	const auto item = m_nav->currentItem();
	return item ? item->data(Qt::UserRole).toString() : QStringLiteral("home");
}



void RemoteSettingsDialog::showCategory(const QString& id)
{
	for (int row = 0; row < m_nav->count(); ++row)
	{
		if (m_nav->item(row)->data(Qt::UserRole).toString() == id)
		{
			m_nav->setCurrentRow(row);
		}
	}
}



ComputerControlInterface::Pointer RemoteSettingsDialog::computer(const QString& host) const
{
	const auto& all = m_master.allComputerControlInterfaces();
	for (const auto& item : all)
	{
		if (item->computer().hostName() == host)
		{
			return item;
		}
	}
	return {};
}



void RemoteSettingsDialog::setTargets(const ComputerControlInterfaceList& computers)
{
	for (const auto& item : std::as_const(m_targets))
	{
		disconnect(item.data(), nullptr, this, nullptr);
	}
	m_targets = computers;
	for (const auto& item : std::as_const(m_targets))
	{
		connect(item.data(), &ComputerControlInterface::stateChanged, this, [this]() {
			loadAll(false);
			updateHeader();
			scheduleRender();
		});
	}
	// набор компьютеров другой — несохранённые изменения не переносятся
	m_changes.clear();
	m_previews.clear();
	m_answers.clear();
	updateHeader();
	updateFooter();
	loadAll(false);
	scheduleRender();
}



void RemoteSettingsDialog::load(const QString& id, bool force)
{
	if (id == QStringLiteral("history") || id == QStringLiteral("profiles"))
	{
		return;
	}

	for (const auto& item : std::as_const(m_targets))
	{
		const auto host = item->computer().hostName();
		auto& answers = m_answers[id];
		const auto offline = RemoteSettingsManager::isOnline(item) == false;
		const auto known = answers.contains(host);
		if (offline)
		{
			if (known == false)
			{
				answers.insert(host, {false, QStringLiteral("недоступен"), {}});
			}
			continue;
		}
		if (force == false && known && answers.value(host).error != QStringLiteral("недоступен"))
		{
			continue;
		}
		answers.insert(host, {});
		m_manager.query(item, id);
	}
}



void RemoteSettingsDialog::loadAll(bool force)
{
	load(category(), force);
	for (const auto id : Prefetch)
	{
		if (category() != QLatin1String(id))
		{
			load(QString::fromLatin1(id), force);
		}
	}
}



bool RemoteSettingsDialog::answered(const QString& id) const
{
	const auto answers = m_answers.value(id);
	return std::any_of(m_targets.cbegin(), m_targets.cend(), [&answers](const ComputerControlInterface::Pointer& item) {
		const auto answer = answers.value(item->computer().hostName());
		return answer.pending == false && answer.error.isEmpty() && answer.data.isEmpty() == false;
	});
}



QString RemoteSettingsDialog::waiting(const QString& id) const
{
	if (m_targets.isEmpty())
	{
		return QStringLiteral("выберите компьютеры");
	}
	const auto answers = m_answers.value(id);
	const auto pending = std::any_of(m_targets.cbegin(), m_targets.cend(), [&answers](const ComputerControlInterface::Pointer& item) {
		return answers.value(item->computer().hostName()).pending;
	});
	return pending ? QStringLiteral("читается…") : QStringLiteral("нет данных");
}



void RemoteSettingsDialog::received(const QString& host, const QString& id, const QString& error,
									const QJsonObject& answer)
{
	if (m_answers.value(id).contains(host) == false)
	{
		return;
	}
	m_answers[id][host] = {false, error, answer};
	finishCapture();
	if (id == category() || category() == QStringLiteral("profiles") || category() == QStringLiteral("home"))
	{
		scheduleRender();
	}
}



void RemoteSettingsDialog::scheduleRender()
{
	m_render->start(120);
}



void RemoteSettingsDialog::updateHeader()
{
	QStringList rooms;
	int online = 0;
	for (const auto& item : std::as_const(m_targets))
	{
		const auto room = item->computer().location();
		if (room.isEmpty() == false && rooms.contains(room) == false)
		{
			rooms.append(room);
		}
		online += RemoteSettingsManager::isOnline(item) ? 1 : 0;
	}

	QStringList parts;
	if (rooms.isEmpty() == false)
	{
		parts.append(rooms.join(QStringLiteral(", ")));
	}
	if (m_targets.size() == 1)
	{
		parts.append(m_targets.first()->computerName());
	}
	parts.append(QStringLiteral("выбрано: %1").arg(m_targets.size()));
	parts.append(QStringLiteral("доступно: %1").arg(online));
	parts.append(QStringLiteral("недоступно: %1").arg(m_targets.size() - online));
	if (m_manager.pending() > m_manager.pendingApply())
	{
		parts.append(QStringLiteral("собираются данные…"));
	}
	m_summary->setText(parts.join(QStringLiteral(" · ")));

	const auto name = m_targets.size() == 1 ? m_targets.first()->computerName() :
					  rooms.isEmpty()		? QStringLiteral("Компьютеры") :
					  rooms.size() == 1		? (rooms.first().startsWith(QStringLiteral("Кабинет")) ?
										   rooms.first() : QStringLiteral("Кабинет %1").arg(rooms.first())) :
											  QStringLiteral("Кабинеты: %1").arg(rooms.size());
	m_computers->setText(m_targets.isEmpty() ? QStringLiteral("Компьютеры не выбраны\nнажмите, чтобы выбрать") :
											   QStringLiteral("%1\nвыбрано: %2 · изменить").arg(name).arg(m_targets.size()));
}



void RemoteSettingsDialog::updateFooter()
{
	QStringList parts;
	if (m_isAdministrator == false)
	{
		parts.append(QStringLiteral("Только просмотр: изменения доступны администратору этого ПК"));
	}
	if (m_changes.isEmpty() == false)
	{
		parts.append(QStringLiteral("Изменений: %1").arg(m_changes.size()));
	}
	if (m_manager.pendingApply())
	{
		parts.append(QStringLiteral("отправляется: %1").arg(m_manager.pendingApply()));
	}
	m_status->setText(parts.join(QStringLiteral(" · ")));
	m_apply->setEnabled(m_isAdministrator && m_changes.isEmpty() == false && m_targets.isEmpty() == false);
	m_revert->setEnabled(m_changes.isEmpty() == false);
	m_scope->setVisible(std::any_of(m_changes.cbegin(), m_changes.cend(), [](const Change& change) { return change.user; }));
	m_remember->setVisible(m_changes.isEmpty() == false);
	m_bar->setVisible(m_status->text().isEmpty() == false);
}



void RemoteSettingsDialog::render()
{
	const auto position = m_scroll->verticalScrollBar()->value();

	auto content = new QWidget;
	content->setObjectName(QStringLiteral("remoteSettingsPage"));
	auto page = new QVBoxLayout(content);
	page->setContentsMargins(0, 0, 8, 0);
	page->setSpacing(12);

	const auto id = category();
	if (id == QStringLiteral("history"))
	{
		renderHistory(page);
	}
	else if (id == QStringLiteral("profiles"))
	{
		renderProfiles(page);
	}
	else if (m_targets.isEmpty())
	{
		auto empty = card(page, QStringLiteral("Компьютеры не выбраны"));
		empty->addWidget(label(QStringLiteral("Нажмите кнопку вверху слева и отметьте компьютеры или кабинет."), "muted"));
		if (id == QStringLiteral("home"))
		{
			renderTiles(page);
		}
		else
		{
			renderSettings(page);
			renderTables(page);
		}
	}
	else
	{
		int pending = 0;
		QStringList failed;
		const auto answers = m_answers.value(id);
		for (const auto& item : std::as_const(m_targets))
		{
			const auto answer = answers.value(item->computer().hostName());
			if (answer.pending)
			{
				++pending;
			}
			else if (answer.error.isEmpty() == false)
			{
				failed.append(item->computerName() + QStringLiteral(" — ") + answer.error);
			}
		}
		if (pending)
		{
			page->addWidget(label(QStringLiteral("Получение настроек… осталось компьютеров: %1").arg(pending), "muted"));
		}
		if (failed.isEmpty() == false)
		{
			page->addWidget(label(failed.join(QLatin1Char('\n')), "error"));
		}

		if (id == QStringLiteral("home"))
		{
			const auto saved = RemoteSettingsManager::readProfile(SavedSet).value(QStringLiteral("settings")).toArray();
			for (const auto& value : saved)
			{
				load(value.toObject().value(QStringLiteral("category")).toString(), false);
			}
			renderHome(page);
		}
		else
		{
			if (id == QStringLiteral("accounts") && m_isAdministrator)
			{
				renderPassword(page);
			}
			renderSettings(page);
			renderTables(page);
		}
	}

	page->addStretch();
	m_scroll->setWidget(content);
	m_scroll->verticalScrollBar()->setValue(position);
	updateFooter();
}



void RemoteSettingsDialog::renderSettings(QVBoxLayout* page)
{
	const auto answers = m_answers.value(category());
	QStringList groups;
	QStringList ids;
	QHash<QString, QList<Item>> items;
	for (const auto& target : std::as_const(m_targets))
	{
		const auto settings = answers.value(target->computer().hostName()).data.value(QStringLiteral("settings")).toArray();
		for (const auto& value : settings)
		{
			const auto setting = value.toObject();
			const auto id = setting.value(QStringLiteral("id")).toString();
			const auto group = setting.value(QStringLiteral("group")).toString();
			if (items.contains(id) == false)
			{
				ids.append(id);
			}
			if (groups.contains(group) == false)
			{
				groups.append(group);
			}
			items[id].append({target->computerName(), setting});
		}
	}

	QHash<QString, QJsonObject> shape;
	for (const auto& id : std::as_const(ids))
	{
		shape.insert(id, items.value(id).first().setting);
	}
	// пока никто не ответил, функции берутся из списка: раздел не бывает пустым
	if (answered(category()) == false)
	{
		const auto known = catalog().value(QStringLiteral("settings")).toArray();
		for (const auto& value : known)
		{
			const auto setting = value.toObject();
			const auto id = setting.value(QStringLiteral("id")).toString();
			if (setting.value(QStringLiteral("category")).toString() != category() || shape.contains(id))
			{
				continue;
			}
			const auto group = setting.value(QStringLiteral("group")).toString();
			shape.insert(id, setting);
			ids.append(id);
			if (groups.contains(group) == false)
			{
				groups.append(group);
			}
		}
	}

	auto section = Icon::Gear;
	for (const auto& item : Categories)
	{
		if (category() == QLatin1String(item.id))
		{
			section = item.icon;
		}
	}

	const auto needle = m_search->text().trimmed();
	page->setSpacing(6);
	for (const auto& group : std::as_const(groups))
	{
		bool titled = false;
		for (const auto& id : std::as_const(ids))
		{
			const auto list = items.value(id);
			const auto first = shape.value(id);
			if (first.value(QStringLiteral("group")).toString() != group)
			{
				continue;
			}
			const auto matches = needle.isEmpty() || group.contains(needle, Qt::CaseInsensitive) ||
								 first.value(QStringLiteral("title")).toString().contains(needle, Qt::CaseInsensitive);
			if (matches == false)
			{
				continue;
			}
			if (titled == false)
			{
				page->addWidget(label(group, "group"));
				titled = true;
			}
			auto frame = new QFrame;
			frame->setProperty("kind", QStringLiteral("row"));
			frame->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
			frame->setMinimumHeight(60);
			auto line = new QHBoxLayout(frame);
			line->setContentsMargins(16, 10, 16, 10);
			line->setSpacing(14);
			auto picture = new QLabel;
			picture->setPixmap(MapTheme::icon(rowIcon(id, section), MapTheme::TextPrimary).pixmap(22, 22));
			line->addWidget(picture, 0, Qt::AlignVCenter);
			auto body = new QVBoxLayout;
			line->addLayout(body, 1);
			if (list.isEmpty())
			{
				body->addWidget(label(first.value(QStringLiteral("title")).toString()));
				auto value = label(waiting(category()), "muted");
				value->setObjectName(id + QStringLiteral(".waiting"));
				line->addWidget(value, 0, Qt::AlignVCenter);
			}
			else
			{
				addRow(body, id, list);
			}
			page->addWidget(frame);
		}
	}
}



void RemoteSettingsDialog::addRow(QVBoxLayout* layout, const QString& id, const QList<Item>& items)
{
	QList<Item> good;
	QStringList problems;
	for (const auto& item : items)
	{
		const auto status = item.setting.value(QStringLiteral("status")).toString();
		if (status == QStringLiteral("ok"))
		{
			good.append(item);
		}
		else
		{
			problems.append(QStringLiteral("%1: %2 — %3").arg(item.computer, stateText(status),
															   item.setting.value(QStringLiteral("message")).toString()));
		}
	}

	const auto setting = good.isEmpty() ? items.first().setting : good.first().setting;
	const auto type = setting.value(QStringLiteral("type")).toString();
	const auto title = setting.value(QStringLiteral("title")).toString();

	// какие значения на каких компьютерах
	QStringList values;
	QHash<QString, QStringList> where;
	for (const auto& item : std::as_const(good))
	{
		const auto text = shown(item.setting);
		if (where.contains(text) == false)
		{
			values.append(text);
		}
		where[text].append(item.computer);
	}
	const auto mixed = values.size() > 1;

	auto row = new QHBoxLayout;
	row->setSpacing(12);
	auto texts = new QVBoxLayout;
	texts->setSpacing(1);
	texts->addWidget(label(title));
	auto note = label({}, "muted");
	note->setObjectName(id + QStringLiteral(".note"));

	QStringList notes;
	if (type == QStringLiteral("info"))
	{
		if (values.size() == 1)
		{
			notes.append(values.first());
		}
		else
		{
			for (const auto& value : std::as_const(values))
			{
				notes.append(where.value(value).join(QStringLiteral(", ")) + QStringLiteral(": ") + value);
			}
		}
	}
	else if (mixed)
	{
		QStringList parts;
		for (const auto& value : std::as_const(values))
		{
			parts.append(value + QStringLiteral(" — ") + where.value(value).join(QStringLiteral(", ")));
		}
		notes.append(QStringLiteral("Разные значения: ") + parts.join(QStringLiteral("; ")));
	}
	notes.append(problems);
	if (setting.value(QStringLiteral("reboot")).toBool())
	{
		notes.append(QStringLiteral("Вступит в силу после перезагрузки"));
	}
	const auto base = notes.join(QLatin1Char('\n'));
	note->setProperty("base", base);

	const auto change = m_changes.constFind(id);
	const auto changed = change != m_changes.constEnd();
	note->setText(changed ? (base.isEmpty() ? QString() : base + QLatin1Char('\n')) +
								QStringLiteral("● будет: ") + change->shown : base);
	texts->addWidget(note);
	note->setVisible(note->text().isEmpty() == false);
	row->addLayout(texts, 1);

	const auto value = changed ? change->value : mixed || good.isEmpty() ? QJsonValue() : setting.value(QStringLiteral("value"));
	QWidget* editor = nullptr;

	if (type == QStringLiteral("bool"))
	{
		auto toggle = new Switch;
		toggle->setChecked(value.toBool());
		toggle->setMixed(changed == false && mixed);
		connect(toggle, &QAbstractButton::clicked, this, [this, id, setting, note, mixed](bool on) {
			setChange(id, setting, on, on ? QStringLiteral("включено") : QStringLiteral("выключено"), note,
					  mixed == false && setting.value(QStringLiteral("value")).toBool() == on);
		});
		editor = toggle;
	}
	else if (type == QStringLiteral("choice"))
	{
		auto combo = new MapTheme::ComboBox;
		combo->setFixedWidth(280);
		if (changed == false && mixed)
		{
			combo->addItem(QStringLiteral("Разные значения"));
		}
		for (const auto& item : std::as_const(good))
		{
			const auto options = item.setting.value(QStringLiteral("options")).toArray();
			for (const auto& option : options)
			{
				const auto object = option.toObject();
				const auto key = object.value(QStringLiteral("value")).toString();
				if (combo->findData(key) < 0)
				{
					combo->addItem(object.value(QStringLiteral("label")).toString(), key);
				}
			}
		}
		if (changed || mixed == false)
		{
			combo->setCurrentIndex(combo->findData(value.toString()));
		}
		connect(combo, &QComboBox::activated, this, [this, combo, id, setting, note, mixed](int index) {
			const auto key = combo->itemData(index);
			setChange(id, setting, key.toString(), combo->itemText(index), note,
					  key.isValid() == false || (mixed == false && setting.value(QStringLiteral("value")).toString() == key.toString()));
		});
		editor = combo;
	}
	else if (type == QStringLiteral("number") || type == QStringLiteral("text"))
	{
		auto holder = new QWidget;
		auto line = new QHBoxLayout(holder);
		line->setContentsMargins(0, 0, 0, 0);
		auto edit = new QLineEdit;
		const auto number = type == QStringLiteral("number");
		edit->setObjectName(id + QStringLiteral(".edit"));
		edit->setFixedWidth(number ? 90 : 240);
		edit->setText(value.isDouble() ? plain(value) : value.toString());
		edit->setPlaceholderText(mixed ? QStringLiteral("разные") : QString());
		if (number)
		{
			edit->setValidator(new QIntValidator(setting.value(QStringLiteral("min")).toInt(),
												 setting.value(QStringLiteral("max")).toInt(), edit));
		}
		line->addWidget(edit);
		if (number)
		{
			line->addWidget(label(unit(setting), "muted"));
			edit->setToolTip(setting.value(QStringLiteral("unit")).toString());
		}
		// «никогда» — это 0: отдельный выбор, чтобы не угадывать число
		QCheckBox* never = nullptr;
		if (number && hasNever(setting))
		{
			never = new MapTheme::CheckBox;
			never->setObjectName(id + QStringLiteral(".never"));
			never->setText(QStringLiteral("Никогда"));
			never->setChecked(mixed == false && value.isDouble() && value.toInt() == 0);
			line->addWidget(never);
			connect(never, &QCheckBox::clicked, this, [this, id, setting, note, mixed, edit](bool on) {
				edit->setText(on ? QStringLiteral("0") : QString());
				if (on)
				{
					setChange(id, setting, 0, QStringLiteral("никогда"), note,
							  mixed == false && setting.value(QStringLiteral("value")).toInt() == 0);
				}
				else
				{
					setChange(id, setting, 0, QString(), note, true);
					edit->setFocus();
				}
			});
		}
		connect(edit, &QLineEdit::textEdited, this, [this, id, setting, note, mixed, number, never](const QString& text) {
			const auto original = setting.value(QStringLiteral("value"));
			if (number)
			{
				bool ok = false;
				const auto result = text.toInt(&ok);
				const auto valid = ok && result >= setting.value(QStringLiteral("min")).toInt() &&
								   result <= setting.value(QStringLiteral("max")).toInt();
				if (never)
				{
					never->setChecked(valid && result == 0);
				}
				setChange(id, setting, result, numberText(setting, text, result, ok),
						  note, valid == false || (mixed == false && original.toInt() == result));
			}
			else
			{
				setChange(id, setting, text, text.isEmpty() ? QStringLiteral("не задано") : text, note,
						  mixed ? text.isEmpty() : original.toString() == text);
			}
		});
		editor = holder;
	}
	else if (type == QStringLiteral("color"))
	{
		const auto color = value.toString();
		auto pick = button(color.isEmpty() ? QStringLiteral("Выбрать…") : color);
		if (color.isEmpty() == false)
		{
			QPixmap swatch(18, 18);
			swatch.fill(QColor(color));
			pick->setIcon(swatch);
		}
		connect(pick, &QPushButton::clicked, this, [this, id, setting, note, color, mixed]() {
			const auto selected = QColorDialog::getColor(color.isEmpty() ? QColor(Qt::black) : QColor(color), this);
			if (selected.isValid())
			{
				const auto name = selected.name().toUpper();
				setChange(id, setting, name, name, note,
						  mixed == false && setting.value(QStringLiteral("value")).toString() == name);
				scheduleRender();
			}
		});
		editor = pick;
	}
	else if (type == QStringLiteral("image"))
	{
		auto holder = new QWidget;
		auto line = new QHBoxLayout(holder);
		line->setContentsMargins(0, 0, 0, 0);
		if (changed && m_previews.contains(id))
		{
			auto preview = new QLabel;
			preview->setPixmap(QPixmap::fromImage(QImage::fromData(m_previews.value(id), "JPEG"))
								   .scaled(160, 90, Qt::KeepAspectRatio, Qt::SmoothTransformation));
			line->addWidget(preview);
		}
		else if (mixed == false && good.isEmpty() == false)
		{
			line->addWidget(label(QFileInfo(setting.value(QStringLiteral("value")).toString()).fileName(), "muted"));
		}
		auto pick = button(QStringLiteral("Выбрать картинку…"));
		pick->setObjectName(id + QStringLiteral(".pick"));
		line->addWidget(pick);
		auto clear = button(QStringLiteral("Убрать"), "link");
		line->addWidget(clear);
		connect(pick, &QPushButton::clicked, this, [this, id, setting, note]() {
			const auto path = QFileDialog::getOpenFileName(this, QStringLiteral("Картинка"), {},
														   QStringLiteral("Картинки (*.jpg *.jpeg *.png *.bmp *.webp)"));
			if (path.isEmpty())
			{
				return;
			}
			QImageReader reader(path);
			reader.setAutoTransform(true);
			auto image = reader.read();
			if (image.isNull())
			{
				QMessageBox::warning(this, windowTitle(), QStringLiteral("Не удалось открыть картинку: %1").arg(reader.errorString()));
				return;
			}
			// на ученический ПК уходит JPEG не больше 4K
			if (image.width() > 3840 || image.height() > 2160)
			{
				image = image.scaled(3840, 2160, Qt::KeepAspectRatio, Qt::SmoothTransformation);
			}
			QByteArray data;
			QBuffer buffer(&data);
			buffer.open(QIODevice::WriteOnly);
			image.convertToFormat(QImage::Format_RGB32).save(&buffer, "JPEG", 90);
			m_previews.insert(id, data);
			setChange(id, setting, QString::fromLatin1(data.toBase64()), QFileInfo(path).fileName(), note, false);
			scheduleRender();
		});
		connect(clear, &QPushButton::clicked, this, [this, id, setting, note]() {
			m_previews.remove(id);
			setChange(id, setting, QString(), QStringLiteral("без картинки"), note, false);
			scheduleRender();
		});
		editor = holder;
	}
	else if (type == QStringLiteral("action"))
	{
		auto run = button(QStringLiteral("Выполнить…"));
		run->setObjectName(id + QStringLiteral(".run"));
		connect(run, &QPushButton::clicked, this, [this, id, setting]() { runAction(id, setting); });
		editor = run;
	}

	if (editor)
	{
		if (editor->objectName().isEmpty())
		{
			editor->setObjectName(id);
		}
		editor->setEnabled(good.isEmpty() == false && (type != QStringLiteral("action") || m_isAdministrator));
		row->addWidget(editor, 0, Qt::AlignVCenter);
	}
	layout->addLayout(row);
}



void RemoteSettingsDialog::setChange(const QString& id, const QJsonObject& setting, const QJsonValue& value,
									 const QString& text, QLabel* note, bool same)
{
	if (same)
	{
		m_changes.remove(id);
	}
	else
	{
		m_changes.insert(id, {value, setting.value(QStringLiteral("title")).toString(), text,
							  setting.value(QStringLiteral("user")).toBool(), category()});
	}
	const auto base = note->property("base").toString();
	note->setText(same ? base : (base.isEmpty() ? QString() : base + QLatin1Char('\n')) + QStringLiteral("● будет: ") + text);
	note->setVisible(note->text().isEmpty() == false);
	updateFooter();
}



void RemoteSettingsDialog::renderTables(QVBoxLayout* page)
{
	const auto answers = m_answers.value(category());

	struct Row {
		QStringList cells;
		QStringList computers;
		QStringList hosts;
		QStringList details;
		bool differs = false;
	};
	struct Table {
		QString id;
		QString title;
		QStringList columns;
		QStringList actions;
		QList<Row> rows;
		QHash<QString, int> index;
		QStringList problems;
		int answered = 0;
	};
	QList<Table> tables;

	for (const auto& target : std::as_const(m_targets))
	{
		const auto host = target->computer().hostName();
		const auto list = answers.value(host).data.value(QStringLiteral("tables")).toArray();
		for (const auto& value : list)
		{
			const auto object = value.toObject();
			const auto id = object.value(QStringLiteral("id")).toString();
			auto found = std::find_if(tables.begin(), tables.end(), [&id](const Table& item) { return item.id == id; });
			if (found == tables.end())
			{
				Table item;
				item.id = id;
				item.title = object.value(QStringLiteral("title")).toString();
				const auto columns = object.value(QStringLiteral("columns")).toArray();
				for (const auto& column : columns)
				{
					item.columns.append(column.toString());
				}
				const auto actions = object.value(QStringLiteral("actions")).toArray();
				for (const auto& action : actions)
				{
					item.actions.append(action.toString());
				}
				tables.append(item);
				found = tables.end() - 1;
			}
			if (object.value(QStringLiteral("status")).toString() != QStringLiteral("ok"))
			{
				found->problems.append(target->computerName() + QStringLiteral(": ") +
									   object.value(QStringLiteral("message")).toString());
				continue;
			}
			++found->answered;
			const auto rows = object.value(QStringLiteral("rows")).toArray();
			for (const auto& item : rows)
			{
				const auto row = item.toObject();
				const auto key = row.value(QStringLiteral("key")).toString();
				QStringList cells;
				const auto values = row.value(QStringLiteral("cells")).toArray();
				for (const auto& cell : values)
				{
					cells.append(cell.toString());
				}
				// строки разных компьютеров сводятся по первой колонке: ключи (GUID программ) различаются
				const auto merge = cells.value(0);
				auto position = found->index.value(merge, -1);
				if (position < 0 || found->rows.at(position).computers.contains(target->computerName()))
				{
					position = int(found->rows.size());
					found->rows.append({cells, {}, {}, {}, false});
					found->index.insert(merge, position);
				}
				auto& merged = found->rows[position];
				merged.differs = merged.differs || merged.cells != cells;
				merged.computers.append(target->computerName());
				merged.hosts.append(host + QLatin1Char('\n') + key);
				merged.details.append(target->computerName() + QStringLiteral(": ") + cells.mid(1).join(QStringLiteral(" · ")));
			}
		}
	}

	const auto needle = m_search->text().trimmed();
	if (answered(category()) == false)
	{
		const auto known = catalog().value(QStringLiteral("tables")).toArray();
		for (const auto& value : known)
		{
			const auto object = value.toObject();
			const auto id = object.value(QStringLiteral("id")).toString();
			const auto title = object.value(QStringLiteral("title")).toString();
			if (object.value(QStringLiteral("category")).toString() == category() &&
				(needle.isEmpty() || title.contains(needle, Qt::CaseInsensitive)) &&
				std::none_of(tables.cbegin(), tables.cend(), [&id](const Table& item) { return item.id == id; }))
			{
				card(page, title)->addWidget(label(waiting(category()), "muted"));
			}
		}
	}
	for (const auto& data : std::as_const(tables))
	{
		auto layout = card(page, data.title);
		if (data.problems.isEmpty() == false)
		{
			layout->addWidget(label(data.problems.join(QLatin1Char('\n')), "error"));
		}

		QList<int> visible;
		for (int i = 0; i < data.rows.size(); ++i)
		{
			if (needle.isEmpty() || data.title.contains(needle, Qt::CaseInsensitive) ||
				data.rows.at(i).cells.join(QLatin1Char(' ')).contains(needle, Qt::CaseInsensitive))
			{
				visible.append(i);
			}
		}

		auto columns = data.columns;
		const auto many = m_targets.size() > 1;
		if (many)
		{
			columns.append(QStringLiteral("Компьютеры"));
		}
		auto view = table(columns, int(visible.size()));
		view->setObjectName(data.id);
		for (int r = 0; r < visible.size(); ++r)
		{
			const auto& row = data.rows.at(visible.at(r));
			const auto tip = row.differs ? row.details.join(QLatin1Char('\n')) : QString();
			for (int c = 0; c < data.columns.size(); ++c)
			{
				setCell(view, r, c, c > 0 && row.differs ? QStringLiteral("разные") : row.cells.value(c), tip);
			}
			if (many)
			{
				const auto all = row.computers.size() >= data.answered;
				setCell(view, r, int(data.columns.size()),
						all ? QStringLiteral("все (%1)").arg(row.computers.size()) : row.computers.join(QStringLiteral(", ")),
						row.computers.join(QStringLiteral(", ")));
			}
			view->item(r, 0)->setData(Qt::UserRole, row.hosts);
		}
		fitColumns(view, 340);
		layout->addWidget(view);

		if (data.actions.isEmpty() == false && m_isAdministrator)
		{
			auto actions = new QHBoxLayout;
			actions->addWidget(label(QStringLiteral("Для выбранных строк:"), "muted"));
			for (const auto& action : data.actions)
			{
				auto item = button(action);
				item->setObjectName(data.id + QLatin1Char('.') + action);
				connect(item, &QPushButton::clicked, this, [this, view, action, id = data.id, title = data.title]() {
					QHash<QString, QJsonArray> changes;
					QStringList names;
					const auto selected = view->selectionModel()->selectedRows();
					for (const auto& index : selected)
					{
						const auto row = view->item(index.row(), 0);
						names.append(row->text());
						const auto entries = row->data(Qt::UserRole).toStringList();
						for (const auto& entry : entries)
						{
							const auto parts = entry.split(QLatin1Char('\n'));
							changes[parts.first()].append(QJsonObject{
								{QStringLiteral("id"), id}, {QStringLiteral("key"), parts.last()},
								{QStringLiteral("value"), action},
								{QStringLiteral("title"), QStringLiteral("%1: %2 — %3").arg(title, action, row->text())}});
						}
					}
					if (changes.isEmpty())
					{
						QMessageBox::information(this, windowTitle(), QStringLiteral("Сначала выделите строки в таблице."));
						return;
					}
					send(changes, m_scope->currentData().toString(),
						 QStringLiteral("«%1» для: %2?").arg(action, names.join(QStringLiteral(", "))), true);
				});
				actions->addWidget(item);
			}
			if (data.id == QStringLiteral("startup"))
			{
				// всё, кроме выбранного (и Veyon с защитой Windows), выключается: лишние окна при входе пропадают
				auto keep = button(QStringLiteral("Оставить только выбранные"));
				keep->setObjectName(QStringLiteral("startup.keepOnly"));
				connect(keep, &QPushButton::clicked, this, [this, view, id = data.id]() {
					static const QRegularExpression protectedName(QStringLiteral("veyon|securityhealth|defender|windows security"),
																  QRegularExpression::CaseInsensitiveOption);
					QSet<int> chosen;
					const auto selected = view->selectionModel()->selectedRows();
					for (const auto& index : selected)
					{
						chosen.insert(index.row());
					}
					if (chosen.isEmpty())
					{
						QMessageBox::information(this, windowTitle(),
												 QStringLiteral("Выделите в таблице то, что должно запускаться вместе с Windows. "
																"Всё остальное будет выключено (включить обратно можно кнопкой «Включить»)."));
						return;
					}
					QHash<QString, QJsonArray> changes;
					QStringList kept;
					int switchedOff = 0;
					for (int r = 0; r < view->rowCount(); ++r)
					{
						const auto row = view->item(r, 0);
						const auto keepIt = chosen.contains(r);
						if (protectedName.match(row->text()).hasMatch())
						{
							continue;
						}
						if (keepIt)
						{
							kept.append(row->text());
						}
						else
						{
							++switchedOff;
						}
						const auto entries = row->data(Qt::UserRole).toStringList();
						for (const auto& entry : entries)
						{
							const auto parts = entry.split(QLatin1Char('\n'));
							changes[parts.first()].append(QJsonObject{
								{QStringLiteral("id"), id}, {QStringLiteral("key"), parts.last()},
								{QStringLiteral("value"), keepIt ? QStringLiteral("Включить") : QStringLiteral("Выключить")},
								{QStringLiteral("title"), QStringLiteral("Автозагрузка: %1 — %2")
															  .arg(keepIt ? QStringLiteral("оставить") : QStringLiteral("выключить"), row->text())}});
						}
					}
					if (switchedOff == 0)
					{
						QMessageBox::information(this, windowTitle(), QStringLiteral("Лишнего в автозагрузке нет."));
						return;
					}
					send(changes, m_scope->currentData().toString(),
						 QStringLiteral("В автозагрузке останется только: %1.\nВыключить остальное (%2)? Veyon и защита Windows не трогаются.")
							 .arg(kept.join(QStringLiteral(", ")), QString::number(switchedOff)),
						 true);
				});
				actions->addWidget(keep);
			}
			actions->addStretch();
			layout->addLayout(actions);
		}
	}
}



void RemoteSettingsDialog::renderHome(QVBoxLayout* page)
{
	const auto answers = m_answers.value(QStringLiteral("home"));
	const QStringList ids{QStringLiteral("home.os"), QStringLiteral("home.user"), QStringLiteral("home.uptime"),
						  QStringLiteral("home.disk"), QStringLiteral("home.scheme"), QStringLiteral("home.reboot")};
	const QStringList columns{QStringLiteral("Компьютер"), SavedSet, QStringLiteral("Windows"), QStringLiteral("Пользователь"),
							  QStringLiteral("Без перезагрузки"), QStringLiteral("Свободно"), QStringLiteral("Схема питания"),
							  QStringLiteral("Нужна перезагрузка")};
	const auto saved = RemoteSettingsManager::readProfile(SavedSet).value(QStringLiteral("settings")).toArray();

	renderSavedSet(page);
	renderTiles(page);

	auto layout = card(page, QStringLiteral("Состояние компьютеров"));
	auto view = table(columns, int(m_targets.size()));
	view->setObjectName(QStringLiteral("homeTable"));
	for (int row = 0; row < m_targets.size(); ++row)
	{
		const auto& target = m_targets.at(row);
		const auto answer = answers.value(target->computer().hostName());
		setCell(view, row, 0, target->computerName(), target->computer().hostName());
		const auto match = compare(target->computer().hostName(), saved);
		setCell(view, row, 1, saved.isEmpty()			 ? QStringLiteral("—")
							  : match.pending			 ? QStringLiteral("…")
							  : match.error.isEmpty() == false ? match.error
							  : match.differences.isEmpty()	 ? QStringLiteral("настроен")
														 : QStringLiteral("отличается: %1").arg(match.differences.size()));
		const auto settings = answer.data.value(QStringLiteral("settings")).toArray();
		for (int column = 0; column < ids.size(); ++column)
		{
			QString text = answer.pending ? QStringLiteral("…") : answer.error;
			for (const auto& value : settings)
			{
				const auto setting = value.toObject();
				if (setting.value(QStringLiteral("id")).toString() == ids.at(column))
				{
					text = setting.value(QStringLiteral("status")).toString() == QStringLiteral("ok")
							   ? plain(setting.value(QStringLiteral("value")))
							   : stateText(setting.value(QStringLiteral("status")).toString());
				}
			}
			setCell(view, row, column + 2, text);
		}
	}
	fitColumns(view, 300);
	layout->addWidget(view);

	const auto& history = m_manager.history();
	if (history.isEmpty() == false)
	{
		auto recent = card(page, QStringLiteral("Последние изменения"));
		for (int i = int(history.size()) - 1; i >= std::max(0, int(history.size()) - 5); --i)
		{
			const auto entry = history.at(i).toObject();
			recent->addWidget(label(QStringLiteral("%1 · %2 · %3 — %4")
										.arg(entry.value(QStringLiteral("time")).toString().replace(QLatin1Char('T'), QLatin1Char(' ')),
											 entry.value(QStringLiteral("name")).toString(),
											 entry.value(QStringLiteral("title")).toString(),
											 entry.value(QStringLiteral("ok")).toBool() ? QStringLiteral("готово") :
																						  entry.value(QStringLiteral("message")).toString()),
									"muted"));
		}
	}
}



void RemoteSettingsDialog::renderSavedSet(QVBoxLayout* page)
{
	const auto saved = RemoteSettingsManager::readProfile(SavedSet).value(QStringLiteral("settings")).toArray();
	auto layout = card(page, saved.isEmpty() ? SavedSet : QStringLiteral("%1 — настроек: %2").arg(SavedSet).arg(saved.size()));
	if (saved.isEmpty())
	{
		layout->addWidget(label(QStringLiteral("Пока пусто. Откройте раздел, выберите настройки и нажмите «Применить»: они "
											   "запомнятся здесь, и новый компьютер получит их одной кнопкой."), "muted"));
		return;
	}

	for (const auto& value : saved)
	{
		const auto setting = value.toObject();
		auto line = new QHBoxLayout;
		line->addWidget(label(QStringLiteral("%1: %2").arg(setting.value(QStringLiteral("title")).toString(),
														   setting.value(QStringLiteral("shown")).toString())), 1);
		auto remove = button(QStringLiteral("Убрать"), "link");
		connect(remove, &QPushButton::clicked, this, [this, id = setting.value(QStringLiteral("id")).toString()]() {
			forget({id});
			scheduleRender();
		});
		line->addWidget(remove);
		layout->addLayout(line);
	}

	auto actions = new QHBoxLayout;
	auto apply = button(QStringLiteral("Применить набор к выбранным ПК (%1)").arg(m_targets.size()), "primary");
	apply->setObjectName(QStringLiteral("setApply"));
	apply->setEnabled(m_isAdministrator);
	connect(apply, &QPushButton::clicked, this, &RemoteSettingsDialog::applySet);
	auto clear = button(QStringLiteral("Очистить набор"), "link");
	clear->setObjectName(QStringLiteral("setClear"));
	connect(clear, &QPushButton::clicked, this, [this]() {
		if (MapTheme::confirmDestructive(this, windowTitle(), QStringLiteral("Очистить «%1»? Настройки на компьютерах не изменятся.").arg(SavedSet),
										 QStringLiteral("Очистить")))
		{
			RemoteSettingsManager::removeProfile(SavedSet);
			scheduleRender();
		}
	});
	actions->addWidget(apply);
	actions->addStretch();
	actions->addWidget(clear);
	layout->addLayout(actions);
}



void RemoteSettingsDialog::renderTiles(QVBoxLayout* page)
{
	static const QHash<QString, QString> About{
		{QStringLiteral("personalization"), QStringLiteral("Обои, тема, заставка")},
		{QStringLiteral("power"), QStringLiteral("Сон, монитор, схема")},
		{QStringLiteral("system"), QStringLiteral("Имя, время, о компьютере")},
		{QStringLiteral("programs"), QStringLiteral("Удаление, автозагрузка")},
		{QStringLiteral("network"), QStringLiteral("Адаптеры, прокси")},
		{QStringLiteral("accounts"), QStringLiteral("Пользователи и группы")},
		{QStringLiteral("devices"), QStringLiteral("Принтеры, USB, мониторы")},
		{QStringLiteral("security"), QStringLiteral("Брандмауэр, защита")},
		{QStringLiteral("updates"), QStringLiteral("Обновления и перезагрузка")},
		{QStringLiteral("restrictions"), QStringLiteral("Что запрещено ученикам")},
		{QStringLiteral("storage"), QStringLiteral("Диски и очистка")},
		{QStringLiteral("services"), QStringLiteral("Службы Windows")},
		{QStringLiteral("profiles"), QStringLiteral("Наборы для разных кабинетов")}};

	auto layout = card(page, QStringLiteral("Что настроить"));
	auto grid = new QGridLayout;
	grid->setSpacing(8);
	int index = 0;
	for (const auto& item : Categories)
	{
		const auto id = QString::fromUtf8(item.id);
		if (About.contains(id) == false)
		{
			continue;
		}
		auto tile = button(QString::fromUtf8(item.title) + QLatin1Char('\n') + About.value(id));
		tile->setObjectName(QStringLiteral("tile_") + id);
		tile->setProperty("tile", true);
		tile->setIcon(MapTheme::icon(item.icon));
		tile->setIconSize({26, 26});
		tile->setMinimumHeight(58);
		tile->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
		connect(tile, &QPushButton::clicked, this, [this, id]() { showCategory(id); });
		grid->addWidget(tile, index / 3, index % 3);
		++index;
	}
	layout->addLayout(grid);
}



RemoteSettingsDialog::Match RemoteSettingsDialog::compare(const QString& host, const QJsonArray& settings) const
{
	Match match;
	QStringList categories;
	for (const auto& value : settings)
	{
		const auto id = value.toObject().value(QStringLiteral("category")).toString();
		if (id.isEmpty() == false && categories.contains(id) == false)
		{
			categories.append(id);
		}
	}
	// в старых профилях раздел не записан
	if (categories.isEmpty())
	{
		categories = ProfileCategories;
	}

	QHash<QString, QJsonObject> actual;
	for (const auto& id : std::as_const(categories))
	{
		const auto answers = m_answers.value(id);
		if (answers.contains(host) == false || answers.value(host).pending)
		{
			match.pending = true;
			continue;
		}
		const auto answer = answers.value(host);
		match.error = answer.error.isEmpty() ? match.error : answer.error;
		const auto list = answer.data.value(QStringLiteral("settings")).toArray();
		for (const auto& value : list)
		{
			actual.insert(value.toObject().value(QStringLiteral("id")).toString(), value.toObject());
		}
	}
	if (match.pending || match.error.isEmpty() == false)
	{
		return match;
	}

	for (const auto& value : settings)
	{
		const auto expected = value.toObject();
		const auto id = expected.value(QStringLiteral("id")).toString();
		// картинку по содержимому не сравнить: на компьютере хранится только путь
		if (actual.contains(id) == false || expected.value(QStringLiteral("value")).toString().size() > 300)
		{
			continue;
		}
		const auto setting = actual.value(id);
		const auto good = setting.value(QStringLiteral("status")).toString() == QStringLiteral("ok");
		if (good && plain(setting.value(QStringLiteral("value")))
							.compare(plain(expected.value(QStringLiteral("value"))), Qt::CaseInsensitive) == 0)
		{
			++match.matched;
			continue;
		}
		match.differences.append({expected.value(QStringLiteral("title")).toString(),
								  expected.value(QStringLiteral("shown")).toString(),
								  good ? shown(setting) : stateText(setting.value(QStringLiteral("status")).toString())});
	}
	return match;
}



void RemoteSettingsDialog::remember(const QMap<QString, Change>& changes)
{
	auto settings = RemoteSettingsManager::readProfile(SavedSet).value(QStringLiteral("settings")).toArray();
	for (auto it = changes.cbegin(); it != changes.cend(); ++it)
	{
		const QJsonObject entry{{QStringLiteral("id"), it.key()}, {QStringLiteral("value"), it->value},
								{QStringLiteral("title"), it->title}, {QStringLiteral("shown"), it->shown},
								{QStringLiteral("user"), it->user}, {QStringLiteral("category"), it->category}};
		auto index = 0;
		while (index < settings.size() && settings.at(index).toObject().value(QStringLiteral("id")).toString() != it.key())
		{
			++index;
		}
		if (index < settings.size())
		{
			settings.replace(index, entry);
		}
		else
		{
			settings.append(entry);
		}
	}
	RemoteSettingsManager::writeProfile(SavedSet, {{QStringLiteral("settings"), settings}});
}



void RemoteSettingsDialog::forget(const QStringList& ids)
{
	auto profile = RemoteSettingsManager::readProfile(SavedSet);
	const auto settings = profile.value(QStringLiteral("settings")).toArray();
	QJsonArray left;
	for (const auto& value : settings)
	{
		if (ids.contains(value.toObject().value(QStringLiteral("id")).toString()) == false)
		{
			left.append(value);
		}
	}
	if (left.size() == settings.size())
	{
		return;
	}
	if (left.isEmpty())
	{
		RemoteSettingsManager::removeProfile(SavedSet);
		return;
	}
	profile.insert(QStringLiteral("settings"), left);
	RemoteSettingsManager::writeProfile(SavedSet, profile);
}



void RemoteSettingsDialog::applySet()
{
	const auto saved = RemoteSettingsManager::readProfile(SavedSet).value(QStringLiteral("settings")).toArray();
	QList<QJsonObject> settings;
	for (const auto& value : saved)
	{
		settings.append(value.toObject());
	}
	// сначала схема питания: таймауты пишутся уже в неё
	std::stable_sort(settings.begin(), settings.end(), [](const QJsonObject& a, const QJsonObject& b) {
		return PowerFirst.contains(a.value(QStringLiteral("id")).toString()) &&
			   PowerFirst.contains(b.value(QStringLiteral("id")).toString()) == false;
	});

	QJsonArray list;
	QStringList lines;
	bool user = false;
	for (const auto& setting : std::as_const(settings))
	{
		list.append(QJsonObject{{QStringLiteral("id"), setting.value(QStringLiteral("id"))},
								{QStringLiteral("value"), setting.value(QStringLiteral("value"))},
								{QStringLiteral("title"), setting.value(QStringLiteral("title"))}});
		lines.append(QStringLiteral("• %1: %2").arg(setting.value(QStringLiteral("title")).toString(),
													setting.value(QStringLiteral("shown")).toString()));
		user = user || setting.value(QStringLiteral("user")).toBool();
	}
	if (lines.size() > 12)
	{
		const auto more = lines.size() - 12;
		lines = lines.mid(0, 12);
		lines.append(QStringLiteral("…и ещё %1").arg(more));
	}

	QHash<QString, QJsonArray> changes;
	for (const auto& item : std::as_const(m_targets))
	{
		changes.insert(item->computer().hostName(), list);
	}

	auto question = QStringLiteral("Применить «%1»?\n\n").arg(SavedSet) + lines.join(QLatin1Char('\n'));
	// новому компьютеру набор нужен целиком, а не только тому, кто сейчас вошёл
	if (user)
	{
		question += QStringLiteral("\n\nЛичные настройки: все пользователи и новые");
	}
	send(changes, QStringLiteral("all"), question, false);
}



void RemoteSettingsDialog::chooseTargets()
{
	QDialog dialog(this);
	dialog.setObjectName(QStringLiteral("panelChooser"));
	dialog.setWindowTitle(QStringLiteral("Компьютеры для панели управления"));
	dialog.resize(440, 560);
	auto layout = new QVBoxLayout(&dialog);

	auto tree = new QTreeWidget;
	tree->setObjectName(QStringLiteral("panelChooserTree"));
	tree->setHeaderHidden(true);
	QHash<QString, QTreeWidgetItem*> rooms;
	const auto& all = m_master.allComputerControlInterfaces();
	for (int i = 0; i < all.size(); ++i)
	{
		const auto& item = all.at(i);
		const auto room = item->computer().location().isEmpty() ? QStringLiteral("Без кабинета") : item->computer().location();
		auto& parent = rooms[room];
		if (parent == nullptr)
		{
			parent = new QTreeWidgetItem(tree, {room});
			parent->setFlags(parent->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsAutoTristate);
			parent->setCheckState(0, Qt::Unchecked);
			parent->setExpanded(true);
		}
		auto child = new QTreeWidgetItem(parent, {item->computerName() +
												  (RemoteSettingsManager::isOnline(item) ? QString() : QStringLiteral(" — недоступен"))});
		child->setData(0, Qt::UserRole, i);
		child->setFlags(child->flags() | Qt::ItemIsUserCheckable);
		child->setCheckState(0, m_targets.contains(item) ? Qt::Checked : Qt::Unchecked);
	}
	layout->addWidget(label(QStringLiteral("Отметьте компьютеры или целый кабинет."), "muted"));
	layout->addWidget(tree, 1);

	const auto checked = [tree, &all]() {
		ComputerControlInterfaceList list;
		for (int room = 0; room < tree->topLevelItemCount(); ++room)
		{
			const auto parent = tree->topLevelItem(room);
			for (int i = 0; i < parent->childCount(); ++i)
			{
				if (parent->child(i)->checkState(0) == Qt::Checked)
				{
					list.append(all.at(parent->child(i)->data(0, Qt::UserRole).toInt()));
				}
			}
		}
		return list;
	};

	auto buttons = new QHBoxLayout;
	auto wake = button(QStringLiteral("Разбудить выключенные"), "link");
	auto cancel = button(QStringLiteral("Отмена"));
	auto accept = button(QStringLiteral("Выбрать"), "primary");
	accept->setObjectName(QStringLiteral("panelChooserAccept"));
	buttons->addWidget(wake);
	buttons->addStretch();
	buttons->addWidget(cancel);
	buttons->addWidget(accept);
	layout->addLayout(buttons);

	connect(wake, &QPushButton::clicked, &dialog, [this, &dialog, checked]() {
		ComputerControlInterfaceList offline;
		for (const auto& item : checked())
		{
			if (RemoteSettingsManager::isOnline(item) == false)
			{
				offline.append(item);
			}
		}
		// функция «Включить» из состава Veyon
		const auto& powerOn = VeyonCore::featureManager().feature(Feature::Uid{QStringLiteral("f483c659-b5e7-4dbc-bd91-2c9403e70ebd")});
		if (offline.isEmpty())
		{
			QMessageBox::information(&dialog, dialog.windowTitle(), QStringLiteral("Выключенных среди отмеченных нет."));
		}
		else if (powerOn.isValid())
		{
			VeyonCore::featureManager().startFeature(m_master, powerOn, offline);
			QMessageBox::information(&dialog, dialog.windowTitle(),
									 QStringLiteral("Сигнал включения отправлен: %1 ПК.").arg(offline.size()));
		}
	});
	connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
	connect(accept, &QPushButton::clicked, &dialog, &QDialog::accept);

	if (dialog.exec() == QDialog::Accepted)
	{
		setTargets(checked());
	}
}



void RemoteSettingsDialog::renderPassword(QVBoxLayout* page)
{
	auto layout = card(page, QStringLiteral("Пароль учётной записи"));
	auto hint = label(QStringLiteral("Задать новый пароль, даже если ученик его сменил. Старый знать не нужно."), "muted");
	hint->setWordWrap(true);
	layout->addWidget(hint);
	auto line = new QHBoxLayout;
	auto open = button(QStringLiteral("Сменить пароль на выбранных ПК (%1)…").arg(m_targets.size()), "primary");
	open->setObjectName(QStringLiteral("passwordOpen"));
	connect(open, &QPushButton::clicked, this, &RemoteSettingsDialog::changePassword);
	line->addWidget(open);
	line->addStretch();
	layout->addLayout(line);
}



void RemoteSettingsDialog::changePassword()
{
	if (mayChange() == false || m_targets.isEmpty())
	{
		return;
	}

	// имена учётных записей из ответов компьютеров, администраторы первыми
	QStringList admins;
	QStringList others;
	const auto answers = m_answers.value(QStringLiteral("accounts"));
	for (const auto& answer : answers)
	{
		const auto tables = answer.data.value(QStringLiteral("tables")).toArray();
		for (const auto& value : tables)
		{
			const auto object = value.toObject();
			if (object.value(QStringLiteral("id")).toString() != QStringLiteral("users"))
			{
				continue;
			}
			const auto rows = object.value(QStringLiteral("rows")).toArray();
			for (const auto& row : rows)
			{
				const auto cells = row.toObject().value(QStringLiteral("cells")).toArray();
				const auto name = cells.at(0).toString();
				auto& list = cells.at(2).toString().isEmpty() || cells.at(1).toString() != QStringLiteral("включена") ? others : admins;
				if (admins.contains(name, Qt::CaseInsensitive) == false && others.contains(name, Qt::CaseInsensitive) == false)
				{
					list.append(name);
				}
			}
		}
	}

	QDialog box(this);
	box.setObjectName(QStringLiteral("passwordDialog"));
	box.setWindowTitle(QStringLiteral("Смена пароля"));
	box.setFixedWidth(500);
	auto layout = new QVBoxLayout(&box);
	layout->setSpacing(8);

	layout->addWidget(label(QStringLiteral("Учётная запись")));
	auto account = new QComboBox;
	account->setObjectName(QStringLiteral("passwordAccount"));
	account->setEditable(true);
	account->addItems(admins + others);
	if (account->count() == 0)
	{
		account->setEditText(AdminCredential::userName());
	}
	layout->addWidget(account);

	const auto field = [&](const QString& title, const char* name) {
		layout->addWidget(label(title));
		auto edit = new QLineEdit;
		edit->setObjectName(QString::fromLatin1(name));
		edit->setEchoMode(QLineEdit::Password);
		edit->setMaxLength(64);
		layout->addWidget(edit);
		return edit;
	};
	auto first = field(QStringLiteral("Новый пароль"), "passwordNew");
	auto second = field(QStringLiteral("Ещё раз"), "passwordRepeat");

	auto show = new MapTheme::CheckBox;
	show->setText(QStringLiteral("Показать пароль"));
	connect(show, &QCheckBox::toggled, &box, [first, second](bool on) {
		first->setEchoMode(on ? QLineEdit::Normal : QLineEdit::Password);
		second->setEchoMode(on ? QLineEdit::Normal : QLineEdit::Password);
	});
	layout->addWidget(show);

	const auto common = AdminCredential::password();
	if (common.isEmpty() == false)
	{
		auto fill = button(QStringLiteral("Подставить общий пароль админа из «Настроек»"), "link");
		fill->setObjectName(QStringLiteral("passwordCommon"));
		fill->setAutoDefault(false);
		connect(fill, &QPushButton::clicked, &box, [first, second, common]() {
			first->setText(common);
			second->setText(common);
		});
		layout->addWidget(fill);
	}

	auto forbid = new MapTheme::CheckBox;
	forbid->setObjectName(QStringLiteral("passwordForbid"));
	forbid->setText(QStringLiteral("Запретить этой учётной записи самой менять пароль"));
	forbid->setChecked(true);
	layout->addWidget(forbid);

	QStringList names;
	for (const auto& item : std::as_const(m_targets))
	{
		names.append(item->computerName());
	}
	names.sort();
	auto note = label(QStringLiteral("Компьютеры (%1): %2\n\nВыключенные будут пропущены. У этой учётной записи пропадут "
									 "сохранённые в браузере пароли. Администратор всё равно может сменить пароль "
									 "через «Управление компьютером» — тогда задайте его здесь ещё раз.")
						  .arg(names.size())
						  .arg(names.join(QStringLiteral(", "))),
					  "muted");
	note->setWordWrap(true);
	layout->addWidget(note);
	// высоту переносимой подписи окно само не учитывает: без этого конец обрезается
	note->ensurePolished();
	const auto margins = layout->contentsMargins();
	note->setMinimumHeight(note->heightForWidth(box.width() - margins.left() - margins.right()));

	auto error = label({}, "error");
	error->setWordWrap(true);
	error->hide();
	layout->addWidget(error);

	auto actions = new QHBoxLayout;
	actions->addStretch();
	auto accept = button(QStringLiteral("Сменить пароль"), "destructive");
	accept->setObjectName(QStringLiteral("passwordApply"));
	auto cancel = button(QStringLiteral("Отмена"));
	actions->addWidget(accept);
	actions->addWidget(cancel);
	layout->addLayout(actions);
	connect(cancel, &QPushButton::clicked, &box, &QDialog::reject);
	connect(accept, &QPushButton::clicked, &box, [&box, account, first, second, error]() {
		const auto problem = account->currentText().trimmed().isEmpty() ? QStringLiteral("Укажите учётную запись.")
							 : first->text().isEmpty()					? QStringLiteral("Введите новый пароль.")
							 : first->text() != second->text()			? QStringLiteral("Пароли не совпадают.")
																		: QString();
		if (problem.isEmpty())
		{
			box.accept();
			return;
		}
		error->setText(problem);
		error->show();
	});

	if (box.exec() != QDialog::Accepted)
	{
		return;
	}

	const auto batch = QUuid::createUuid();
	for (const auto& item : std::as_const(m_targets))
	{
		m_manager.setPassword(item, account->currentText().trimmed(), first->text(), forbid->isChecked(), batch);
	}
	m_answers.clear();
	showCategory(QStringLiteral("history"));
	loadAll(false);
	scheduleRender();
}



bool RemoteSettingsDialog::mayChange()
{
	if (m_isAdministrator == false)
	{
		QMessageBox::warning(this, windowTitle(),
							 QStringLiteral("Изменять настройки может только администратор этого компьютера."));
		return false;
	}
	return true;
}



bool RemoteSettingsDialog::send(const QHash<QString, QJsonArray>& changes, const QString& scope,
								const QString& question, bool destructive)
{
	if (mayChange() == false || changes.isEmpty())
	{
		return false;
	}

	ComputerControlInterfaceList computers;
	QStringList names;
	int offline = 0;
	for (auto it = changes.begin(); it != changes.end(); ++it)
	{
		const auto item = computer(it.key());
		if (item.isNull())
		{
			continue;
		}
		computers.append(item);
		names.append(item->computerName());
		offline += RemoteSettingsManager::isOnline(item) ? 0 : 1;
	}
	if (computers.isEmpty())
	{
		QMessageBox::warning(this, windowTitle(), QStringLiteral("Этих компьютеров нет в списке Veyon."));
		return false;
	}
	names.sort();

	QMessageBox box(QMessageBox::Question, windowTitle(), question, QMessageBox::NoButton, this);
	box.setObjectName(QStringLiteral("panelConfirm"));
	box.setTextFormat(Qt::PlainText);
	box.setInformativeText(QStringLiteral("Компьютеры (%1): %2").arg(computers.size()).arg(names.join(QStringLiteral(", "))));
	auto accept = box.addButton(QStringLiteral("Применить"), destructive ? QMessageBox::DestructiveRole : QMessageBox::AcceptRole);
	accept->setObjectName(QStringLiteral("panelConfirmApply"));
	accept->setProperty("kind", destructive ? QStringLiteral("destructive") : QStringLiteral("primary"));
	box.addButton(QStringLiteral("Отмена"), QMessageBox::RejectRole);
	QCheckBox* later = nullptr;
	if (offline)
	{
		later = new MapTheme::CheckBox;
		later->setText(QStringLiteral("Недоступным (%1) выполнить, когда включатся (сутки)").arg(offline));
		box.setCheckBox(later);
	}
	box.exec();
	if (box.clickedButton() != accept)
	{
		return false;
	}

	m_batch = QUuid::createUuid();
	m_sent = changes;
	m_sentScope = scope;
	const auto postpone = later && later->isChecked();
	for (const auto& item : std::as_const(computers))
	{
		const auto list = changes.value(item->computer().hostName());
		if (postpone && RemoteSettingsManager::isOnline(item) == false)
		{
			m_manager.postpone(item, list, scope, 24);
		}
		else
		{
			m_manager.apply(item, list, scope, m_batch);
		}
	}
	// после изменений значения читаются заново
	m_answers.clear();
	showCategory(QStringLiteral("history"));
	loadAll(false);
	scheduleRender();
	return true;
}



void RemoteSettingsDialog::applyChanges(bool keep)
{
	auto ids = m_changes.keys();
	// сначала схема питания: таймауты пишутся уже в неё
	std::stable_sort(ids.begin(), ids.end(), [](const QString& a, const QString& b) {
		return PowerFirst.contains(a) && PowerFirst.contains(b) == false;
	});

	QJsonArray list;
	QStringList lines;
	bool user = false;
	for (const auto& id : std::as_const(ids))
	{
		const auto change = m_changes.value(id);
		list.append(QJsonObject{{QStringLiteral("id"), id}, {QStringLiteral("value"), change.value},
								{QStringLiteral("title"), change.title}});
		lines.append(QStringLiteral("• %1: %2").arg(change.title, change.shown));
		user = user || change.user;
	}

	QHash<QString, QJsonArray> changes;
	for (const auto& item : std::as_const(m_targets))
	{
		changes.insert(item->computer().hostName(), list);
	}

	auto question = QStringLiteral("Применить изменения?\n\n") + lines.join(QLatin1Char('\n'));
	if (user)
	{
		question += QStringLiteral("\n\nЛичные настройки: ") + m_scope->currentText().toLower();
	}

	if (send(changes, m_scope->currentData().toString(), question, false))
	{
		if (keep)
		{
			remember(m_changes);
		}
		m_changes.clear();
		m_previews.clear();
		updateFooter();
	}
}



void RemoteSettingsDialog::runAction(const QString& id, const QJsonObject& setting)
{
	const auto title = setting.value(QStringLiteral("title")).toString();
	QString value;
	if (setting.value(QStringLiteral("input")).toBool())
	{
		bool ok = false;
		value = QInputDialog::getText(this, windowTitle(), title, QLineEdit::Normal, {}, &ok).trimmed();
		if (ok == false || value.isEmpty())
		{
			return;
		}
	}

	QHash<QString, QJsonArray> changes;
	for (const auto& item : std::as_const(m_targets))
	{
		changes.insert(item->computer().hostName(),
					   QJsonArray{QJsonObject{{QStringLiteral("id"), id}, {QStringLiteral("value"), value},
											  {QStringLiteral("title"), value.isEmpty() ? title : title + QStringLiteral(": ") + value}}});
	}
	send(changes, m_scope->currentData().toString(),
		 value.isEmpty() ? title + QLatin1Char('?') : QStringLiteral("%1: %2?").arg(title, value),
		 setting.value(QStringLiteral("danger")).toBool());
}



void RemoteSettingsDialog::renderHistory(QVBoxLayout* page)
{
	const auto& history = m_manager.history();

	int ok = 0;
	int failed = 0;
	int reboot = 0;
	for (const auto& value : history)
	{
		const auto entry = value.toObject();
		if (entry.value(QStringLiteral("batch")).toString() != m_batch.toString())
		{
			continue;
		}
		entry.value(QStringLiteral("ok")).toBool() ? ++ok : ++failed;
		reboot += entry.value(QStringLiteral("reboot")).toBool() ? 1 : 0;
	}

	auto summary = card(page, QStringLiteral("Последняя отправка"));
	auto totals = label(m_batch.isNull() ? QStringLiteral("В этом окне ещё ничего не отправлялось.") :
							QStringLiteral("Готово операций: %1 · ошибок: %2 · выполняется компьютеров: %3 · нужна перезагрузка: %4 · в очереди: %5")
								.arg(ok).arg(failed).arg(m_manager.pendingApply()).arg(reboot).arg(m_manager.postponed().size()));
	totals->setObjectName(QStringLiteral("historySummary"));
	summary->addWidget(totals);

	auto line = new QHBoxLayout;
	auto second = new QHBoxLayout;
	auto retry = button(QStringLiteral("Повторить неудачные"));
	retry->setObjectName(QStringLiteral("historyRetry"));
	retry->setEnabled(failed > 0);
	auto restore = button(QStringLiteral("Вернуть прежние у выделенных"));
	restore->setObjectName(QStringLiteral("historyRestore"));
	auto stop = button(QStringLiteral("Отменить неотправленные"));
	stop->setEnabled(m_manager.pendingApply() > 0);
	auto drop = button(QStringLiteral("Очистить очередь"));
	auto save = button(QStringLiteral("Экспорт в CSV…"));
	save->setObjectName(QStringLiteral("historyExport"));
	auto clear = button(QStringLiteral("Очистить журнал"), "link");
	for (auto item : {retry, restore, stop})
	{
		line->addWidget(item);
	}
	for (auto item : {drop, save, clear})
	{
		second->addWidget(item);
	}
	line->addStretch();
	second->addStretch();
	summary->addLayout(line);
	summary->addLayout(second);
	drop->setVisible(m_manager.postponed().isEmpty() == false);

	auto layout = card(page, QStringLiteral("Журнал изменений"));
	const QStringList columns{QStringLiteral("Время"), QStringLiteral("Компьютер"), QStringLiteral("Операция"),
							  QStringLiteral("Результат"), QStringLiteral("Было"), QStringLiteral("Стало"),
							  QStringLiteral("Адрес")};
	const auto count = std::min<int>(int(history.size()), 400);
	auto view = table(columns, count);
	view->setObjectName(QStringLiteral("historyTable"));
	view->setFixedHeight(420);
	const auto needle = m_search->text().trimmed();
	for (int row = 0; row < count; ++row)
	{
		const auto index = int(history.size()) - 1 - row;
		const auto entry = history.at(index).toObject();
		setCell(view, row, 0, entry.value(QStringLiteral("time")).toString().replace(QLatin1Char('T'), QLatin1Char(' ')),
				entry.value(QStringLiteral("who")).toString());
		setCell(view, row, 1, entry.value(QStringLiteral("name")).toString());
		setCell(view, row, 6, entry.value(QStringLiteral("host")).toString());
		setCell(view, row, 2, entry.value(QStringLiteral("title")).toString());
		setCell(view, row, 4, plain(entry.value(QStringLiteral("previous"))));
		setCell(view, row, 5, entry.value(QStringLiteral("key")).toString().isEmpty() ? plain(entry.value(QStringLiteral("value"))) : QString());
		const auto message = entry.value(QStringLiteral("message")).toString();
		setCell(view, row, 3, entry.value(QStringLiteral("ok")).toBool()
								  ? entry.value(QStringLiteral("reboot")).toBool() ? QStringLiteral("готово, после перезагрузки")
																				   : QStringLiteral("готово")
								  : QStringLiteral("ошибка: ") + message, message);
		view->item(row, 0)->setData(Qt::UserRole, index);
		view->setRowHidden(row, needle.size() > 1 &&
									entry.value(QStringLiteral("name")).toString().contains(needle, Qt::CaseInsensitive) == false &&
									entry.value(QStringLiteral("title")).toString().contains(needle, Qt::CaseInsensitive) == false);
	}
	fitColumns(view, 210);
	layout->addWidget(view);

	connect(retry, &QPushButton::clicked, this, &RemoteSettingsDialog::retryFailed);
	connect(restore, &QPushButton::clicked, this, [this, view]() {
		QList<int> rows;
		const auto selected = view->selectionModel()->selectedRows();
		for (const auto& index : selected)
		{
			rows.append(view->item(index.row(), 0)->data(Qt::UserRole).toInt());
		}
		if (rows.isEmpty())
		{
			QMessageBox::information(this, windowTitle(), QStringLiteral("Выделите строки журнала."));
			return;
		}
		restorePrevious(rows);
	});
	connect(stop, &QPushButton::clicked, this, [this]() { m_manager.cancelPending(); });
	connect(drop, &QPushButton::clicked, this, [this]() { m_manager.dropPostponed(); });
	connect(save, &QPushButton::clicked, this, &RemoteSettingsDialog::exportHistory);
	connect(clear, &QPushButton::clicked, this, [this]() {
		if (MapTheme::confirmDestructive(this, windowTitle(), QStringLiteral("Очистить журнал? Прежние значения вернуть будет нельзя."),
										 QStringLiteral("Очистить")))
		{
			m_manager.clearHistory();
		}
	});
}



// rows пуст — всё из последней отправки
void RemoteSettingsDialog::restorePrevious(const QList<int>& rows)
{
	const auto& history = m_manager.history();
	auto indexes = rows;
	if (indexes.isEmpty())
	{
		for (int i = 0; i < history.size(); ++i)
		{
			if (history.at(i).toObject().value(QStringLiteral("batch")).toString() == m_batch.toString())
			{
				indexes.append(i);
			}
		}
	}
	// в обратном порядке: сначала таймауты, потом сама схема питания
	std::sort(indexes.begin(), indexes.end(), std::greater<int>());

	QHash<QString, QJsonArray> changes;
	QString scope = QStringLiteral("user");
	int count = 0;
	for (const auto index : std::as_const(indexes))
	{
		const auto entry = history.at(index).toObject();
		const auto previous = entry.value(QStringLiteral("previous"));
		if (entry.value(QStringLiteral("ok")).toBool() == false || previous.isNull() || previous.isUndefined())
		{
			continue;
		}
		scope = entry.value(QStringLiteral("scope")).toString();
		changes[entry.value(QStringLiteral("host")).toString()].append(QJsonObject{
			{QStringLiteral("id"), entry.value(QStringLiteral("id"))},
			{QStringLiteral("value"), previous},
			{QStringLiteral("title"), QStringLiteral("Возврат: ") + entry.value(QStringLiteral("title")).toString()}});
		++count;
	}

	if (count == 0)
	{
		QMessageBox::information(this, windowTitle(),
								 QStringLiteral("Возвращать нечего: действия и удаления отменить нельзя, а у остального прежнее значение неизвестно."));
		return;
	}
	QStringList ids;
	for (const auto& list : std::as_const(changes))
	{
		for (const auto& value : list)
		{
			ids.append(value.toObject().value(QStringLiteral("id")).toString());
		}
	}
	if (send(changes, scope, QStringLiteral("Вернуть прежние значения (%1)?").arg(count), false))
	{
		forget(ids);
	}
}



void RemoteSettingsDialog::retryFailed()
{
	QHash<QString, QJsonArray> changes;
	const auto& history = m_manager.history();
	for (const auto& value : history)
	{
		const auto entry = value.toObject();
		if (entry.value(QStringLiteral("batch")).toString() != m_batch.toString() ||
			entry.value(QStringLiteral("ok")).toBool())
		{
			continue;
		}
		const auto host = entry.value(QStringLiteral("host")).toString();
		const auto sent = m_sent.value(host);
		for (const auto& item : sent)
		{
			const auto change = item.toObject();
			if (change.value(QStringLiteral("id")) == entry.value(QStringLiteral("id")) &&
				change.value(QStringLiteral("key")).toString() == entry.value(QStringLiteral("key")).toString())
			{
				changes[host].append(change);
			}
		}
	}
	send(changes, m_sentScope, QStringLiteral("Повторить неудачные операции?"), false);
}



void RemoteSettingsDialog::exportHistory()
{
	const auto path = QFileDialog::getSaveFileName(this, QStringLiteral("Отчёт"), QStringLiteral("панель-управления.csv"),
												   QStringLiteral("CSV (*.csv)"));
	if (path.isEmpty())
	{
		return;
	}
	QByteArray data("\xEF\xBB\xBF");
	data += QStringLiteral("Время;Кто;Компьютер;Адрес;Операция;Было;Стало;Успех;Сообщение\r\n").toUtf8();
	const auto& history = m_manager.history();
	for (const auto& value : history)
	{
		const auto entry = value.toObject();
		QStringList cells;
		for (const auto key : {"time", "who", "name", "host", "title", "previous", "value", "ok", "message"})
		{
			const auto value = entry.value(QLatin1String(key));
				// «Успех» — да или нет, а не «включено», как у настроек
				cells.append(csv(qstrcmp(key, "ok") == 0 ? (value.toBool() ? QStringLiteral("да") : QStringLiteral("нет"))
														: plain(value)));
		}
		data += cells.join(QLatin1Char(';')).toUtf8() + "\r\n";
	}
	QFile file(path);
	if (file.open(QIODevice::WriteOnly) == false || file.write(data) != data.size())
	{
		QMessageBox::warning(this, windowTitle(), QStringLiteral("Не удалось записать файл: %1").arg(file.errorString()));
	}
}



void RemoteSettingsDialog::renderProfiles(QVBoxLayout* page)
{
	auto layout = card(page, QStringLiteral("Профили конфигурации"));
	layout->addWidget(label(QStringLiteral("Профиль — набор значений персонализации, электропитания и ограничений. "
										   "Паролей и уникальных данных компьютера в нём нет."), "muted"));

	auto list = new QListWidget;
	list->setObjectName(QStringLiteral("profileList"));
	list->setFixedHeight(140);
	const auto names = RemoteSettingsManager::profiles();
	for (const auto& name : names)
	{
		const auto profile = RemoteSettingsManager::readProfile(name);
		const auto room = profile.value(QStringLiteral("room")).toString();
		auto item = new QListWidgetItem(QStringLiteral("%1 — настроек: %2%3").arg(name)
											.arg(profile.value(QStringLiteral("settings")).toArray().size())
											.arg(room.isEmpty() ? QString() : QStringLiteral(" · ") + room), list);
		item->setData(Qt::UserRole, name);
		if (name == m_selectedProfile)
		{
			list->setCurrentItem(item);
		}
	}
	layout->addWidget(list);
	connect(list, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* item) {
		m_selectedProfile = item ? item->data(Qt::UserRole).toString() : QString();
	});

	const auto askName = [this](const QString& title, const QString& current) {
		QStringList suggestions{QStringLiteral("Учебный кабинет"), QStringLiteral("Экзаменационный кабинет"),
								QStringLiteral("Стандартная конфигурация")};
		if (current.isEmpty() == false)
		{
			suggestions.prepend(current);
		}
		bool ok = false;
		const auto name = QInputDialog::getItem(this, title, QStringLiteral("Название профиля"), suggestions, 0, true, &ok).trimmed();
		return ok ? name : QString();
	};
	const auto selected = [this]() {
		if (m_selectedProfile.isEmpty())
		{
			QMessageBox::information(this, windowTitle(), QStringLiteral("Выберите профиль в списке."));
		}
		return m_selectedProfile;
	};
	const auto store = [this](const QString& name, const QJsonObject& profile) {
		if (RemoteSettingsManager::writeProfile(name, profile) == false)
		{
			QMessageBox::warning(this, windowTitle(), QStringLiteral("Профиль не сохранён: проверьте название."));
			return;
		}
		m_selectedProfile = name;
		scheduleRender();
	};

	auto first = new QHBoxLayout;
	auto second = new QHBoxLayout;
	const auto add = [this](QHBoxLayout* line, const QString& text, const char* name, auto handler) {
		auto item = button(text);
		item->setObjectName(QLatin1String(name));
		connect(item, &QPushButton::clicked, this, handler);
		line->addWidget(item);
	};

	add(first, QStringLiteral("Из выбранных изменений…"), "profileFromChanges", [this, askName, store]() {
		if (m_changes.isEmpty())
		{
			QMessageBox::information(this, windowTitle(), QStringLiteral("Сначала измените нужные настройки в разделах."));
			return;
		}
		const auto name = askName(QStringLiteral("Новый профиль"), {});
		if (name.isEmpty())
		{
			return;
		}
		QJsonArray settings;
		for (auto it = m_changes.cbegin(); it != m_changes.cend(); ++it)
		{
			settings.append(QJsonObject{{QStringLiteral("id"), it.key()}, {QStringLiteral("value"), it->value},
										{QStringLiteral("title"), it->title}, {QStringLiteral("shown"), it->shown},
										{QStringLiteral("user"), it->user}, {QStringLiteral("category"), it->category}});
		}
		store(name, {{QStringLiteral("settings"), settings}});
	});
	add(first, QStringLiteral("Снять с эталонного ПК…"), "profileCapture", [this]() { captureProfile(); });
	add(first, QStringLiteral("Импорт…"), "profileImport", [this, askName, store]() {
		const auto path = QFileDialog::getOpenFileName(this, QStringLiteral("Профиль"), {}, QStringLiteral("Профиль (*.json)"));
		QFile file(path);
		if (path.isEmpty() || file.open(QIODevice::ReadOnly) == false)
		{
			return;
		}
		const auto profile = QJsonDocument::fromJson(file.readAll()).object();
		if (profile.value(QStringLiteral("settings")).toArray().isEmpty())
		{
			QMessageBox::warning(this, windowTitle(), QStringLiteral("В файле нет настроек профиля."));
			return;
		}
		const auto name = askName(QStringLiteral("Импорт профиля"), QFileInfo(path).completeBaseName());
		if (name.isEmpty() == false)
		{
			store(name, profile);
		}
	});
	first->addStretch();
	layout->addLayout(first);

	add(second, QStringLiteral("Применить"), "profileApply", [this, selected]() {
		const auto name = selected();
		if (name.isEmpty() == false)
		{
			applyProfile(name);
		}
	});
	add(second, QStringLiteral("Проверить соответствие"), "profileCheck", [this, selected]() {
		m_checkProfile = selected();
		if (m_checkProfile.isEmpty() == false)
		{
			for (const auto& id : ProfileCategories)
			{
				m_answers.remove(id);
				load(id, true);
			}
			scheduleRender();
		}
	});
	add(second, QStringLiteral("Привязать к кабинету"), "profileBind", [this, selected, store]() {
		const auto name = selected();
		if (name.isEmpty() || m_targets.isEmpty())
		{
			return;
		}
		auto profile = RemoteSettingsManager::readProfile(name);
		profile.insert(QStringLiteral("room"), m_targets.first()->computer().location());
		store(name, profile);
	});
	add(second, QStringLiteral("Копия"), "profileCopy", [selected, askName, store]() {
		const auto name = selected();
		if (name.isEmpty())
		{
			return;
		}
		const auto copy = askName(QStringLiteral("Копия профиля"), name + QStringLiteral(" (копия)"));
		if (copy.isEmpty() == false)
		{
			store(copy, RemoteSettingsManager::readProfile(name));
		}
	});
	add(second, QStringLiteral("Экспорт…"), "profileExport", [this, selected]() {
		const auto name = selected();
		if (name.isEmpty())
		{
			return;
		}
		const auto path = QFileDialog::getSaveFileName(this, QStringLiteral("Профиль"), name + QStringLiteral(".json"),
													   QStringLiteral("Профиль (*.json)"));
		QFile file(path);
		if (path.isEmpty() == false && file.open(QIODevice::WriteOnly))
		{
			file.write(QJsonDocument(RemoteSettingsManager::readProfile(name)).toJson());
		}
	});
	add(second, QStringLiteral("Удалить"), "profileRemove", [this, selected]() {
		const auto name = selected();
		if (name.isEmpty() == false &&
			MapTheme::confirmDestructive(this, windowTitle(), QStringLiteral("Удалить профиль «%1»?").arg(name),
										 QStringLiteral("Удалить")))
		{
			RemoteSettingsManager::removeProfile(name);
			m_selectedProfile.clear();
			scheduleRender();
		}
	});
	second->addStretch();
	layout->addLayout(second);

	if (m_captureName.isEmpty() == false)
	{
		layout->addWidget(label(QStringLiteral("Читаю настройки эталонного компьютера…"), "muted"));
	}

	if (m_checkProfile.isEmpty())
	{
		return;
	}

	const auto profile = RemoteSettingsManager::readProfile(m_checkProfile).value(QStringLiteral("settings")).toArray();
	QList<QStringList> differences;
	int matched = 0;
	int waiting = 0;
	for (const auto& target : std::as_const(m_targets))
	{
		const auto match = compare(target->computer().hostName(), profile);
		waiting += match.pending ? 1 : 0;
		matched += match.matched;
		if (match.error.isEmpty() == false)
		{
			differences.append({target->computerName(), QStringLiteral("—"), QStringLiteral("—"), match.error});
		}
		for (const auto& row : match.differences)
		{
			differences.append(QStringList{target->computerName()} + row);
		}
	}

	auto check = card(page, QStringLiteral("Соответствие профилю «%1»").arg(m_checkProfile));
	auto totals = label(waiting ? QStringLiteral("Получение настроек…")
								: QStringLiteral("Совпадает: %1 · отличается: %2").arg(matched).arg(differences.size()), "muted");
	totals->setObjectName(QStringLiteral("profileCheckSummary"));
	check->addWidget(totals);
	if (waiting == 0 && differences.isEmpty() == false)
	{
		auto view = table({QStringLiteral("Компьютер"), QStringLiteral("Настройка"), QStringLiteral("В профиле"),
						   QStringLiteral("На компьютере")}, int(differences.size()));
		for (int row = 0; row < differences.size(); ++row)
		{
			for (int column = 0; column < 4; ++column)
			{
				setCell(view, row, column, differences.at(row).at(column));
			}
		}
		fitColumns(view, 320);
		check->addWidget(view);
	}
}



void RemoteSettingsDialog::captureProfile()
{
	QStringList names;
	QStringList hosts;
	for (const auto& item : std::as_const(m_targets))
	{
		if (RemoteSettingsManager::isOnline(item))
		{
			names.append(item->computerName());
			hosts.append(item->computer().hostName());
		}
	}
	if (names.isEmpty())
	{
		QMessageBox::information(this, windowTitle(), QStringLiteral("Среди выбранных нет доступных компьютеров."));
		return;
	}
	bool ok = false;
	const auto chosen = QInputDialog::getItem(this, QStringLiteral("Эталонный компьютер"), QStringLiteral("Снять настройки с"),
											  names, 0, false, &ok);
	if (ok == false)
	{
		return;
	}
	const auto name = QInputDialog::getText(this, QStringLiteral("Новый профиль"), QStringLiteral("Название профиля"),
											QLineEdit::Normal, SavedSet, &ok).trimmed();
	if (ok == false || name.isEmpty())
	{
		return;
	}
	m_captureName = name;
	m_captureHost = hosts.value(names.indexOf(chosen));
	const auto item = computer(m_captureHost);
	for (const auto& id : ProfileCategories)
	{
		m_answers[id].insert(m_captureHost, {});
		m_manager.query(item, id);
	}
	scheduleRender();
}



void RemoteSettingsDialog::finishCapture()
{
	if (m_captureName.isEmpty())
	{
		return;
	}

	QJsonArray settings;
	for (const auto& id : ProfileCategories)
	{
		const auto answer = m_answers.value(id).value(m_captureHost);
		if (answer.pending)
		{
			return;
		}
		const auto list = answer.data.value(QStringLiteral("settings")).toArray();
		for (const auto& value : list)
		{
			const auto setting = value.toObject();
			const auto type = setting.value(QStringLiteral("type")).toString();
			// действия, сведения и пути к картинкам на этом ПК в профиль не берутся
			if (setting.value(QStringLiteral("status")).toString() != QStringLiteral("ok") ||
				type == QStringLiteral("action") || type == QStringLiteral("info") || type == QStringLiteral("image"))
			{
				continue;
			}
			settings.append(QJsonObject{{QStringLiteral("id"), setting.value(QStringLiteral("id"))},
										{QStringLiteral("value"), setting.value(QStringLiteral("value"))},
										{QStringLiteral("title"), setting.value(QStringLiteral("title"))},
										{QStringLiteral("shown"), shown(setting)},
										{QStringLiteral("user"), setting.value(QStringLiteral("user")).toBool()},
										{QStringLiteral("category"), id}});
		}
	}

	const auto name = std::exchange(m_captureName, {});
	if (settings.isEmpty() || RemoteSettingsManager::writeProfile(name, {{QStringLiteral("settings"), settings}}) == false)
	{
		QMessageBox::warning(this, windowTitle(), QStringLiteral("Профиль не создан: компьютер не ответил или название не подходит."));
		return;
	}
	m_selectedProfile = name;
	scheduleRender();
}



void RemoteSettingsDialog::applyProfile(const QString& name)
{
	const auto settings = RemoteSettingsManager::readProfile(name).value(QStringLiteral("settings")).toArray();
	m_changes.clear();
	for (const auto& value : settings)
	{
		const auto setting = value.toObject();
		m_changes.insert(setting.value(QStringLiteral("id")).toString(),
						 {setting.value(QStringLiteral("value")), setting.value(QStringLiteral("title")).toString(),
						  setting.value(QStringLiteral("shown")).toString(), setting.value(QStringLiteral("user")).toBool(),
						  setting.value(QStringLiteral("category")).toString()});
	}
	updateFooter();
	if (m_changes.isEmpty() == false)
	{
		applyChanges(false);
	}
}
