// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>

#include <QAbstractButton>
#include <QBuffer>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QFile>
#include <QDir>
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
#include <QMenu>
#include <QPushButton>
#include <QRegularExpression>
#include <QScreen>
#include <functional>

#include <memory>

#include <QCloseEvent>
#include <QCryptographicHash>
#include <QProgressDialog>
#include <QSet>
#include <QStyledItemDelegate>
#include <QScrollArea>
#include <QScrollBar>
#include <QTableWidget>
#include <QTimer>

// способ запуска «Обновление Veyon» в списке способов установки из папки (см. shareModes())
static constexpr int ShareInnoMode = 5;
static constexpr int ShareUpdateMode = 6;
#include <QTreeWidget>
#include <QVBoxLayout>

#include "AdminCredential.h"

#include "FeatureManager.h"
#include "MapTheme.h"
#include "UserRole.h"
#include "PlatformCoreFunctions.h"
#include "PlatformPluginInterface.h"
#include "PlatformUserFunctions.h"
#include "RemoteSettingsDialog.h"
#include "PowerSchemes.h"
#include "RemoteSettingsManager.h"
#include "ShareHost.h"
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
	// технические разделы: под группой «Администратор»
	bool admin;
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
	{"home", "Главная", Icon::Grid, "обзор состояние", false},
	{"personalization", "Персонализация", Icon::Image, "обои фон тема цвет акцент заставка блокировка панель задач значки", false},
	{"power", "Электропитание", Icon::Power, "сон монитор гибернация схема кнопка крышка usb процессор диск", false},
	{"system", "Система", Icon::Monitor, "имя компьютер windows процессор память видеокарта bios дата время часовой пояс язык регион разрешение масштаб уведомления", false},
	{"programs", "Программы", Icon::Window, "приложения удалить автозагрузка компоненты версия", false},
	{"defaults", "По умолчанию", Icon::Layers, "по умолчанию браузер pdf фото видео музыка открывать чем", false},
	{"network", "Сеть", Icon::Globe, "адаптер ip mac dns шлюз dhcp прокси wi-fi wake", false},
	{"devices", "Устройства", Icon::Keyboard, "принтер usb монитор звук драйвер", false},
	{"restrictions", "Ограничения", Icon::Lock, "запретить диспетчер реестр панель управления usb накопители установка", false},
	{"profiles", "Профили", Icon::Doc, "профиль конфигурация соответствие экзамен учебный", false},
	{"history", "Результаты и журнал", Icon::Info, "журнал история результаты откат восстановить очередь", false},
	{"accounts", "Учётные записи", Icon::Person, "пользователи группы сеансы пароль администратор", true},
	{"security", "Безопасность", Icon::Shield, "брандмауэр defender антивирус uac политика пароли", true},
	{"updates", "Обновления Windows", Icon::Refresh, "обновление перезагрузка активные часы wsus", true},
	{"storage", "Хранилище", Icon::Folder, "диск место временные файлы корзина накопитель", true},
	{"services", "Службы", Icon::Gear, "служба запуск остановить", true},
};

// роли данных пунктов меню: группа «Администратор» и принадлежность к ней
constexpr int GroupRole = Qt::UserRole + 1;
constexpr int GroupOpenRole = Qt::UserRole + 2;
constexpr int AdminRole = Qt::UserRole + 3;

// стрелка раскрытия справа у группы «Администратор»
class NavDelegate : public QStyledItemDelegate
{
public:
	using QStyledItemDelegate::QStyledItemDelegate;

	void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
	{
		QStyledItemDelegate::paint(painter, option, index);
		if (index.data(GroupRole).toBool())
		{
			MapTheme::paintIcon(*painter,
								index.data(GroupOpenRole).toBool() ? Icon::ChevronDown : Icon::ChevronRight,
								QRectF(option.rect.right() - 30, option.rect.center().y() - 8, 16, 16), MapTheme::TextSecondary);
		}
	}
};

// вкладки внутри раздела: какие группы настроек и таблицы на какой вкладке; всё, чего нет в списке, видно всегда
struct Tab {
	const char* category;
	const char* title;
	QStringList groups;
	QStringList tables;
};

const QList<Tab>& allTabs()
{
	static const QList<Tab> tabs{
		{"defaults", "Приложения", {"Приложения по умолчанию", "Выбор приложений"}, {}},
		{"defaults", "Типы файлов", {"Типы файлов"}, {}},
		{"system", "О компьютере", {"Компьютер", "Оборудование"}, {}},
		{"system", "Экран", {"Экран", "Мышь (вступит после следующего входа)"}, {}},
		{"system", "Время и язык", {"Дата и язык"}, {}},
		{"system", "Буфер обмена", {"Буфер обмена"}, {}},
		{"system", "Удалённый доступ", {"Удалённый рабочий стол"}, {}},
		{"system", "Уведомления", {"Уведомления"}, {}},
		{"programs", "Установить программу", {}, {}},
		{"programs", "Установленные", {}, {"apps"}},
		{"programs", "Из интернета", {"Установка и обновление"}, {}},
		{"programs", "Автозагрузка", {}, {"startup"}},
		{"programs", "Компоненты Windows", {}, {"features"}},
	};
	return tabs;
}

QList<Tab> tabsOf(const QString& category)
{
	QList<Tab> list;
	for (const auto& tab : allTabs())
	{
		if (category == QLatin1String(tab.category))
		{
			list.append(tab);
		}
	}
	return list;
}

// технические компьютеры в выборе не показываются, пока не попросят
bool isTeacherComputer(const QString& name)
{
	const auto lower = name.toLower();
	return lower.startsWith(QLatin1String("teacher")) || lower.startsWith(QStringLiteral("преподав"));
}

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
		setFixedSize(44, 24);
	}
	// на компьютерах по-разному: ползунок посередине
	void setMixed(bool mixed)
	{
		m_mixed = mixed;
		update();
	}
	QSize sizeHint() const override
	{
		return {44, 24};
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


// белая карточка со строками-разделителями, как на макете («Быстрые действия», профили, журнал)
QVBoxLayout* rowsCard(QVBoxLayout* page, const QString& title)
{
	auto frame = new QFrame;
	frame->setProperty("kind", QStringLiteral("rows"));
	frame->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
	auto layout = new QVBoxLayout(frame);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(0);
	if (title.isEmpty() == false)
	{
		auto head = new QFrame;
		head->setProperty("kind", QStringLiteral("row"));
		auto line = new QHBoxLayout(head);
		line->setContentsMargins(16, 12, 16, 10);
		line->addWidget(label(title, "heading"));
		layout->addWidget(head);
	}
	page->addWidget(frame);
	return layout;
}


// последняя строка карточки без нижней черты
void finishRows(QVBoxLayout* rows)
{
	if (rows->count() > 0)
	{
		if (auto last = rows->itemAt(rows->count() - 1)->widget())
		{
			last->setProperty("last", true);
		}
	}
}


// плашка состояния: слово и значок, не только цвет
QPushButton* stateBadge(const QString& text, const char* tone, Icon icon)
{
	auto result = new QPushButton(text);
	result->setProperty("tone", QLatin1String(tone));
	result->setFlat(true);
	result->setFocusPolicy(Qt::NoFocus);
	result->setAttribute(Qt::WA_TransparentForMouseEvents);
	const auto color = QLatin1String(tone) == QLatin1String("ok") ? MapTheme::SuccessText :
					   QLatin1String(tone) == QLatin1String("error") ? MapTheme::ErrorText :
					   QLatin1String(tone) == QLatin1String("warn") ? MapTheme::WarningText : MapTheme::TextSecondary;
	result->setIcon(MapTheme::icon(icon, color));
	result->setIconSize({16, 16});
	return result;
}


// строка «значок · название и описание · кнопка · плашка»
QFrame* actionRow(QVBoxLayout* rows, Icon icon, const QString& title, const QString& note, QWidget* control = nullptr,
				  QWidget* status = nullptr)
{
	auto frame = new QFrame;
	frame->setProperty("kind", QStringLiteral("row"));
	frame->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
	frame->setMinimumHeight(66);
	auto line = new QHBoxLayout(frame);
	line->setContentsMargins(16, 8, 16, 8);
	line->setSpacing(14);
	auto picture = new QLabel;
	picture->setPixmap(MapTheme::icon(icon, MapTheme::Primary).pixmap(22, 22));
	picture->setFixedWidth(24);
	line->addWidget(picture, 0, Qt::AlignVCenter);
	auto texts = new QVBoxLayout;
	texts->setSpacing(1);
	texts->addWidget(label(title, "rowtitle"));
	if (note.isEmpty() == false)
	{
		texts->addWidget(label(note, "muted"));
	}
	line->addLayout(texts, 1);
	if (control)
	{
		line->addWidget(control, 0, Qt::AlignVCenter);
	}
	auto column = new QWidget;
	column->setMinimumWidth(190);
	auto columnLayout = new QHBoxLayout(column);
	columnLayout->setContentsMargins(0, 0, 0, 0);
	columnLayout->addStretch();
	if (status)
	{
		columnLayout->addWidget(status);
	}
	line->addWidget(column, 0, Qt::AlignVCenter);
	rows->addWidget(frame);
	return frame;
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
	// строки без сетки, шапка слева: ближе к спискам макета
	result->setShowGrid(false);
	result->verticalHeader()->setDefaultSectionSize(40);
	result->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
	result->setFixedHeight(std::min(460, 44 + rows * 40 + 18));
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


// долгое для ПК и сети читается по кнопке (agent.ps1: $Heavy)
bool isHeavyRow(const QString& id)
{
	return id == QStringLiteral("pending") || id == QStringLiteral("rules") || id == QStringLiteral("disk.tempSize") ||
		   id == QStringLiteral("disk.cacheSize") || id == QStringLiteral("net.diag");
}


QString heavyButton(const QString& id)
{
	return id == QStringLiteral("pending") ? QStringLiteral("Найти обновления") :
		   id == QStringLiteral("rules")   ? QStringLiteral("Показать правила") :
		   id == QStringLiteral("net.diag") ? QStringLiteral("Проверить связь") :
											  QStringLiteral("Посчитать");
}


QString heavyNote(const QString& id)
{
	return id == QStringLiteral("pending") ? QStringLiteral("Каждый ПК ищет обновления в интернете, это занимает до минуты и нагружает канал. Поэтому поиск запускается кнопкой.") :
		   id == QStringLiteral("rules")   ? QStringLiteral("Правил много, список читается дольше остального. Он показывается по кнопке.") :
											 QStringLiteral("Считается по кнопке.");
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


#include "RowStyles.inc"

const RowStyle* rowStyle(const QString& id)
{
	for (const auto& style : RowStyles)
	{
		if (id == QLatin1String(style.id))
		{
			return &style;
		}
	}
	return nullptr;
}


// значок строки настройки: по смыслу там, где он есть, иначе значок раздела
Icon rowIcon(const QString& id, Icon section)
{
	static const QList<std::pair<const char*, Icon>> Prefixes{
		{"def.browser", Icon::Globe}, {"def.mail", Icon::Message}, {"def.maps", Icon::Building},
		{"def.audio", Icon::Play}, {"def.photo", Icon::Image}, {"def.video", Icon::Camera},
		{"def.open", Icon::External}, {"def.", Icon::Folder},
		{"dev.camera", Icon::Camera}, {"sys.rdp", Icon::External}, {"sys.clip", Icon::Layers}, {"sys.mouse", Icon::Gear},
		{"net.wifi", Icon::Globe}};
	if (const auto style = rowStyle(id))
	{
		return style->icon;
	}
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
	// у преподавателя те же права, что у администратора (UserRole.h)
	return UserRole::hasAdministratorRights();
}




RemoteSettingsDialog::RemoteSettingsDialog(RemoteSettingsManager& manager, VeyonMasterInterface& master,
										   const ComputerControlInterfaceList& computers) :
	QDialog(master.mainWindow(), Qt::Window),
	m_manager(manager),
	m_master(master),
	m_isAdministrator(currentUserIsAdministrator())
{
	setObjectName(QStringLiteral("remoteSettings"));
	setWindowTitle(QStringLiteral("Veyon CCU — Панель управления"));
	// окно целиком помещается на экране (Full HD при 150% — это 1280×720 за вычетом панели задач)
	const auto area = screen() ? screen()->availableGeometry() : QRect(0, 0, 1280, 720);
	resize(qMin(1280, area.width()), qMin(720, area.height()));
	setMinimumSize(qMin(1100, area.width()), qMin(620, area.height()));
	// расположение как в «Параметрах» Windows: слева разделы, справа шапка, страница и полоса изменений
	setStyleSheet(MapTheme::resolve(QStringLiteral(
		"#remoteSettings { background: @Background; }"
		"#remoteSettingsSide { background: @Surface; border-right: 1px solid @Border; }"
		"#remoteSettingsNav { background: transparent; border: none; outline: 0; font-weight: 600; font-size: 15px; }"
		"#remoteSettingsNav::item { height: 38px; padding-left: 8px; border-radius: 8px; color: @TextPrimary; }"
		"#remoteSettingsNav::item:hover { background: @Neutral; }"
		"#remoteSettingsNav::item:selected { background: @SelectedBackground; color: @PrimaryText; }"
		"#remoteSettingsPage, QScrollArea { background: @Background; border: none; }"
		"#remoteSettings QPushButton#panelTargets { text-align: left; padding: 6px 14px; min-height: 40px;"
		" background: @Surface; border: 1px solid @BorderStrong; border-radius: 10px; color: @TextPrimary; font-weight: 700; }"
		"#remoteSettings QPushButton#panelTargets:hover { background: @Neutral; }"
		"#remoteSettings QPushButton#panelTargets:focus { border: 1px solid @Primary; }"
		"#remoteSettings QFrame#panelBar { background: @Surface; border: none; border-top: 1px solid @Border; border-radius: 0; }"
		"#remoteSettings QFrame[kind=\"rows\"] { background: @Surface; border: 1px solid @Border; border-radius: 12px; }"
		"#remoteSettings QFrame[kind=\"row\"] { background: transparent; border: none; border-bottom: 1px solid @Border; border-radius: 0; }"
		"#remoteSettings QFrame[kind=\"row\"][last=true] { border-bottom: none; }"
		"#remoteSettings QLabel[kind=\"rowtitle\"] { font-weight: 600; color: @TextPrimary; }"
		"#remoteSettings QLabel[kind=\"group\"] { font-weight: 800; padding: 12px 2px 2px 2px; }"
		"#remoteSettings QLabel[kind=\"page\"] { font-family: Manrope; font-size: 30px; font-weight: 800; }"
		"#remoteSettings QPushButton[tab=\"true\"] { min-height: 36px; padding: 4px 14px; border: none; border-radius: 0;"
		" border-bottom: 3px solid transparent; background: transparent; color: @TextSecondary; font-weight: 600; }"
		"#remoteSettings QPushButton[tab=\"true\"]:hover { color: @TextPrimary; }"
		"#remoteSettings QPushButton[tab=\"true\"][current=true] { color: @PrimaryText; border-bottom: 3px solid @Primary; }"
		"#remoteSettings QPushButton[tab=\"true\"]:focus { border-bottom: 3px solid @Primary; }"
		"#remoteSettings QPushButton[tone] { min-height: 28px; padding: 2px 10px; border: none; border-radius: 8px; font-weight: 600; }"
		"#remoteSettings QPushButton[tone=\"ok\"] { background: @SuccessLight; color: @SuccessText; }"
		"#remoteSettings QPushButton[tone=\"warn\"] { background: @WarningLight; color: @WarningText; }"
		"#remoteSettings QPushButton[tone=\"error\"] { background: @ErrorLight; color: @ErrorText; }"
		"#remoteSettings QPushButton[tone=\"neutral\"] { background: @Neutral; color: @TextSecondary; }"
		"#remoteSettings QPushButton[tone]:focus { border: 1px solid @Primary; }"
		"#remoteSettings QPushButton[tile=\"true\"] { text-align: left; padding: 12px 14px; }")));

	auto layout = new QHBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(0);

	// слева только разделы: группа «Администратор» раскрывается и доступна администратору этого ПК
	m_nav = new QListWidget;
	m_nav->setObjectName(QStringLiteral("remoteSettingsNav"));
	m_nav->setIconSize({20, 20});
	m_nav->setItemDelegate(new NavDelegate(m_nav));
	m_nav->setAccessibleName(QStringLiteral("Разделы панели управления"));
	for (const auto& item : Categories)
	{
		if (item.admin && m_adminHeader == nullptr)
		{
			m_adminHeader = new QListWidgetItem(MapTheme::icon(Icon::Key, MapTheme::TextSecondary), QStringLiteral("Администратор"), m_nav);
			m_adminHeader->setData(Qt::UserRole, QStringLiteral("group:admin"));
			m_adminHeader->setData(GroupRole, true);
			m_adminHeader->setData(GroupOpenRole, false);
			m_adminHeader->setFont([]() { QFont f; f.setBold(true); return f; }());
			m_adminHeader->setToolTip(m_isAdministrator ? QStringLiteral("Технические разделы: Enter — раскрыть или свернуть") :
														  QStringLiteral("Технические разделы доступны администратору этого компьютера"));
			if (m_isAdministrator == false)
			{
				m_adminHeader->setFlags(m_adminHeader->flags() & ~Qt::ItemIsEnabled);
			}
		}
		auto entry = new QListWidgetItem(MapTheme::icon(item.icon, MapTheme::ActionFill), QString::fromUtf8(item.title), m_nav);
		entry->setData(Qt::UserRole, QString::fromUtf8(item.id));
		entry->setData(AdminRole, item.admin);
		entry->setHidden(item.admin);
	}
	auto sidebar = new QFrame;
	sidebar->setObjectName(QStringLiteral("remoteSettingsSide"));
	sidebar->setFixedWidth(248);
	auto side = new QVBoxLayout(sidebar);
	side->setContentsMargins(10, 12, 10, 12);
	side->addWidget(m_nav, 1);
	layout->addWidget(sidebar);

	auto content = new QVBoxLayout;
	content->setContentsMargins(0, 0, 0, 0);
	content->setSpacing(0);

	auto top = new QVBoxLayout;
	top->setContentsMargins(24, 16, 24, 0);
	top->setSpacing(10);
	auto header = new QHBoxLayout;
	m_title = label({}, "page");
	m_title->setObjectName(QStringLiteral("panelTitle"));
	header->addWidget(m_title, 1);
	m_search = new QLineEdit;
	m_search->setObjectName(QStringLiteral("panelSearch"));
	m_search->setPlaceholderText(QStringLiteral("Найти настройку"));
	m_search->setAccessibleName(QStringLiteral("Поиск по настройкам"));
	m_search->setClearButtonEnabled(true);
	m_search->setFixedWidth(280);
	m_search->addAction(MapTheme::icon(Icon::Search), QLineEdit::LeadingPosition);
	header->addWidget(m_search);
	top->addLayout(header);

	auto info = new QHBoxLayout;
	info->setSpacing(12);
	m_computers = button({});
	m_computers->setObjectName(QStringLiteral("panelTargets"));
	m_computers->setToolTip(QStringLiteral("Изменить список компьютеров"));
	m_computers->setIcon(MapTheme::icon(Icon::Users, MapTheme::ActionFill));
	m_computers->setIconSize({20, 20});
	info->addWidget(m_computers);
	m_summary = label({}, "muted");
	m_summary->setObjectName(QStringLiteral("panelSummary"));
	m_summary->setTextFormat(Qt::RichText);
	m_summary->setWordWrap(false);
	info->addWidget(m_summary, 1);
	auto restore = button(QStringLiteral("Восстановить прежние"));
	restore->setObjectName(QStringLiteral("panelRestore"));
	restore->setIcon(MapTheme::icon(Icon::Rotate, MapTheme::TextPrimary));
	restore->setToolTip(QStringLiteral("Вернуть значения, которые были до последней отправки"));
	auto refresh = button(QStringLiteral("Обновить"));
	refresh->setObjectName(QStringLiteral("panelRefresh"));
	refresh->setToolTip(QStringLiteral("Прочитать настройки с компьютеров заново"));
	info->addWidget(restore);
	info->addWidget(refresh);
	top->addLayout(info);
	content->addLayout(top);

	m_scroll = new QScrollArea;
	m_scroll->setWidgetResizable(true);
	auto body = new QHBoxLayout;
	body->setContentsMargins(24, 12, 16, 0);
	body->addWidget(m_scroll);
	content->addLayout(body, 1);

	// полоса изменений видна всегда: что накоплено и на скольких ПК это сработает
	m_bar = new QFrame;
	m_bar->setObjectName(QStringLiteral("panelBar"));
	auto footer = new QHBoxLayout(m_bar);
	footer->setContentsMargins(24, 12, 24, 12);
	m_status = label({}, "muted");
	m_status->setObjectName(QStringLiteral("panelStatus"));
	footer->addWidget(m_status, 1);
	m_scope = new MapTheme::ComboBox;
	m_scope->setObjectName(QStringLiteral("panelScope"));
	m_scope->addItem(QStringLiteral("Только вошедший пользователь"), QStringLiteral("user"));
	m_scope->addItem(QStringLiteral("Все пользователи и новые"), QStringLiteral("all"));
	m_scope->setToolTip(QStringLiteral("Для обоев, темы и других личных настроек"));
	footer->addWidget(m_scope);
	m_revert = button(QStringLiteral("Отменить изменения"));
	m_revert->setObjectName(QStringLiteral("panelRevert"));
	m_addToSet = button(QStringLiteral("В мой набор"));
	m_addToSet->setObjectName(QStringLiteral("panelAddToSet"));
	m_addToSet->setIcon(MapTheme::icon(Icon::Plus, MapTheme::TextPrimary));
	m_addToSet->setToolTip(QStringLiteral("Запомнить эти настройки в «Моём наборе» (на ПК они не отправляются)"));
	m_apply = button(QStringLiteral("Применить"), "primary");
	m_apply->setObjectName(QStringLiteral("panelApply"));
	m_apply->setIcon(MapTheme::icon(Icon::Check, MapTheme::Surface));
	footer->addWidget(m_revert);
	footer->addWidget(m_addToSet);
	footer->addWidget(m_apply);
	content->addWidget(m_bar);
	layout->addLayout(content, 1);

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
	connect(m_apply, &QPushButton::clicked, this, [this]() { applyChanges(false); });
	connect(m_addToSet, &QPushButton::clicked, this, [this]() {
		if (m_changes.isEmpty())
		{
			return;
		}
		remember(m_changes);
		m_note = QStringLiteral("В «Мой набор» добавлено настроек: %1").arg(m_changes.size());
		updateFooter();
		QTimer::singleShot(6000, this, [this]() {
			m_note.clear();
			updateFooter();
		});
	});
	// группа «Администратор» раскрывается щелчком и клавишей Enter
	const auto toggleGroup = [this](QListWidgetItem* item) {
		if (item == m_adminHeader && m_isAdministrator)
		{
			setAdminOpen(m_adminOpen == false);
		}
	};
	connect(m_nav, &QListWidget::itemClicked, this, toggleGroup);
	connect(m_nav, &QListWidget::itemActivated, this, toggleGroup);
	connect(m_nav, &QListWidget::currentRowChanged, this, [this]() {
		// заголовок группы страницу не меняет
		if (m_nav->currentItem() == m_adminHeader)
		{
			return;
		}
		m_scroll->verticalScrollBar()->setValue(0);
		// открытый раздел читается первым, даже если другие уже стоят в очереди
		m_manager.focus(category());
		if (const auto item = m_nav->currentItem())
		{
			m_title->setText(item->text());
		}
		load(category(), false);
		m_search->setPlaceholderText(category() == QLatin1String("profiles") ? QStringLiteral("Найти профиль") :
									 category() == QLatin1String("history") ? QStringLiteral("Найти операцию") :
									 category() == QLatin1String("programs") ? QStringLiteral("Найти программу") :
									 category() == QLatin1String("devices") ? QStringLiteral("Найти устройство") : QStringLiteral("Найти настройку"));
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
		shareProgress();
	});
	m_share = new ShareHost(this);
	connect(m_share, &ShareHost::stopped, this, [this]() {
		m_shareSent = false;
		m_shareStatus = QStringLiteral("Доступ к папке закрыт. Итог по каждому ПК — в «Результаты и журнал».");
		scheduleRender();
	});
	connect(m_share, &ShareHost::failed, this, [this](const QString& error) {
		m_shareSent = false;
		m_shareStatus = QStringLiteral("Ошибка: %1").arg(error);
		scheduleRender();
	});

	setTargets(computers);
	if (m_nav->currentRow() < 0)
	{
		m_nav->setCurrentRow(0);
	}
	applyStartRequest();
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



void RemoteSettingsDialog::applyStartRequest()
{
	// lab.dll передаёт заявку свойством приложения: он и панель работают в одном процессе
	const auto start = QCoreApplication::instance()->property("labPanelStart").toString();
	if (start == QStringLiteral("install") || start == QStringLiteral("update"))
	{
		const auto installer = QCoreApplication::instance()->property("labPanelInstaller").toString();
		QCoreApplication::instance()->setProperty("labPanelStart", QVariant());
		QCoreApplication::instance()->setProperty("labPanelInstaller", QVariant());
		m_tabs.insert(QStringLiteral("programs"), 0);
		if (installer.isEmpty() == false && QFileInfo(installer).isFile())
		{
			m_shareFolder = QFileInfo(installer).absolutePath();
			m_shareFile = QFileInfo(installer).fileName();
		}
		if (start == QStringLiteral("update"))
		{
			m_shareUpdate = true;
			m_shareMode = ShareUpdateMode;
		}
		else
		{
			m_shareUpdate = false;
			if (m_shareMode == ShareUpdateMode)
			{
				m_shareMode = 1;
			}
		}
		showCategory(QStringLiteral("programs"));
		// панель уже стояла на этом разделе: перерисовать под новую заявку
		scheduleRender();
	}
}



void RemoteSettingsDialog::showCategory(const QString& id)
{
	for (int row = 0; row < m_nav->count(); ++row)
	{
		const auto item = m_nav->item(row);
		if (item->data(Qt::UserRole).toString() == id)
		{
			if (item->data(AdminRole).toBool())
			{
				// технический раздел виден только администратору
				if (m_isAdministrator == false)
				{
					return;
				}
				setAdminOpen(true);
			}
			m_nav->setCurrentRow(row);
		}
	}
}



void RemoteSettingsDialog::setAdminOpen(bool open)
{
	m_adminOpen = open;
	if (m_adminHeader)
	{
		m_adminHeader->setData(GroupOpenRole, open);
	}
	for (int row = 0; row < m_nav->count(); ++row)
	{
		const auto item = m_nav->item(row);
		if (item->data(AdminRole).toBool())
		{
			item->setHidden(open == false);
		}
	}
	// выбранный раздел под свёрнутой группой заменяется «Главной»
	if (open == false && m_nav->currentItem() && m_nav->currentItem()->data(AdminRole).toBool())
	{
		m_nav->setCurrentRow(0);
	}
	m_nav->viewport()->update();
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
		// прежние значения (с экрана или из памяти панели) видны, пока идёт новое чтение
		Answer next;
		const auto previous = answers.value(host);
		if (previous.data.isEmpty() == false && previous.error.isEmpty())
		{
			next.data = previous.data;
			next.at = previous.at;
		}
		else
		{
			next.data = m_manager.cached(host, id);
			next.at = next.data.isEmpty() ? QDateTime{} : m_manager.cachedAt(host, id);
		}
		answers.insert(host, next);
		m_manager.query(item, id);
	}
}



void RemoteSettingsDialog::loadDeep(const QString& id, const QStringList& ids)
{
	for (const auto& item : std::as_const(m_targets))
	{
		if (RemoteSettingsManager::isOnline(item) == false)
		{
			continue;
		}
		auto& answer = m_answers[id][item->computer().hostName()];
		answer.pending = true;
		answer.error.clear();
		m_manager.query(item, id, ids);
	}
	scheduleRender();
}



bool RemoteSettingsDialog::loading(const QString& id) const
{
	const auto answers = m_answers.value(id);
	return std::any_of(m_targets.cbegin(), m_targets.cend(), [&answers](const ComputerControlInterface::Pointer& item) {
		return answers.value(item->computer().hostName()).pending;
	});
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
	auto& slot = m_answers[id][host];
	if (error.isEmpty())
	{
		// ответ на «только это» дополняет прежний; отложенное не затирает уже прочитанное
		slot = {false, {}, RemoteSettingsManager::mergeAnswer(slot.data, answer), QDateTime::currentDateTime()};
	}
	else
	{
		slot.pending = false;
		slot.error = error;
	}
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
	const auto offline = m_targets.size() - online;

	// онлайн и офлайн различаются и словом, и цветом
	auto summary = QStringLiteral("<span style=\"color:%1\">онлайн %2</span> &nbsp; <span style=\"color:%3\">офлайн %4</span>")
					   .arg(MapTheme::SuccessText.name()).arg(online).arg(MapTheme::ErrorText.name()).arg(offline);
	if (m_manager.pending() > m_manager.pendingApply())
	{
		summary += QStringLiteral(" &nbsp; собираются данные…");
	}
	m_summary->setText(m_targets.isEmpty() ? QString() : summary);

	const auto name = m_targets.size() == 1 ? m_targets.first()->computerName() :
					  rooms.isEmpty()		? QStringLiteral("Компьютеры") :
					  rooms.size() == 1		? (rooms.first().startsWith(QStringLiteral("Кабинет")) ?
										   rooms.first() : QStringLiteral("Кабинет %1").arg(rooms.first())) :
											  QStringLiteral("Кабинеты: %1").arg(rooms.size());
	m_computers->setText(m_targets.isEmpty() ? QStringLiteral("Выбрать компьютеры…") :
											   QStringLiteral("%1 · выбрано %2").arg(name).arg(m_targets.size()));
	m_computers->setAccessibleName(QStringLiteral("Выбранные компьютеры: %1. Нажмите, чтобы изменить").arg(m_computers->text()));
}



void RemoteSettingsDialog::updateFooter()
{
	int online = 0;
	for (const auto& item : std::as_const(m_targets))
	{
		online += RemoteSettingsManager::isOnline(item) ? 1 : 0;
	}
	const auto offline = m_targets.size() - online;

	QStringList parts;
	if (m_isAdministrator == false)
	{
		parts.append(QStringLiteral("Только просмотр: изменения доступны администратору этого ПК"));
	}
	if (m_changes.isEmpty() == false)
	{
		parts.append(QStringLiteral("Изменения: %1").arg(m_changes.size()));
		parts.append(QStringLiteral("будет применено к %1 ПК").arg(online));
		if (offline)
		{
			parts.append(QStringLiteral("без связи %1 — пропущены").arg(offline));
		}
	}
	else if (m_targets.isEmpty() == false)
	{
		parts.append(QStringLiteral("Изменений нет"));
	}
	if (m_manager.pendingApply())
	{
		parts.append(QStringLiteral("отправляется: %1").arg(m_manager.pendingApply()));
	}
	if (m_manager.queuedHeavy() > 0)
	{
		parts.append(QStringLiteral("в очереди: %1 (тяжёлые операции идут по %2 ПК)")
						 .arg(m_manager.queuedHeavy()).arg(RemoteSettingsManager::ParallelHeavy));
	}
	if (m_note.isEmpty() == false)
	{
		parts.append(m_note);
	}
	// профили и журнал: внизу только поясняющая строка, кнопок применения нет (как на макете)
	const auto informative = category() == QLatin1String("profiles") || category() == QLatin1String("history");
	if (category() == QLatin1String("profiles"))
	{
		parts = QStringList{QStringLiteral("Профиль применяется к %1 доступным ПК").arg(online)};
		if (m_note.isEmpty() == false)
		{
			parts.append(m_note);
		}
	}
	else if (category() == QLatin1String("history"))
	{
		parts = QStringList{QStringLiteral("История массовых операций")};
	}
	m_status->setText(parts.join(QStringLiteral(" · ")));
	m_apply->setVisible(informative == false);
	m_addToSet->setVisible(informative == false);
	m_apply->setText(m_targets.isEmpty() ? QStringLiteral("Применить") : QStringLiteral("Применить к %1 ПК").arg(online));
	m_apply->setEnabled(m_isAdministrator && m_changes.isEmpty() == false && m_targets.isEmpty() == false);
	m_revert->setVisible(m_changes.isEmpty() == false && informative == false);
	m_addToSet->setEnabled(m_changes.isEmpty() == false);
	m_scope->setVisible(std::any_of(m_changes.cbegin(), m_changes.cend(), [](const Change& change) { return change.user; }));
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
	if (id != QStringLiteral("history") && id != QStringLiteral("profiles"))
	{
		renderTabs(page);
	}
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
		QDateTime stale;
		QStringList failed;
		const auto answers = m_answers.value(id);
		for (const auto& item : std::as_const(m_targets))
		{
			const auto answer = answers.value(item->computer().hostName());
			if (answer.pending)
			{
				++pending;
				if (answer.data.isEmpty() == false && answer.at.isValid() && (stale.isValid() == false || answer.at < stale))
				{
					stale = answer.at;
				}
			}
			else if (answer.error.isEmpty() == false)
			{
				failed.append(item->computerName() + QStringLiteral(" — ") + answer.error);
			}
		}
		if (pending)
		{
			auto note = label(stale.isValid() ? QStringLiteral("Показаны прежние данные (%1), идёт обновление… осталось компьютеров: %2")
													.arg(stale.toString(QStringLiteral("HH:mm"))).arg(pending)
											  : QStringLiteral("Получение настроек… осталось компьютеров: %1").arg(pending), "muted");
			note->setObjectName(QStringLiteral("staleNote"));
			page->addWidget(note);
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
			if (id == QStringLiteral("restrictions"))
			{
				renderModes(page);
			}
			if (id == QStringLiteral("programs") && m_tabs.value(id) == 0 && m_search->text().trimmed().isEmpty())
			{
				renderShareInstall(page);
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
		if (hiddenByTab(group))
		{
			continue;
		}
		QVBoxLayout* rows = nullptr;
		QFrame* lastRow = nullptr;
		for (const auto& id : std::as_const(ids))
		{
			const auto list = items.value(id);
			const auto first = shape.value(id);
			if (first.value(QStringLiteral("group")).toString() != group)
			{
				continue;
			}
			const auto style = rowStyle(id);
			const auto matches = needle.isEmpty() || group.contains(needle, Qt::CaseInsensitive) ||
								 first.value(QStringLiteral("title")).toString().contains(needle, Qt::CaseInsensitive) ||
								 (style && (QString::fromUtf8(style->title).contains(needle, Qt::CaseInsensitive) ||
											QString::fromUtf8(style->note).contains(needle, Qt::CaseInsensitive)));
			if (matches == false)
			{
				continue;
			}
			if (rows == nullptr)
			{
				page->addWidget(label(group, "group"));
				auto holder = new QFrame;
				holder->setProperty("kind", QStringLiteral("rows"));
				holder->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
				rows = new QVBoxLayout(holder);
				rows->setContentsMargins(0, 0, 0, 0);
				rows->setSpacing(0);
				page->addWidget(holder);
			}
			auto frame = new QFrame;
			frame->setProperty("kind", QStringLiteral("row"));
			frame->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
			frame->setMinimumHeight(66);
			auto line = new QHBoxLayout(frame);
			line->setContentsMargins(16, 8, 16, 8);
			line->setSpacing(14);
			auto picture = new QLabel;
			picture->setPixmap(MapTheme::icon(rowIcon(id, section), MapTheme::Primary).pixmap(22, 22));
			picture->setFixedWidth(24);
			line->addWidget(picture, 0, Qt::AlignVCenter);
			auto body = new QVBoxLayout;
			line->addLayout(body, 1);
			if (list.isEmpty())
			{
				auto texts = new QVBoxLayout;
				texts->setSpacing(1);
				texts->addWidget(label(style ? QString::fromUtf8(style->title) : first.value(QStringLiteral("title")).toString(), "rowtitle"));
				if (style)
				{
					texts->addWidget(label(QString::fromUtf8(style->note), "muted"));
				}
				body->addLayout(texts);
				auto value = label(waiting(category()), "muted");
				value->setObjectName(id + QStringLiteral(".waiting"));
				line->addWidget(value, 0, Qt::AlignVCenter);
			}
			else
			{
				addRow(body, id, list);
			}
			rows->addWidget(frame);
			lastRow = frame;
		}
		if (lastRow)
		{
			lastRow->setProperty("last", true);
		}
	}
}



void RemoteSettingsDialog::addRow(QVBoxLayout* layout, const QString& id, const QList<Item>& items)
{
	QList<Item> good;
	QStringList problems;
	int deferred = 0;
	for (const auto& item : items)
	{
		const auto status = item.setting.value(QStringLiteral("status")).toString();
		if (status == QStringLiteral("ok"))
		{
			good.append(item);
		}
		else if (status == QStringLiteral("deferred"))
		{
			++deferred;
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
	// название и описание — как на макете; если для настройки нет своих слов, остаётся название из списка
	const auto style = rowStyle(id);
	auto heading = label(style ? QString::fromUtf8(style->title) : title, "rowtitle");
	heading->setObjectName(id + QStringLiteral(".title"));
	texts->addWidget(heading);
	if (style)
	{
		auto description = label(QString::fromUtf8(style->note), "muted");
		description->setObjectName(id + QStringLiteral(".desc"));
		texts->addWidget(description);
	}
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
	if (deferred > 0 && good.isEmpty())
	{
		notes.append(heavyNote(id));
	}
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
		auto holder = new QWidget;
		holder->setObjectName(id + QStringLiteral(".box"));
		auto line = new QHBoxLayout(holder);
		line->setContentsMargins(0, 0, 0, 0);
		line->setSpacing(10);
		auto toggle = new Switch;
		toggle->setObjectName(id);
		toggle->setChecked(value.toBool());
		toggle->setMixed(changed == false && mixed);
		auto caption = label(changed == false && mixed ? QStringLiteral("Разные") :
							 value.toBool() ? QStringLiteral("Включено") : QStringLiteral("Выключено"));
		caption->setWordWrap(false);
		line->addWidget(toggle);
		line->addWidget(caption, 1);
		connect(toggle, &QAbstractButton::clicked, this, [this, id, setting, note, mixed, caption](bool on) {
			caption->setText(on ? QStringLiteral("Включено") : QStringLiteral("Выключено"));
			setChange(id, setting, on, on ? QStringLiteral("включено") : QStringLiteral("выключено"), note,
					  mixed == false && setting.value(QStringLiteral("value")).toBool() == on);
		});
		editor = holder;
	}
	else if (type == QStringLiteral("choice"))
	{
		auto combo = new MapTheme::ComboBox;
		combo->setProperty("plainChevron", true);
		combo->setFixedWidth(240);
		if (changed == false && mixed)
		{
			combo->addItem(QStringLiteral("Разные значения"));
		}
		// схемы питания ПК преподавателя: выбранная создаётся на ПК, где её нет (PowerSchemes.h)
		QList<QJsonArray> sources;
		for (const auto& item : std::as_const(good))
		{
			sources.append(item.setting.value(QStringLiteral("options")).toArray());
		}
		if (id == QStringLiteral("power.scheme"))
		{
			sources.append(PowerSchemes::options());
		}
		for (const auto& options : std::as_const(sources))
		{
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
		edit->setFixedWidth(number ? 76 : 240);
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
		// колонка элемента — 240 px: списки и поля ровно в ряд, остальное прижато влево
		if (qobject_cast<QComboBox*>(editor) == nullptr)
		{
			editor->setMinimumWidth(240);
			editor->setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::Fixed);
		}
		row->addWidget(editor, 0, Qt::AlignVCenter);
	}

	if (isHeavyRow(id))
	{
		// долгое читается по кнопке, а не при открытии раздела
		auto holder = new QWidget;
		holder->setMinimumWidth(240);
		auto line = new QHBoxLayout(holder);
		line->setContentsMargins(0, 0, 0, 0);
		auto load = button(good.isEmpty() ? heavyButton(id) : QStringLiteral("Обновить"));
		load->setObjectName(id + QStringLiteral(".load"));
		load->setEnabled(loading(category()) == false);
		connect(load, &QPushButton::clicked, this, [this, id]() { loadDeep(category(), {id}); });
		line->addWidget(load);
		line->addStretch();
		row->addWidget(holder, 0, Qt::AlignVCenter);
	}

	if (type != QStringLiteral("action") && type != QStringLiteral("info"))
	{
		// плашка состояния: слово и значок, не только цвет; по щелчку — какие ПК чем отличаются
		QStringList offline;
		for (const auto& target : std::as_const(m_targets))
		{
			if (RemoteSettingsManager::isOnline(target) == false)
			{
				offline.append(target->computerName());
			}
		}
		// значения, которых меньше всего: «разные» — это ПК не с самым частым значением
		int majority = 0;
		for (const auto& value : std::as_const(values))
		{
			majority = qMax(majority, int(where.value(value).size()));
		}
		const auto differing = good.size() - majority;
		QString text;
		QString tone;
		Icon icon = Icon::CheckCircle;
		QStringList details;
		if (good.isEmpty())
		{
			text = QStringLiteral("Ошибка");
			tone = QStringLiteral("error");
			icon = Icon::Warning;
			details = problems;
		}
		else if (mixed)
		{
			text = QStringLiteral("Разные: %1 ПК").arg(differing);
			tone = QStringLiteral("warn");
			icon = Icon::Warning;
			for (const auto& value : std::as_const(values))
			{
				details.append(QStringLiteral("%1 — %2").arg(value, where.value(value).join(QStringLiteral(", "))));
			}
			details.append(problems);
		}
		else if (problems.isEmpty() == false)
		{
			text = QStringLiteral("Ответили не все: %1").arg(problems.size());
			tone = QStringLiteral("warn");
			icon = Icon::Warning;
			details = problems;
		}
		else if (offline.isEmpty() == false)
		{
			text = QStringLiteral("Одинаково · нет связи: %1").arg(offline.size());
			tone = QStringLiteral("ok");
		}
		else
		{
			text = QStringLiteral("Одинаково");
			tone = QStringLiteral("ok");
		}
		if (offline.isEmpty() == false && good.isEmpty() == false)
		{
			details.append(QStringLiteral("Нет связи (значение неизвестно): %1").arg(offline.join(QStringLiteral(", "))));
		}
		auto badge = new QPushButton(text);
		badge->setObjectName(id + QStringLiteral(".state"));
		badge->setProperty("tone", tone);
		badge->setFlat(true);
		badge->setCursor(details.isEmpty() ? Qt::ArrowCursor : Qt::PointingHandCursor);
		badge->setIcon(MapTheme::icon(icon, tone == QLatin1String("ok") ? MapTheme::SuccessText :
											 tone == QLatin1String("error") ? MapTheme::ErrorText : MapTheme::WarningText));
		badge->setIconSize({16, 16});
		badge->setAccessibleName(QStringLiteral("%1: %2").arg(title, text));
		badge->setToolTip(details.isEmpty() ? QString() : QStringLiteral("Нажмите, чтобы увидеть компьютеры"));
		if (details.isEmpty() == false)
		{
			connect(badge, &QPushButton::clicked, this, [this, title, details]() {
				QMessageBox::information(this, title, details.join(QStringLiteral("\n\n")));
			});
		}
		// колонка состояния — не уже 190 px, плашка прижата вправо
		auto column = new QWidget;
		column->setMinimumWidth(190);
		auto columnLayout = new QHBoxLayout(column);
		columnLayout->setContentsMargins(0, 0, 0, 0);
		columnLayout->addStretch();
		columnLayout->addWidget(badge);
		row->addWidget(column, 0, Qt::AlignVCenter);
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
							  setting.value(QStringLiteral("user")).toBool(), category(),
							  setting.value(QStringLiteral("danger")).toBool()});
	}
	const auto base = note->property("base").toString();
	note->setText(same ? base : (base.isEmpty() ? QString() : base + QLatin1Char('\n')) + QStringLiteral("● будет: ") + text);
	note->setVisible(note->text().isEmpty() == false);
	updateFooter();
}



bool RemoteSettingsDialog::hiddenByTab(const QString& group, const QString& table) const
{
	const auto tabs = tabsOf(category());
	if (tabs.isEmpty() || m_search->text().trimmed().isEmpty() == false)
	{
		return false;
	}
	const auto current = qBound(0, m_tabs.value(category()), int(tabs.size()) - 1);
	bool listed = false;
	for (int i = 0; i < tabs.size(); ++i)
	{
		const auto here = group.isEmpty() ? tabs.at(i).tables.contains(table) : tabs.at(i).groups.contains(group);
		if (here)
		{
			listed = true;
			if (i == current)
			{
				return false;
			}
		}
	}
	// чего нет ни на одной вкладке, видно всегда
	return listed;
}



void RemoteSettingsDialog::renderTabs(QVBoxLayout* page)
{
	const auto tabs = tabsOf(category());
	if (tabs.isEmpty() || m_search->text().trimmed().isEmpty() == false)
	{
		return;
	}
	const auto current = qBound(0, m_tabs.value(category()), int(tabs.size()) - 1);
	auto bar = new QHBoxLayout;
	bar->setSpacing(4);
	for (int i = 0; i < tabs.size(); ++i)
	{
		auto tab = new QPushButton(QString::fromUtf8(tabs.at(i).title));
		tab->setObjectName(QStringLiteral("panelTab.%1").arg(i));
		tab->setProperty("tab", true);
		tab->setProperty("current", i == current);
		tab->setFlat(true);
		tab->setCursor(Qt::PointingHandCursor);
		tab->setAccessibleName(QStringLiteral("Вкладка «%1»%2").arg(QString::fromUtf8(tabs.at(i).title),
																  i == current ? QStringLiteral(", выбрана") : QString()));
		connect(tab, &QPushButton::clicked, this, [this, i]() {
			m_tabs.insert(category(), i);
			scheduleRender();
		});
		bar->addWidget(tab);
	}
	bar->addStretch();
	page->addLayout(bar);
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
		int deferred = 0;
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
			if (object.value(QStringLiteral("status")).toString() == QStringLiteral("deferred"))
			{
				++found->deferred;
				continue;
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
		if (hiddenByTab({}, data.id))
		{
			continue;
		}
		auto layout = card(page, data.title);
		if (data.problems.isEmpty() == false)
		{
			layout->addWidget(label(data.problems.join(QLatin1Char('\n')), "error"));
		}
		// долгое читается по кнопке: пока никто не прочитан, вместо таблицы — пояснение и кнопка
		const auto heavy = isHeavyRow(data.id);
		const auto addLoad = [this, &data, layout](const QString& text) {
			auto load = button(text);
			load->setObjectName(data.id + QStringLiteral(".load"));
			load->setEnabled(loading(category()) == false);
			connect(load, &QPushButton::clicked, this, [this, id = data.id]() { loadDeep(category(), {id}); });
			auto line = new QHBoxLayout;
			line->addWidget(load);
			line->addStretch();
			layout->addLayout(line);
		};
		if (data.answered == 0 && data.deferred > 0)
		{
			layout->addWidget(label(heavyNote(data.id), "muted"));
			addLoad(heavyButton(data.id));
			continue;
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
		if (heavy)
		{
			addLoad(data.deferred > 0 ? QStringLiteral("Загрузить для остальных ПК") : QStringLiteral("Обновить"));
		}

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

	// отклонения от «Моего набора»: сколько ПК отличается
	int deviating = 0;
	for (const auto& target : std::as_const(m_targets))
	{
		const auto match = compare(target->computer().hostName(), saved);
		deviating += saved.isEmpty() == false && match.pending == false && match.error.isEmpty() &&
							 match.differences.isEmpty() == false
						 ? 1
						 : 0;
	}
	int online = 0;
	for (const auto& target : std::as_const(m_targets))
	{
		online += RemoteSettingsManager::isOnline(target) ? 1 : 0;
	}

	auto quick = rowsCard(page, QStringLiteral("Быстрые действия"));
	auto chooseProfile = button(QStringLiteral("Выбрать профиль"));
	chooseProfile->setObjectName(QStringLiteral("homeProfile"));
	connect(chooseProfile, &QPushButton::clicked, this, [this]() { showCategory(QStringLiteral("profiles")); });
	actionRow(quick, Icon::Layers, QStringLiteral("Применить профиль"), QStringLiteral("Готовый набор настроек на все выбранные ПК"), chooseProfile);
	auto checkUpdates = button(QStringLiteral("Проверить"));
	checkUpdates->setObjectName(QStringLiteral("homeUpdates"));
	connect(checkUpdates, &QPushButton::clicked, this, [this]() { showCategory(QStringLiteral("updates")); });
	actionRow(quick, Icon::Refresh, QStringLiteral("Проверить обновления"),
			  QStringLiteral("Windows на %1 доступных ПК").arg(online), checkUpdates);
	auto show = button(QStringLiteral("Показать"));
	show->setObjectName(QStringLiteral("homeDeviations"));
	connect(show, &QPushButton::clicked, this, [this]() {
		if (const auto view = m_scroll->widget() ? m_scroll->widget()->findChild<QWidget*>(QStringLiteral("homeTable")) : nullptr)
		{
			m_scroll->ensureWidgetVisible(view);
		}
	});
	actionRow(quick, Icon::Warning, QStringLiteral("Компьютеры с отклонениями"),
			  saved.isEmpty() ? QStringLiteral("«Мой набор» пуст: сравнивать пока не с чем")
							  : QStringLiteral("Настройки отличаются от «Моего набора»"),
			  show, saved.isEmpty() ? nullptr : stateBadge(deviating ? QStringLiteral("%1 ПК").arg(deviating) : QStringLiteral("Нет"),
														   deviating ? "warn" : "ok", deviating ? Icon::Warning : Icon::CheckCircle));
	finishRows(quick);

	auto now = rowsCard(page, QStringLiteral("Сейчас"));
	const auto& recent = m_manager.history();
	if (recent.isEmpty())
	{
		actionRow(now, Icon::CheckCircle, QStringLiteral("Пока ничего не применялось"),
				  QStringLiteral("Здесь появится последнее действие"));
	}
	else
	{
		const auto entry = recent.at(recent.size() - 1).toObject();
		auto details = button(QStringLiteral("Подробнее"));
		details->setObjectName(QStringLiteral("homeDetails"));
		connect(details, &QPushButton::clicked, this, [this]() { showCategory(QStringLiteral("history")); });
		actionRow(now, Icon::CheckCircle, entry.value(QStringLiteral("title")).toString(),
				  entry.value(QStringLiteral("time")).toString().replace(QLatin1Char('T'), QLatin1Char(' ')), details,
				  m_manager.pending() ? stateBadge(QStringLiteral("Ожидает %1 ПК").arg(m_manager.pending()), "neutral", Icon::Info) : nullptr);
	}
	QStringList kinds;
	for (const auto& value : saved)
	{
		const auto id = value.toObject().value(QStringLiteral("category")).toString();
		for (const auto& item : Categories)
		{
			if (id == QLatin1String(item.id) && kinds.contains(QString::fromUtf8(item.title)) == false)
			{
				kinds.append(QString::fromUtf8(item.title));
			}
		}
	}
	auto edit = button(QStringLiteral("Изменить"));
	edit->setObjectName(QStringLiteral("homeSet"));
	connect(edit, &QPushButton::clicked, this, [this]() {
		if (const auto view = m_scroll->widget() ? m_scroll->widget()->findChild<QWidget*>(QStringLiteral("savedSet")) : nullptr)
		{
			m_scroll->ensureWidgetVisible(view);
		}
	});
	actionRow(now, Icon::Gear, saved.isEmpty() ? SavedSet : QStringLiteral("%1: настроек %2").arg(SavedSet).arg(saved.size()),
			  saved.isEmpty() ? QStringLiteral("Пока пусто") : kinds.join(QStringLiteral(", ")), edit);
	finishRows(now);

	renderSavedSet(page);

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
	if (auto holder = qobject_cast<QWidget*>(layout->parent()))
	{
		holder->setObjectName(QStringLiteral("savedSet"));
	}
	if (saved.isEmpty())
	{
		layout->addWidget(label(QStringLiteral("Пока пусто. Откройте раздел, выберите настройки и нажмите «В мой набор»: они "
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
								{QStringLiteral("user"), it->user}, {QStringLiteral("category"), it->category},
								{QStringLiteral("danger"), it->danger}};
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
	// новому компьютеру набор нужен целиком, а не только тому, кто сейчас вошёл
	applySettings(SavedSet, RemoteSettingsManager::readProfile(SavedSet).value(QStringLiteral("settings")).toArray(),
				  QStringLiteral("all"));
}



void RemoteSettingsDialog::applySettings(const QString& name, const QJsonArray& saved, const QString& scope)
{
	if (mayChange() == false)
	{
		return;
	}
	QList<QJsonObject> settings;
	QStringList categories;
	for (const auto& value : saved)
	{
		settings.append(value.toObject());
		const auto category = value.toObject().value(QStringLiteral("category")).toString();
		if (category.isEmpty() == false && categories.contains(category) == false)
		{
			categories.append(category);
		}
	}
	// в старых наборах раздел не записан
	if (categories.isEmpty())
	{
		categories = ProfileCategories;
	}
	// сначала схема питания: таймауты пишутся уже в неё
	std::stable_sort(settings.begin(), settings.end(), [](const QJsonObject& a, const QJsonObject& b) {
		return PowerFirst.contains(a.value(QStringLiteral("id")).toString()) &&
			   PowerFirst.contains(b.value(QStringLiteral("id")).toString()) == false;
	});

	ComputerControlInterfaceList online;
	for (const auto& item : std::as_const(m_targets))
	{
		if (RemoteSettingsManager::isOnline(item))
		{
			online.append(item);
		}
	}
	// список изменений строится по текущим значениям: сначала они читаются
	bool ready = true;
	for (const auto& category : std::as_const(categories))
	{
		for (const auto& item : std::as_const(online))
		{
			const auto answers = m_answers.value(category);
			if (answers.contains(item->computer().hostName()) == false || answers.value(item->computer().hostName()).pending)
			{
				ready = false;
			}
		}
		if (ready == false)
		{
			load(category, false);
		}
	}
	if (ready == false)
	{
		scheduleRender();
		QMessageBox::information(this, windowTitle(), QStringLiteral("Читаю текущие значения компьютеров, чтобы показать, что изменится. "
																   "Повторите через несколько секунд."));
		return;
	}

	// что на каком компьютере отличается от «%name»
	const auto differs = [this](const ComputerControlInterface::Pointer& item, const QJsonObject& wanted) {
		const auto answers = m_answers.value(wanted.value(QStringLiteral("category")).toString());
		const auto answer = answers.value(item->computer().hostName());
		if (answer.error.isEmpty() == false)
		{
			return true;
		}
		const auto expected = wanted.value(QStringLiteral("value"));
		for (const auto& value : answer.data.value(QStringLiteral("settings")).toArray())
		{
			const auto actual = value.toObject();
			if (actual.value(QStringLiteral("id")) == wanted.value(QStringLiteral("id")))
			{
				return actual.value(QStringLiteral("status")).toString() != QStringLiteral("ok") ||
					   expected.toString().size() > 300 ||
					   plain(actual.value(QStringLiteral("value"))).compare(plain(expected), Qt::CaseInsensitive) != 0;
			}
		}
		return true;
	};

	QHash<QString, QJsonArray> changes;
	QStringList lines;
	bool user = false;
	bool danger = false;
	QSet<QString> used;
	for (const auto& item : std::as_const(online))
	{
		QJsonArray list;
		for (const auto& setting : std::as_const(settings))
		{
			if (differs(item, setting) == false)
			{
				continue;
			}
			list.append(QJsonObject{{QStringLiteral("id"), setting.value(QStringLiteral("id"))},
									{QStringLiteral("value"), setting.value(QStringLiteral("value"))},
									{QStringLiteral("title"), setting.value(QStringLiteral("title"))}});
			used.insert(setting.value(QStringLiteral("id")).toString());
		}
		if (list.isEmpty() == false)
		{
			changes.insert(item->computer().hostName(), list);
		}
	}
	for (const auto& item : std::as_const(m_targets))
	{
		// без связи значения неизвестны: полный список, он пропускается или откладывается
		if (RemoteSettingsManager::isOnline(item) == false)
		{
			QJsonArray list;
			for (const auto& setting : std::as_const(settings))
			{
				list.append(QJsonObject{{QStringLiteral("id"), setting.value(QStringLiteral("id"))},
										{QStringLiteral("value"), setting.value(QStringLiteral("value"))},
										{QStringLiteral("title"), setting.value(QStringLiteral("title"))}});
			}
			changes.insert(item->computer().hostName(), list);
		}
	}
	if (online.isEmpty() == false && used.isEmpty() && changes.size() == m_targets.size() - online.size())
	{
		QMessageBox::information(this, windowTitle(),
								 QStringLiteral("Все доступные компьютеры (%1) уже соответствуют «%2». Менять нечего.").arg(online.size()).arg(name));
		return;
	}
	for (const auto& setting : std::as_const(settings))
	{
		const auto id = setting.value(QStringLiteral("id")).toString();
		if (online.isEmpty() == false && used.contains(id) == false)
		{
			continue;
		}
		int count = 0;
		for (const auto& item : std::as_const(online))
		{
			count += differs(item, setting) ? 1 : 0;
		}
		lines.append(QStringLiteral("• %1: %2%3%4").arg(setting.value(QStringLiteral("title")).toString(),
														setting.value(QStringLiteral("shown")).toString(),
														setting.value(QStringLiteral("danger")).toBool() ? QStringLiteral(" ⚠") : QString(),
														online.isEmpty() ? QString() : QStringLiteral(" — изменится на %1 из %2 ПК").arg(count).arg(online.size())));
		user = user || setting.value(QStringLiteral("user")).toBool();
		danger = danger || setting.value(QStringLiteral("danger")).toBool();
	}
	if (lines.size() > 12)
	{
		const auto more = lines.size() - 12;
		lines = lines.mid(0, 12);
		lines.append(QStringLiteral("…и ещё %1").arg(more));
	}

	auto question = QStringLiteral("Применить «%1»?\n\n").arg(name) + lines.join(QLatin1Char('\n'));
	if (user)
	{
		question += QStringLiteral("\n\nЛичные настройки: %1").arg(scope == QLatin1String("all") ? QStringLiteral("все пользователи и новые")
																								 : m_scope->currentText().toLower());
	}
	if (danger)
	{
		question += QStringLiteral("\n\n⚠ Часть изменений меняет доступ к устройствам или удалённый вход. "
								   "Прежние значения запоминаются: «Восстановить прежние» вернёт их.");
	}
	send(changes, scope, question, danger);
}



void RemoteSettingsDialog::chooseTargets()
{
	QDialog dialog(this);
	dialog.setObjectName(QStringLiteral("panelChooser"));
	dialog.setWindowTitle(QStringLiteral("Выбор компьютеров"));
	dialog.resize(860, 540);
	// проверка mapcheck снимает это окно, не показывая его пользователю
	dialog.setAttribute(Qt::WA_DontShowOnScreen, qApp->property("panelOffscreen").toBool());
	dialog.setStyleSheet(MapTheme::resolve(QStringLiteral(
		"QFrame[kind=\"pc\"] { background: @Surface; border: 1px solid @Border; border-radius: 8px; }"
		"QFrame[kind=\"pc\"][offline=true] { background: @Neutral; }"
		"QFrame[kind=\"line\"] { background: @Border; border: none; min-height: 1px; max-height: 1px; }")));
	auto layout = new QVBoxLayout(&dialog);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(0);
	auto title = label(QStringLiteral("Выбор компьютеров"), "heading");
	title->setContentsMargins(24, 18, 24, 16);
	layout->addWidget(title);
	auto topLine = new QFrame;
	topLine->setProperty("kind", QStringLiteral("line"));
	layout->addWidget(topLine);
	auto content = new QVBoxLayout;
	content->setContentsMargins(24, 16, 24, 12);
	content->setSpacing(12);
	layout->addLayout(content, 1);

	const auto& all = m_master.allComputerControlInterfaces();
	// отмеченные: по номеру в общем списке, держатся при смене кабинета
	QSet<int> selected;
	for (int i = 0; i < all.size(); ++i)
	{
		if (m_targets.contains(all.at(i)))
		{
			selected.insert(i);
		}
	}
	const auto roomOf = [&all](int i) {
		const auto room = all.at(i)->computer().location();
		return room.isEmpty() ? QStringLiteral("Без кабинета") : room;
	};

	auto row = new QHBoxLayout;
	auto room = new MapTheme::ComboBox;
	room->setObjectName(QStringLiteral("panelChooserRoom"));
	room->setAccessibleName(QStringLiteral("Кабинет"));
	room->addItem(QStringLiteral("Все кабинеты"), QString{});
	QStringList rooms;
	for (int i = 0; i < all.size(); ++i)
	{
		if (rooms.contains(roomOf(i)) == false)
		{
			rooms.append(roomOf(i));
		}
	}
	rooms.sort();
	for (const auto& name : std::as_const(rooms))
	{
		room->addItem(name, name);
	}
	// если выбран один кабинет, он и открыт
	QStringList chosenRooms;
	for (const auto i : std::as_const(selected))
	{
		if (chosenRooms.contains(roomOf(i)) == false)
		{
			chosenRooms.append(roomOf(i));
		}
	}
	if (chosenRooms.size() == 1)
	{
		room->setCurrentIndex(room->findData(chosenRooms.first()));
	}
	auto selectAll = button(QStringLiteral("Выбрать все"));
	auto onlyOnline = button(QStringLiteral("Только онлайн"));
	auto clear = button(QStringLiteral("Снять выбор"));
	auto teachers = new MapTheme::CheckBox;
	teachers->setText(QStringLiteral("Показать компьютеры преподавателей"));
	row->addWidget(room);
	row->addWidget(selectAll);
	row->addWidget(onlyOnline);
	row->addWidget(clear);
	row->addStretch();
	row->addWidget(teachers);
	content->addLayout(row);

	auto scroll = new QScrollArea;
	scroll->setWidgetResizable(true);
	auto cells = new QWidget;
	cells->setObjectName(QStringLiteral("panelChooserCells"));
	auto grid = new QGridLayout(cells);
	grid->setSpacing(8);
	scroll->setWidget(cells);
	content->addWidget(scroll, 1);

	auto note = label(QStringLiteral("Компьютер преподавателя в список не входит."), "muted");
	content->addWidget(note);

	auto bottomLine = new QFrame;
	bottomLine->setProperty("kind", QStringLiteral("line"));
	layout->addWidget(bottomLine);
	auto buttons = new QHBoxLayout;
	buttons->setContentsMargins(24, 14, 24, 14);
	auto wake = button(QStringLiteral("Разбудить выключенные"), "link");
	auto cancel = button(QStringLiteral("Отмена"));
	auto accept = button(QStringLiteral("Выбрать"), "primary");
	accept->setObjectName(QStringLiteral("panelChooserAccept"));
	accept->setIcon(MapTheme::icon(Icon::Check, MapTheme::Surface));
	buttons->addWidget(wake);
	buttons->addStretch();
	buttons->addWidget(cancel);
	buttons->addWidget(accept);
	layout->addLayout(buttons);

	// компьютеры, которые сейчас показаны
	const auto shown = [&]() {
		QList<int> list;
		for (int i = 0; i < all.size(); ++i)
		{
			const auto matchesRoom = room->currentData().toString().isEmpty() || roomOf(i) == room->currentData().toString();
			const auto teacher = isTeacherComputer(all.at(i)->computerName());
			if (matchesRoom && (teacher == false || teachers->isChecked()))
			{
				list.append(i);
			}
		}
		return list;
	};
	const auto refreshAccept = [&]() {
		accept->setText(QStringLiteral("Выбрать %1 ПК").arg(selected.size()));
		accept->setEnabled(selected.isEmpty() == false);
	};
	std::function<void()> fill;
	fill = [&]() {
		title->setText(room->currentData().toString().isEmpty() ? QStringLiteral("Выбор компьютеров")
																: QStringLiteral("Выбор компьютеров · ") + room->currentData().toString());
		while (auto item = grid->takeAt(0))
		{
			delete item->widget();
			delete item;
		}
		int n = 0;
		for (const auto i : shown())
		{
			const auto online = RemoteSettingsManager::isOnline(all.at(i));
			// каждый ПК — карточка с рамкой; недоступный — серая
			auto card = new QFrame;
			card->setProperty("kind", QStringLiteral("pc"));
			card->setProperty("offline", online == false);
			auto cardLine = new QHBoxLayout(card);
			cardLine->setContentsMargins(12, 8, 12, 8);
			auto box = new MapTheme::CheckBox;
			box->setText(all.at(i)->computerName() + (online ? QString() : QStringLiteral(" · офлайн")));
			box->setChecked(selected.contains(i));
			box->setEnabled(true);
			if (online == false)
			{
				box->setStyleSheet(MapTheme::resolve(QStringLiteral("QCheckBox { color: @Disabled; }")));
			}
			cardLine->addWidget(box);
			connect(box, &QCheckBox::toggled, &dialog, [&, i](bool on) {
				if (on)
				{
					selected.insert(i);
				}
				else
				{
					selected.remove(i);
				}
				refreshAccept();
			});
			grid->addWidget(card, n / 4, n % 4);
			++n;
		}
		grid->setRowStretch(n / 4 + 1, 1);
		refreshAccept();
	};
	connect(room, &QComboBox::currentIndexChanged, &dialog, [&]() { fill(); });
	connect(teachers, &QCheckBox::toggled, &dialog, [&]() { fill(); });
	connect(selectAll, &QPushButton::clicked, &dialog, [&]() {
		for (const auto i : shown())
		{
			selected.insert(i);
		}
		fill();
	});
	connect(onlyOnline, &QPushButton::clicked, &dialog, [&]() {
		for (const auto i : shown())
		{
			if (RemoteSettingsManager::isOnline(all.at(i)))
			{
				selected.insert(i);
			}
			else
			{
				selected.remove(i);
			}
		}
		fill();
	});
	connect(clear, &QPushButton::clicked, &dialog, [&]() {
		selected.clear();
		fill();
	});

	const auto checked = [&]() {
		ComputerControlInterfaceList list;
		for (int i = 0; i < all.size(); ++i)
		{
			if (selected.contains(i))
			{
				list.append(all.at(i));
			}
		}
		return list;
	};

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

	fill();
	MapTheme::Scrim scrim(this);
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

	MapTheme::Scrim scrim(this);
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

	ComputerControlInterfaceList online;
	ComputerControlInterfaceList offline;
	QStringList names;
	QStringList offlineNames;
	for (auto it = changes.begin(); it != changes.end(); ++it)
	{
		const auto item = computer(it.key());
		if (item.isNull())
		{
			continue;
		}
		if (RemoteSettingsManager::isOnline(item))
		{
			online.append(item);
			names.append(item->computerName());
		}
		else
		{
			offline.append(item);
			offlineNames.append(item->computerName());
		}
	}
	if (online.isEmpty() && offline.isEmpty())
	{
		QMessageBox::warning(this, windowTitle(), QStringLiteral("Этих компьютеров нет в списке Veyon."));
		return false;
	}
	names.sort();
	offlineNames.sort();

	QMessageBox box(QMessageBox::Question, windowTitle(), question, QMessageBox::NoButton, this);
	box.setObjectName(QStringLiteral("panelConfirm"));
	box.setTextFormat(Qt::PlainText);
	auto details = online.isEmpty() ? QStringLiteral("Компьютеров со связью нет.") :
									  QStringLiteral("Компьютеры (%1): %2").arg(online.size()).arg(names.join(QStringLiteral(", ")));
	if (offline.isEmpty() == false)
	{
		details += QStringLiteral("\n\nНет связи, будут пропущены (%1): %2").arg(offline.size()).arg(offlineNames.join(QStringLiteral(", ")));
	}
	// тяжёлое для сети: предупреждение и порядок
	bool heavy = false;
	bool updates = false;
	for (const auto& item : std::as_const(online))
	{
		const auto list = changes.value(item->computer().hostName());
		for (const auto& change : list)
		{
			const auto id = change.toObject().value(QStringLiteral("id")).toString();
			heavy = heavy || RemoteSettingsManager::isHeavyId(id);
			updates = updates || id == QStringLiteral("upd.start");
		}
	}
	if (heavy)
	{
		details += QStringLiteral("\n\n") + (updates ? QStringLiteral("Обновления Windows скачиваются из интернета на каждом ПК и займут канал. ")
													   : QStringLiteral("Программы скачиваются из интернета на каждом ПК и займут канал. "));
		details += online.size() > RemoteSettingsManager::ParallelHeavy
					   ? QStringLiteral("Компьютеры пойдут по очереди: по %1 за раз%2.")
							 .arg(RemoteSettingsManager::ParallelHeavy)
							 .arg(updates ? QStringLiteral(", следующая группа через %1 мин").arg(RemoteSettingsManager::HeavyPauseMinutes) : QString{})
					   : QStringLiteral("Начнётся на всех выбранных ПК сразу.");
	}
	box.setInformativeText(details);
	auto accept = box.addButton(QStringLiteral("Применить"), destructive ? QMessageBox::DestructiveRole : QMessageBox::AcceptRole);
	accept->setObjectName(QStringLiteral("panelConfirmApply"));
	accept->setProperty("kind", destructive ? QStringLiteral("destructive") : QStringLiteral("primary"));
	box.addButton(QStringLiteral("Отмена"), QMessageBox::RejectRole);
	QCheckBox* later = nullptr;
	if (offline.isEmpty() == false)
	{
		// отложенное применение — только по явному выбору
		later = new MapTheme::CheckBox;
		later->setText(QStringLiteral("Недоступным (%1) выполнить, когда включатся (сутки)").arg(offline.size()));
		later->setChecked(false);
		box.setCheckBox(later);
	}
	MapTheme::Scrim scrim(this);
	box.exec();
	if (box.clickedButton() != accept)
	{
		return false;
	}

	const auto postpone = later && later->isChecked();
	m_batch = QUuid::createUuid();
	m_sent = changes;
	m_sentScope = scope;
	for (const auto& item : std::as_const(online))
	{
		m_manager.apply(item, changes.value(item->computer().hostName()), scope, m_batch);
	}
	for (const auto& item : std::as_const(offline))
	{
		const auto list = changes.value(item->computer().hostName());
		if (postpone)
		{
			m_manager.postpone(item, list, scope, 24);
		}
		else
		{
			// пропущенные видны в результате и повторяются кнопкой «Повторить неудачные»
			m_manager.recordSkipped(item, list, scope, m_batch);
		}
	}
	if (online.isEmpty() && postpone == false)
	{
		QMessageBox::information(this, windowTitle(), QStringLiteral("Нечего применять: у всех выбранных компьютеров нет связи. Пропуски записаны в журнал."));
		return false;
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
	bool danger = false;
	for (const auto& id : std::as_const(ids))
	{
		const auto change = m_changes.value(id);
		list.append(QJsonObject{{QStringLiteral("id"), id}, {QStringLiteral("value"), change.value},
								{QStringLiteral("title"), change.title}});
		lines.append(QStringLiteral("• %1: %2%3").arg(change.title, change.shown, change.danger ? QStringLiteral(" ⚠") : QString()));
		user = user || change.user;
		danger = danger || change.danger;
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

	if (danger)
	{
		question += QStringLiteral("\n\n⚠ Часть изменений меняет доступ к устройствам или удалённый вход. "
								   "Прежние значения запоминаются: «Восстановить прежние» вернёт их.");
	}
	if (send(changes, m_scope->currentData().toString(), question, danger))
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
	const auto needle = m_search->text().trimmed();
	const auto time = [](const QJsonObject& entry) {
		return entry.value(QStringLiteral("time")).toString().replace(QLatin1Char('T'), QLatin1Char(' '));
	};

	// задача - одна отправка (batch): название, когда, кто, на скольких ПК вышло и не вышло
	struct Task
	{
		QString batch, time, who;
		QStringList titles;
		QSet<QString> computers, failed;
		int ok = 0, errors = 0, reboot = 0;
	};
	QList<Task> tasks;
	QHash<QString, int> byBatch;
	for (int i = int(history.size()) - 1; i >= 0; --i)
	{
		const auto entry = history.at(i).toObject();
		const auto batch = entry.value(QStringLiteral("batch")).toString();
		if (byBatch.contains(batch) == false)
		{
			byBatch.insert(batch, int(tasks.size()));
			tasks.append({batch, time(entry), entry.value(QStringLiteral("who")).toString(), {}, {}, {}, 0, 0, 0});
		}
		auto& task = tasks[byBatch.value(batch)];
		const auto title = entry.value(QStringLiteral("title")).toString();
		if (task.titles.contains(title) == false)
		{
			task.titles.prepend(title); // записи идут с конца: так порядок - как отправляли
		}
		const auto name = entry.value(QStringLiteral("name")).toString();
		task.computers.insert(name);
		if (entry.value(QStringLiteral("ok")).toBool())
		{
			++task.ok;
		}
		else
		{
			++task.errors;
			task.failed.insert(name);
		}
		task.reboot += entry.value(QStringLiteral("reboot")).toBool() ? 1 : 0;
	}
	const auto taskTitle = [](const Task& task) {
		return task.titles.size() <= 2 ? task.titles.join(QStringLiteral(", "))
									   : QStringLiteral("%1, %2 и ещё %3").arg(task.titles.at(0), task.titles.at(1)).arg(task.titles.size() - 2);
	};
	const auto running = [this](const Task& task) { return task.batch == m_batch.toString() && m_manager.pendingApply() > 0; };
	const auto badge = [&running](const Task& task) {
		return task.errors > 0 ? stateBadge(QStringLiteral("Ошибки: %1 ПК").arg(task.failed.size()), "error", Icon::Error)
			   : running(task) ? stateBadge(QStringLiteral("Выполняется"), "neutral", Icon::Info)
							   : stateBadge(QStringLiteral("Выполнено"), "ok", Icon::CheckCircle);
	};

	if (m_historyBatch.isEmpty() == false && byBatch.contains(m_historyBatch) == false)
	{
		m_historyBatch.clear(); // задачу стёрли вместе с журналом
	}

	// --- одна задача: что и где применилось -------------------------------------------------------------------
	if (m_historyBatch.isEmpty() == false)
	{
		const auto& task = tasks.at(byBatch.value(m_historyBatch));
		auto head = card(page, taskTitle(task));
		auto back = button(QStringLiteral("← Все задачи"), "link");
		back->setObjectName(QStringLiteral("historyBack"));
		connect(back, &QPushButton::clicked, this, [this]() {
			m_historyBatch.clear();
			scheduleRender();
		});
		head->insertWidget(0, back, 0, Qt::AlignLeft);
		auto info = label(QStringLiteral("%1%2 · компьютеров: %3 · успешно: %4 · ошибок: %5%6%7")
							  .arg(task.time, task.who.isEmpty() ? QString() : QStringLiteral(" · ") + task.who)
							  .arg(task.computers.size()).arg(task.ok).arg(task.errors)
							  .arg(task.reboot ? QStringLiteral(" · нужна перезагрузка: %1").arg(task.reboot) : QString(),
								   running(task) ? QStringLiteral(" · ещё выполняется") : QString()));
		info->setObjectName(QStringLiteral("historySummary"));
		head->addWidget(info);
		auto line = new QHBoxLayout;
		auto retry = button(QStringLiteral("Повторить неудачные"));
		retry->setObjectName(QStringLiteral("historyRetry"));
		retry->setEnabled(task.errors > 0);
		auto restore = button(QStringLiteral("Вернуть прежние у выделенных"));
		restore->setObjectName(QStringLiteral("historyRestore"));
		line->addWidget(retry);
		line->addWidget(restore);
		line->addWidget(badge(task));
		line->addStretch();
		head->addLayout(line);

		auto layout = card(page, QStringLiteral("По компьютерам"));
		QList<int> rows;
		for (int i = int(history.size()) - 1; i >= 0; --i)
		{
			if (history.at(i).toObject().value(QStringLiteral("batch")).toString() == m_historyBatch)
			{
				rows.append(i);
			}
		}
		// сначала ошибки, потом по имени ПК: так сразу видно, где не вышло
		std::stable_sort(rows.begin(), rows.end(), [&history](int a, int b) {
			const auto x = history.at(a).toObject(), y = history.at(b).toObject();
			const auto okX = x.value(QStringLiteral("ok")).toBool(), okY = y.value(QStringLiteral("ok")).toBool();
			if (okX != okY)
			{
				return okY;
			}
			return x.value(QStringLiteral("name")).toString().localeAwareCompare(y.value(QStringLiteral("name")).toString()) < 0;
		});
		const QStringList columns{QStringLiteral("Компьютер"), QStringLiteral("Операция"), QStringLiteral("Результат"),
								  QStringLiteral("Было"), QStringLiteral("Стало"), QStringLiteral("Адрес")};
		auto view = table(columns, int(rows.size()));
		view->setObjectName(QStringLiteral("historyTable"));
		view->setFixedHeight(std::min(560, 64 + 38 * int(rows.size())));
		for (int row = 0; row < rows.size(); ++row)
		{
			const auto entry = history.at(rows.at(row)).toObject();
			setCell(view, row, 0, entry.value(QStringLiteral("name")).toString(), time(entry));
			setCell(view, row, 1, entry.value(QStringLiteral("title")).toString());
			const auto message = entry.value(QStringLiteral("message")).toString();
			setCell(view, row, 2, entry.value(QStringLiteral("ok")).toBool()
									  ? entry.value(QStringLiteral("reboot")).toBool() ? QStringLiteral("готово, после перезагрузки")
																					   : QStringLiteral("готово")
									  : QStringLiteral("ошибка: ") + message, message);
			setCell(view, row, 3, plain(entry.value(QStringLiteral("previous"))));
			setCell(view, row, 4, entry.value(QStringLiteral("key")).toString().isEmpty() ? plain(entry.value(QStringLiteral("value"))) : QString());
			setCell(view, row, 5, entry.value(QStringLiteral("host")).toString());
			view->item(row, 0)->setData(Qt::UserRole, rows.at(row));
			view->setRowHidden(row, needle.size() > 1 &&
										entry.value(QStringLiteral("name")).toString().contains(needle, Qt::CaseInsensitive) == false &&
										entry.value(QStringLiteral("title")).toString().contains(needle, Qt::CaseInsensitive) == false);
		}
		fitColumns(view, 260);
		layout->addWidget(view);

		const auto batch = m_historyBatch;
		connect(retry, &QPushButton::clicked, this, [this, batch]() { retryBatch(batch); });
		connect(restore, &QPushButton::clicked, this, [this, view]() {
			QList<int> picked;
			const auto selected = view->selectionModel()->selectedRows();
			for (const auto& index : selected)
			{
				picked.append(view->item(index.row(), 0)->data(Qt::UserRole).toInt());
			}
			if (picked.isEmpty())
			{
				QMessageBox::information(this, windowTitle(), QStringLiteral("Выделите строки: компьютеры, на которых вернуть прежнее."));
				return;
			}
			restorePrevious(picked);
		});
		return;
	}

	// --- список задач ---------------------------------------------------------------------------------------
	auto summary = card(page, QStringLiteral("Журнал"));
	summary->addWidget(label(tasks.isEmpty() ? QStringLiteral("Ещё ничего не отправлялось.")
											 : QStringLiteral("Каждая строка - одна отправка. «Открыть» показывает, что и на каком компьютере применилось. "
															  "Выполняется компьютеров: %1 · в очереди до включения: %2")
												   .arg(m_manager.pendingApply()).arg(m_manager.postponed().size()), "muted"));
	auto line = new QHBoxLayout;
	auto stop = button(QStringLiteral("Отменить неотправленные"));
	stop->setEnabled(m_manager.pendingApply() > 0);
	auto drop = button(QStringLiteral("Очистить очередь"));
	drop->setVisible(m_manager.postponed().isEmpty() == false);
	auto save = button(QStringLiteral("Экспорт в CSV…"));
	save->setObjectName(QStringLiteral("historyExport"));
	auto clear = button(QStringLiteral("Очистить журнал"), "link");
	for (auto item : {stop, drop, save})
	{
		line->addWidget(item);
	}
	line->addStretch();
	line->addWidget(clear);
	summary->addLayout(line);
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

	if (tasks.isEmpty())
	{
		return;
	}
	auto list = rowsCard(page, QStringLiteral("Задачи"));
	list->parentWidget()->setObjectName(QStringLiteral("historyOperations"));
	int shown = 0;
	for (const auto& task : std::as_const(tasks))
	{
		if (shown >= 150)
		{
			break;
		}
		if (needle.size() > 1 && task.titles.join(QLatin1Char(' ')).contains(needle, Qt::CaseInsensitive) == false &&
			std::none_of(task.computers.cbegin(), task.computers.cend(), [&needle](const QString& name) { return name.contains(needle, Qt::CaseInsensitive); }))
		{
			continue;
		}
		++shown;
		auto open = button(QStringLiteral("Открыть"));
		open->setObjectName(QStringLiteral("historyOpen"));
		const auto batch = task.batch;
		connect(open, &QPushButton::clicked, this, [this, batch]() {
			m_historyBatch = batch;
			scheduleRender();
		});
		actionRow(list, task.errors > 0 ? Icon::Warning : Icon::CheckCircle, taskTitle(task),
				  QStringLiteral("%1 · ПК: %2 · успешно %3%4").arg(task.time).arg(task.computers.size()).arg(task.ok)
					  .arg(task.errors ? QStringLiteral(", с ошибкой %1").arg(task.errors) : QString()),
				  open, badge(task));
	}
	finishRows(list);
}



void RemoteSettingsDialog::retryBatch(const QString& batch)
{
	if (batch == m_batch.toString())
	{
		retryFailed(); // текущая отправка: точно те же значения, что ушли
		return;
	}
	QHash<QString, QJsonArray> changes;
	QString scope = QStringLiteral("user");
	int skipped = 0;
	for (const auto& value : m_manager.history())
	{
		const auto entry = value.toObject();
		if (entry.value(QStringLiteral("batch")).toString() != batch || entry.value(QStringLiteral("ok")).toBool())
		{
			continue;
		}
		// картинка и пароль в журнал не пишутся: такое повторить отсюда нельзя
		if (entry.value(QStringLiteral("value")).toString() == QStringLiteral("(новая картинка)") ||
			entry.value(QStringLiteral("id")).toString().contains(QStringLiteral("password"), Qt::CaseInsensitive))
		{
			++skipped;
			continue;
		}
		scope = entry.value(QStringLiteral("scope")).toString();
		QJsonObject change{{QStringLiteral("id"), entry.value(QStringLiteral("id"))},
						   {QStringLiteral("value"), entry.value(QStringLiteral("value"))},
						   {QStringLiteral("title"), entry.value(QStringLiteral("title"))}};
		if (entry.value(QStringLiteral("key")).toString().isEmpty() == false)
		{
			change.insert(QStringLiteral("key"), entry.value(QStringLiteral("key")));
		}
		changes[entry.value(QStringLiteral("host")).toString()].append(change);
	}
	if (changes.isEmpty())
	{
		QMessageBox::information(this, windowTitle(), skipped ? QStringLiteral("Эти операции повторить из журнала нельзя (картинка или пароль): отправьте их заново.")
															  : QStringLiteral("Неудачных операций нет."));
		return;
	}
	send(changes, scope, QStringLiteral("Повторить неудачные операции этой задачи?"), false);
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
	const auto names = RemoteSettingsManager::profiles();
	const auto needle = m_search->text().trimmed();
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

	struct Action
	{
		QString text;
		const char* name;
		std::function<void()> run;
	};
	QList<Action> created;
	QList<Action> each;
	const auto add = [](QList<Action>& into, const QString& text, const char* name, auto handler) {
		into.append({text, name, handler});
	};

	add(created, QStringLiteral("Из выбранных изменений…"), "profileFromChanges", [this, askName, store]() {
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
										{QStringLiteral("user"), it->user}, {QStringLiteral("category"), it->category},
										{QStringLiteral("danger"), it->danger}});
		}
		store(name, {{QStringLiteral("settings"), settings}});
	});
	add(created, QStringLiteral("Снять с эталонного ПК…"), "profileCapture", [this]() { captureProfile(); });
	add(created, QStringLiteral("Импорт…"), "profileImport", [this, askName, store]() {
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
		if (profile.value(QStringLiteral("format")).toInt(1) > 1)
		{
			QMessageBox::warning(this, windowTitle(), QStringLiteral("Профиль сделан более новой версией программы и здесь не читается."));
			return;
		}
		const auto name = askName(QStringLiteral("Импорт профиля"), QFileInfo(path).completeBaseName());
		if (name.isEmpty() == false)
		{
			store(name, profile);
		}
	});

	add(each, QStringLiteral("Применить"), "profileApply", [this, selected]() {
		const auto name = selected();
		if (name.isEmpty() == false)
		{
			applyProfile(name);
		}
	});
	add(each, QStringLiteral("Проверить соответствие"), "profileCheck", [this, selected]() {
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
	add(each, QStringLiteral("Привязать к кабинету"), "profileBind", [this, selected, store]() {
		const auto name = selected();
		if (name.isEmpty() || m_targets.isEmpty())
		{
			return;
		}
		auto profile = RemoteSettingsManager::readProfile(name);
		profile.insert(QStringLiteral("room"), m_targets.first()->computer().location());
		store(name, profile);
	});
	add(each, QStringLiteral("Изменить…"), "profileEdit", [this, selected]() {
		const auto name = selected();
		if (name.isEmpty() == false)
		{
			editProfile(name);
		}
	});
	add(each, QStringLiteral("Копия"), "profileCopy", [selected, askName, store]() {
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
	add(each, QStringLiteral("Экспорт…"), "profileExport", [this, selected]() {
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
	add(each, QStringLiteral("Удалить"), "profileRemove", [this, selected]() {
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
	// панель над списком: «Создать профиль» с тремя способами
	auto bar = new QHBoxLayout;
	auto create = new MapTheme::MenuButton(QStringLiteral("Создать профиль     "));
	create->setObjectName(QStringLiteral("profileCreate"));
	create->setCursor(Qt::PointingHandCursor);
	create->setIcon(MapTheme::icon(Icon::Plus, MapTheme::TextPrimary));
	auto createMenu = new QMenu(create);
	for (const auto& action : std::as_const(created))
	{
		auto item = createMenu->addAction(action.text);
		item->setObjectName(QLatin1String(action.name));
		connect(item, &QAction::triggered, this, action.run);
	}
	create->setMenu(createMenu);
	bar->addWidget(create);
	bar->addStretch();
	page->addLayout(bar);

	auto rows = rowsCard(page, {});
	int shown = 0;
	for (const auto& name : names)
	{
		if (needle.isEmpty() == false && name.contains(needle, Qt::CaseInsensitive) == false)
		{
			continue;
		}
		const auto profile = RemoteSettingsManager::readProfile(name);
		const auto count = profile.value(QStringLiteral("settings")).toArray().size();
		const auto room = profile.value(QStringLiteral("room")).toString();
		auto holder = new QWidget;
		auto line = new QHBoxLayout(holder);
		line->setContentsMargins(0, 0, 0, 0);
		line->setSpacing(10);
		const auto pick = [this, name](std::function<void()> run) {
			return [this, name, run]() {
				m_selectedProfile = name;
				run();
			};
		};
		for (const auto wanted : {"profileEdit", "profileApply"})
		for (const auto& action : std::as_const(each))
		{
			if (QLatin1String(action.name) == QLatin1String(wanted))
			{
				const auto apply = QLatin1String(action.name) == QLatin1String("profileApply");
				auto item = button(action.text, apply ? "primary" : nullptr);
				item->setObjectName(QLatin1String(action.name));
				item->setProperty("profile", name);
				if (apply)
				{
					item->setIcon(MapTheme::icon(Icon::Check, QColor(Qt::white)));
					item->setText(QStringLiteral("Применить"));
				}
				else
				{
					item->setText(QStringLiteral("Изменить"));
				}
				connect(item, &QPushButton::clicked, this, pick(action.run));
				line->addWidget(item);
			}
		}
		auto more = new MapTheme::MenuButton(QStringLiteral("Ещё      "));
		more->setObjectName(QStringLiteral("profileMore"));
		more->setCursor(Qt::PointingHandCursor);
		more->setAccessibleName(QStringLiteral("Другие действия с профилем «%1»").arg(name));
		auto menu = new QMenu(more);
		for (const auto& action : std::as_const(each))
		{
			if (QLatin1String(action.name) != QLatin1String("profileEdit") && QLatin1String(action.name) != QLatin1String("profileApply"))
			{
				auto item = menu->addAction(action.text);
				item->setObjectName(QLatin1String(action.name));
				connect(item, &QAction::triggered, this, pick(action.run));
			}
		}
		more->setMenu(menu);
		line->addWidget(more);
		actionRow(rows, name == m_selectedProfile ? Icon::Doc : Icon::Layers, name,
				  QStringLiteral("%1 %2%3").arg(count)
					  .arg(count % 10 == 1 && count % 100 != 11 ? QStringLiteral("настройка")
						   : (count % 10 >= 2 && count % 10 <= 4 && (count % 100 < 12 || count % 100 > 14)) ? QStringLiteral("настройки")
																										   : QStringLiteral("настроек"))
					  .arg(room.isEmpty() ? QString() : QStringLiteral(" · ") + room),
				  holder);
		++shown;
	}
	if (shown == 0)
	{
		actionRow(rows, Icon::Doc, QStringLiteral("Профилей пока нет"),
				  QStringLiteral("Создайте из изменений, снимите с эталонного ПК или импортируйте файл"));
	}
	finishRows(rows);


	if (m_captureName.isEmpty() == false)
	{
		page->addWidget(label(QStringLiteral("Читаю настройки эталонного компьютера…"), "muted"));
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



void RemoteSettingsDialog::editProfile(const QString& name)
{
	auto profile = RemoteSettingsManager::readProfile(name);
	const auto settings = profile.value(QStringLiteral("settings")).toArray();
	QDialog dialog(this);
	dialog.setObjectName(QStringLiteral("profileEditor"));
	dialog.setWindowTitle(QStringLiteral("Изменить профиль"));
	dialog.resize(640, 520);
	auto layout = new QVBoxLayout(&dialog);
	layout->setContentsMargins(24, 20, 24, 16);
	layout->setSpacing(10);
	layout->addWidget(label(QStringLiteral("Изменить профиль"), "heading"));
	auto title = new QLineEdit(name);
	title->setObjectName(QStringLiteral("profileEditName"));
	title->setAccessibleName(QStringLiteral("Название профиля"));
	layout->addWidget(title);
	layout->addWidget(label(QStringLiteral("Снимите отметку с настройки, чтобы убрать её из профиля."), "muted"));
	auto list = new QListWidget;
	list->setObjectName(QStringLiteral("profileEditList"));
	for (const auto& value : settings)
	{
		const auto setting = value.toObject();
		auto item = new QListWidgetItem(QStringLiteral("%1: %2").arg(setting.value(QStringLiteral("title")).toString(),
																	 setting.value(QStringLiteral("shown")).toString()), list);
		item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
		item->setCheckState(Qt::Checked);
	}
	layout->addWidget(list, 1);
	auto buttons = new QHBoxLayout;
	buttons->addStretch();
	auto cancel = button(QStringLiteral("Отмена"));
	auto save = button(QStringLiteral("Сохранить"), "primary");
	save->setObjectName(QStringLiteral("profileEditSave"));
	buttons->addWidget(cancel);
	buttons->addWidget(save);
	layout->addLayout(buttons);
	connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
	connect(save, &QPushButton::clicked, &dialog, &QDialog::accept);
	MapTheme::Scrim scrim(this);
	if (dialog.exec() != QDialog::Accepted)
	{
		return;
	}
	QJsonArray left;
	for (int i = 0; i < list->count(); ++i)
	{
		if (list->item(i)->checkState() == Qt::Checked)
		{
			left.append(settings.at(i));
		}
	}
	const auto newName = title->text().trimmed();
	if (left.isEmpty() || newName.isEmpty())
	{
		QMessageBox::warning(this, windowTitle(), QStringLiteral("В профиле должны остаться название и хотя бы одна настройка."));
		return;
	}
	profile.insert(QStringLiteral("settings"), left);
	if (newName != name && RemoteSettingsManager::profiles().contains(newName))
	{
		QMessageBox::warning(this, windowTitle(), QStringLiteral("Профиль «%1» уже есть.").arg(newName));
		return;
	}
	if (RemoteSettingsManager::writeProfile(newName, profile) == false)
	{
		QMessageBox::warning(this, windowTitle(), QStringLiteral("Профиль не сохранён: проверьте название."));
		return;
	}
	if (newName != name)
	{
		RemoteSettingsManager::removeProfile(name);
	}
	m_selectedProfile = newName;
	scheduleRender();
}



// режимы урока: наборы значений для «Ограничений» и «Устройств»; сами ничего не отправляют
void RemoteSettingsDialog::applyMode(const QString& mode)
{
	struct Value {
		const char* id;
		QJsonValue free;
		QJsonValue lesson;
		QJsonValue exam;
	};
	static const QList<Value> values{
		{"lim.panel", false, true, true},	  {"lim.taskmgr", false, true, true}, {"lim.regedit", false, true, true},
		{"lim.cmd", false, true, true},		  {"lim.ps", false, true, true},	  {"lim.usbrun", false, true, true},
		{"lim.msi", false, true, true},		  {"dev.cd", false, false, true},
		{"dev.usb", QStringLiteral("allowed"), QStringLiteral("readonly"), QStringLiteral("denied")}};
	const auto known = catalog().value(QStringLiteral("settings")).toArray();
	const auto choiceText = [](const QString& key) {
		return key == QLatin1String("allowed") ? QStringLiteral("разрешены") :
			   key == QLatin1String("readonly") ? QStringLiteral("только чтение") : QStringLiteral("запрещены");
	};
	int count = 0;
	for (const auto& entry : values)
	{
		const auto value = mode == QLatin1String("free") ? entry.free : mode == QLatin1String("exam") ? entry.exam : entry.lesson;
		for (const auto& item : known)
		{
			const auto setting = item.toObject();
			if (setting.value(QStringLiteral("id")).toString() != QLatin1String(entry.id))
			{
				continue;
			}
			m_changes.insert(QString::fromLatin1(entry.id),
							 {value, setting.value(QStringLiteral("title")).toString(),
							  value.isString() ? choiceText(value.toString()) : value.toBool() ? QStringLiteral("включено") : QStringLiteral("выключено"),
							  false, setting.value(QStringLiteral("category")).toString(), setting.value(QStringLiteral("danger")).toBool()});
			++count;
		}
	}
	const auto name = mode == QLatin1String("free") ? QStringLiteral("Свободный") :
					  mode == QLatin1String("exam") ? QStringLiteral("Экзамен") : QStringLiteral("Учебный класс");
	m_note = QStringLiteral("Режим «%1»: готово %2 изменений, проверьте и нажмите «Применить»").arg(name).arg(count);
	scheduleRender();
	updateFooter();
	QTimer::singleShot(10000, this, [this]() {
		m_note.clear();
		updateFooter();
	});
}



void RemoteSettingsDialog::renderModes(QVBoxLayout* page)
{
	auto layout = card(page, QStringLiteral("Режим урока"));
	layout->addWidget(label(QStringLiteral("Выберите режим — настройки ниже подставятся, но на компьютеры ничего не уйдёт, "
										   "пока вы не нажмёте «Применить». Администраторов и службу Veyon режимы не ограничивают."), "muted"));
	auto line = new QHBoxLayout;
	const auto add = [this, line](const QString& text, const char* name, const QString& mode) {
		auto item = button(text);
		item->setObjectName(QLatin1String(name));
		item->setEnabled(m_isAdministrator);
		connect(item, &QPushButton::clicked, this, [this, mode]() { applyMode(mode); });
		line->addWidget(item);
	};
	add(QStringLiteral("Учебный класс"), "modeLesson", QStringLiteral("lesson"));
	add(QStringLiteral("Экзамен"), "modeExam", QStringLiteral("exam"));
	add(QStringLiteral("Свободный"), "modeFree", QStringLiteral("free"));
	line->addStretch();
	layout->addLayout(line);
}



void RemoteSettingsDialog::closeEvent(QCloseEvent* event)
{
	// установка идёт из временной папки: закрытие окна её оборвёт
	if (m_share && m_share->active() && m_manager.pendingInstalls() > 0)
	{
		if (MapTheme::confirmDestructive(this, windowTitle(),
										 QStringLiteral("Идёт установка из папки преподавателя (ПК: %1). Если закрыть окно, доступ к папке закроется "
														"и установка на этих ПК оборвётся. Закрыть?").arg(m_manager.pendingInstalls()),
										 QStringLiteral("Закрыть и оборвать")) == false)
		{
			event->ignore();
			return;
		}
	}
	else if (m_changes.isEmpty() == false)
	{
		if (MapTheme::confirmDestructive(this, windowTitle(),
										 QStringLiteral("Есть неотправленные изменения (%1). Закрыть окно и потерять их? "
														"Сохранить выбранные настройки можно кнопкой «В мой набор».").arg(m_changes.size()),
										 QStringLiteral("Закрыть без сохранения")) == false)
		{
			event->ignore();
			return;
		}
	}
	QDialog::closeEvent(event);
}



// способы запуска установщика: имя в списке, расширение файла (пусто - любое), параметры, пояснение под списком,
// visible - окна установщика на экране вошедшего пользователя (иначе без окон, в фоне); «Свои параметры» вводятся вручную.
// Порядок не менять: номера 0, 1, ShareInnoMode, ShareUpdateMode и последний (свои параметры) использует остальной код
struct ShareMode {
	const char* title;
	const char* extension;
	QStringList args;
	const char* about;
	bool visible = false;
};

static const QList<ShareMode>& shareModes()
{
	static const QList<ShareMode> modes{
		{"Файл .msi — установить без окон", ".msi", {"/qn", "/norestart"},
		 "Подходит почти для всех установщиков .msi: программа ставится сама, без окон и вопросов. ПК не перезагружается."},
		{"Программа .exe — установить без окон (подходит чаще всего)", ".exe", {"/S"},
		 "Подходит большинству программ: 7-Zip, VLC, Notepad++, Firefox, Python и другим. Если программа не появилась на ПК, "
		 "выберите «от Microsoft» или «запасной способ»."},
		{"Программа .exe от Microsoft — установить без окон", ".exe", {"/quiet", "/norestart"},
		 "Для программ Microsoft и многих других: Visual C++, .NET, Teams, SQL Server."},
		{"Программа .exe — без окон, запасной способ", ".exe", {"/silent", "/norestart"},
		 "Если первые два способа не сработали: так понимают тихую установку многие старые программы."},
		{"Microsoft Office — по файлу настройки configuration.xml", ".exe", {"/configure", "configuration.xml"},
		 "В выбранной папке должны лежать setup.exe и configuration.xml (Office Deployment Tool). Скачивание Office займёт время."},
		{"Программа на Inno Setup — установить без окон", ".exe", {"/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART"},
		 "Выбирается сам, если установщик сделан на Inno Setup: ставится без окон и вопросов, ПК не перезагружается."},
		{"Обновление Veyon CCU — без окон", ".exe", {"/S", "/UPDATEONLY"},
		 "Обновляет Veyon CCU там, где он уже стоит. ПК без Veyon пропускаются."},
		{"Программа на Inno Setup — с окном установки на экране ПК", ".exe", {"/SILENT", "/SUPPRESSMSGBOXES", "/NORESTART"},
		 "Ставится сама, без вопросов, но на экране ПК видно окно с ходом установки. На ПК должен быть выполнен вход.", true},
		{"Любая программа — обычная установка с окнами на экране ПК", "", {},
		 "На экране ПК открывается обычное окно установки, как при двойном щелчке по файлу, но с правами администратора: "
		 "«Далее» нажимает студент или вы через «Управление». На ПК должен быть выполнен вход. Не оставляйте окно без присмотра — "
		 "у него права администратора.", true},
		{"Свои параметры запуска (для опытных)", "", {},
		 "Впишите параметры тихой установки из инструкции к программе. Если они неверные, установщик может ждать нажатия "
		 "на ПК, где его никто не видит, — тогда установка закончится по времени."},
	};
	return modes;
}

// номера способов, на которые опирается остальной код (ShareUpdateMode объявлен выше, у includes)
static int shareCustomMode() { return shareModes().size() - 1; }



// установщик, собранный Inno Setup: ключ /S он не понимает (окно открылось бы на ПК невидимым и ждало бы вечно), нужны свои
static bool isInnoSetup(const QString& path)
{
	QFile file(path);
	if (path.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive) == false || file.open(QIODevice::ReadOnly) == false)
	{
		return false;
	}
	const auto head = file.read(2 * 1024 * 1024);
	return head.contains("JR.Inno.Setup") || head.contains("Inno Setup Setup Data");
}



void RemoteSettingsDialog::renderShareInstall(QVBoxLayout* page)
{
	auto layout = card(page, m_shareUpdate ? QStringLiteral("Обновить Veyon на выбранных ПК") : QStringLiteral("Установить программу на выбранные ПК"));
	layout->addWidget(label(QStringLiteral("Установщик не копируется на ученические ПК: на время установки на этом ПК открывается папка "
										   "только на чтение (под временной записью), ПК запускают установщик прямо из неё, а после "
										   "окончания доступ закрывается. Нужен запрос UAC и включённый ПК преподавателя."), "muted"));
	if (m_shareUpdate)
	{
		layout->addWidget(label(QStringLiteral("Обновление Veyon: ПК запустит установщик отдельной задачей и перезапустит службу Veyon, около минуты "
											   "он не будет отвечать. Папка останется открытой ещё 3 минуты после отправки."), "muted"));
	}

	if (m_share->active() == false && ShareHost::hasLeftovers())
	{
		auto warning = label(QStringLiteral("От прошлой установки осталась открытая папка или временная запись."), "error");
		layout->addWidget(warning);
		auto clean = button(QStringLiteral("Закрыть остатки"));
		clean->setObjectName(QStringLiteral("shareCleanup"));
		connect(clean, &QPushButton::clicked, this, [this]() {
			m_shareStatus = QStringLiteral("Убираю остатки…");
			m_share->cleanupLeftovers();
			scheduleRender();
		});
		layout->addWidget(clean, 0, Qt::AlignLeft);
	}

	const auto busy = m_share->active();
	auto folderLine = new QHBoxLayout;
	auto folder = new QLineEdit(m_shareFolder);
	folder->setObjectName(QStringLiteral("shareFolder"));
	folder->setPlaceholderText(QStringLiteral("Папка с установщиком на этом ПК"));
	folder->setReadOnly(true);
	folder->setAccessibleName(QStringLiteral("Папка с установщиком"));
	auto choose = button(QStringLiteral("Выбрать папку…"));
	choose->setObjectName(QStringLiteral("shareChoose"));
	choose->setEnabled(busy == false);
	folderLine->addWidget(folder, 1);
	folderLine->addWidget(choose);
	layout->addLayout(folderLine);

	auto fileLine = new QHBoxLayout;
	auto file = new MapTheme::ComboBox;
	file->setObjectName(QStringLiteral("shareFile"));
	file->setAccessibleName(QStringLiteral("Файл установщика"));
	file->setMinimumWidth(320);
	file->setEnabled(busy == false);
	if (m_shareFolder.isEmpty() == false)
	{
		const auto files = QDir(m_shareFolder).entryList({QStringLiteral("*.exe"), QStringLiteral("*.msi")}, QDir::Files, QDir::Name);
		for (const auto& name : files)
		{
			file->addItem(name);
		}
		file->setCurrentIndex(qMax(0, file->findText(m_shareFile)));
	}
	auto mode = new MapTheme::ComboBox;
	mode->setObjectName(QStringLiteral("shareMode"));
	mode->setAccessibleName(QStringLiteral("Как устанавливать"));
	mode->setEnabled(busy == false && m_shareUpdate == false);
	// при обновлении Veyon способ один, при обычной установке «Обновление Veyon» в списке не показывается;
	// в данных пункта — его номер в shareModes()
	for (int i = 0; i < shareModes().size(); ++i)
	{
		if (m_shareUpdate ? i == ShareUpdateMode : i != ShareUpdateMode)
		{
			mode->addItem(QString::fromUtf8(shareModes().at(i).title), i);
		}
	}
	mode->setCurrentIndex(qMax(0, mode->findData(m_shareMode)));
	m_shareMode = mode->currentData().toInt();
	fileLine->addWidget(file, 1);
	fileLine->addWidget(mode);
	layout->addLayout(fileLine);

	auto args = new QLineEdit(m_shareArgs);
	args->setObjectName(QStringLiteral("shareArgs"));
	args->setPlaceholderText(QStringLiteral("Параметры тихой установки (буквы, цифры, пробел и / - = . : , \\)"));
	args->setAccessibleName(QStringLiteral("Свои параметры установки"));
	args->setVisible(m_shareMode == shareCustomMode());
	args->setEnabled(busy == false);
	layout->addWidget(args);
	// что делает выбранный способ
	auto about = label(QString::fromUtf8(shareModes().at(m_shareMode).about), "muted");
	about->setObjectName(QStringLiteral("shareModeAbout"));
	layout->addWidget(about);

	connect(choose, &QPushButton::clicked, this, [this]() {
		const auto path = QFileDialog::getExistingDirectory(this, QStringLiteral("Папка с установщиком"), m_shareFolder);
		if (path.isEmpty() == false)
		{
			m_shareFolder = path;
			m_shareFile.clear();
			scheduleRender();
		}
	});
	connect(file, &QComboBox::currentTextChanged, this, [this, mode](const QString& name) {
		m_shareFile = name;
		// способ подбирается по файлу: MSI, Inno Setup или обычный EXE; выбранные вручную Office и «Свои параметры» не трогаются
		const auto isMsi = name.endsWith(QStringLiteral(".msi"), Qt::CaseInsensitive);
		const auto inno = isMsi == false && isInnoSetup(m_shareFolder + QLatin1Char('/') + name);
		const auto wanted = isMsi ? 0 : inno ? ShareInnoMode : 1;
		const auto current = m_shareMode;
		const auto automatic = current == 0 || current == 1 || current == ShareInnoMode;
		const auto wrongType = shareModes().at(current).extension != QByteArray() &&
							   QByteArray(shareModes().at(current).extension) != (isMsi ? ".msi" : ".exe");
		if (wrongType || (automatic && current != wanted))
		{
			mode->setCurrentIndex(qMax(0, mode->findData(wanted)));
		}
	});
	connect(mode, &QComboBox::currentIndexChanged, this, [this, args, mode, about](int index) {
		m_shareMode = mode->itemData(index).toInt();
		about->setText(QString::fromUtf8(shareModes().at(m_shareMode).about));
		args->setVisible(m_shareMode == shareCustomMode());
	});
	connect(args, &QLineEdit::textChanged, this, [this](const QString& text) { m_shareArgs = text; });
	// список заполнен до подключения сигнала: без этого единственный файл папки не запоминался
	// (и способ тихой установки не подбирался по его расширению), пока его не переключат руками
	if (file->count() > 0 && m_shareFile != file->currentText())
	{
		Q_EMIT file->currentTextChanged(file->currentText());
	}

	auto actions = new QHBoxLayout;
	int online = 0;
	for (const auto& item : std::as_const(m_targets))
	{
		online += RemoteSettingsManager::isOnline(item) ? 1 : 0;
	}
	auto start = button((m_shareUpdate ? QStringLiteral("Обновить на %1 ПК") : QStringLiteral("Установить на %1 ПК")).arg(online), "primary");
	start->setObjectName(QStringLiteral("shareStart"));
	start->setEnabled(m_isAdministrator && busy == false && online > 0 && m_shareFolder.isEmpty() == false && file->count() > 0);
	connect(start, &QPushButton::clicked, this, &RemoteSettingsDialog::startShareInstall);
	actions->addWidget(start);

	auto cancel = button(QStringLiteral("Отменить ожидающие"));
	cancel->setObjectName(QStringLiteral("shareCancel"));
	cancel->setVisible(busy && m_manager.pendingInstalls() > 0);
	cancel->setToolTip(QStringLiteral("Не начатые установки отменяются, идущие заканчиваются, затем доступ закрывается"));
	connect(cancel, &QPushButton::clicked, this, [this]() {
		m_manager.cancelPending();
		shareProgress();
	});
	actions->addWidget(cancel);

	auto close = button(QStringLiteral("Закрыть доступ сейчас"), "destructive");
	close->setObjectName(QStringLiteral("shareStop"));
	close->setVisible(busy);
	connect(close, &QPushButton::clicked, this, [this]() {
		if (m_manager.pendingInstalls() == 0 ||
			MapTheme::confirmDestructive(this, windowTitle(),
										 QStringLiteral("Идущие установки (ПК: %1) оборвутся. Закрыть доступ сейчас?").arg(m_manager.pendingInstalls()),
										 QStringLiteral("Закрыть доступ")))
		{
			m_share->stop();
			m_shareStatus = QStringLiteral("Закрываю доступ…");
			scheduleRender();
		}
	});
	actions->addWidget(close);
	actions->addStretch();
	layout->addLayout(actions);

	auto status = label(busy && m_shareStatus.isEmpty() ? QStringLiteral("Папка открыта.") : m_shareStatus, "muted");
	status->setObjectName(QStringLiteral("shareStatus"));
	status->setWordWrap(true);
	layout->addWidget(status);
}



void RemoteSettingsDialog::shareProgress()
{
	if (m_share == nullptr || m_share->active() == false || m_shareSent == false)
	{
		return;
	}
	const auto pending = m_manager.pendingInstalls();
	// обновление Veyon на ПК запускается и сразу отвечает: когда ответили все, папку держим открытой ещё 3 минуты,
	// пока установщики на ПК читают свой файл (отсчёт — от последнего ответа, а не от начала)
	if (pending == 0 && m_shareUpdate && m_shareHoldUntil.isValid() == false && m_shareSent)
	{
		m_shareHoldUntil = QDateTime::currentDateTime().addSecs(3 * 60);
	}
	if (pending == 0 && m_shareHoldUntil.isValid() && QDateTime::currentDateTime() < m_shareHoldUntil)
	{
		// обновление Veyon уже запущено на ПК отдельной задачей, но установщик ещё читает файл из папки
		const auto left = (QDateTime::currentDateTime().secsTo(m_shareHoldUntil) + 59) / 60;
		m_shareStatus = QStringLiteral("Обновление запущено на ПК. Папка закроется через %1 мин. Не выключайте этот ПК.").arg(left);
		QTimer::singleShot(15000, this, &RemoteSettingsDialog::shareProgress);
		if (category() == QStringLiteral("programs"))
		{
			scheduleRender();
		}
		return;
	}
	if (pending == 0)
	{
		m_shareHoldUntil = QDateTime();
		// все закончили или отменены: доступ закрывается сам
		m_shareSent = false;
		m_shareStatus = QStringLiteral("Установка закончилась, закрываю доступ…");
		m_share->stop();
	}
	else
	{
		m_shareStatus = QStringLiteral("Идёт установка: осталось ПК — %1. Не выключайте этот ПК.").arg(pending);
	}
	if (category() == QStringLiteral("programs"))
	{
		scheduleRender();
	}
}



void RemoteSettingsDialog::startShareInstall()
{
	if (mayChange() == false || m_share->active())
	{
		return;
	}
	const auto& mode = shareModes().at(m_shareMode);
	if (m_shareFolder.isEmpty() || m_shareFile.isEmpty() || QFileInfo(m_shareFolder + QLatin1Char('/') + m_shareFile).isFile() == false)
	{
		QMessageBox::information(this, windowTitle(), QStringLiteral("Выберите папку и файл установщика."));
		return;
	}
	const auto isMsi = m_shareFile.endsWith(QStringLiteral(".msi"), Qt::CaseInsensitive);
	if (mode.extension != QByteArray() && QByteArray(mode.extension) != (isMsi ? ".msi" : ".exe"))
	{
		QMessageBox::information(this, windowTitle(), QStringLiteral("Способ «%1» не подходит к файлу %2.").arg(QString::fromUtf8(mode.title), m_shareFile));
		return;
	}
	QStringList args = mode.args;
	if (m_shareMode == shareCustomMode())
	{
		static const QRegularExpression allowed(QStringLiteral("^[\\w .:/=,\\\\+@()-]{0,200}$"));
		args = m_shareArgs.trimmed().isEmpty() ? QStringList{} : m_shareArgs.trimmed().split(QLatin1Char(' '), Qt::SkipEmptyParts);
		for (const auto& item : std::as_const(args))
		{
			if (allowed.match(item).hasMatch() == false)
			{
				QMessageBox::warning(this, windowTitle(), QStringLiteral("В параметрах есть недопустимые символы: %1").arg(item));
				return;
			}
		}
	}

	ComputerControlInterfaceList online;
	QStringList onlineNames;
	QStringList offlineNames;
	ComputerControlInterfaceList offline;
	for (const auto& item : std::as_const(m_targets))
	{
		if (RemoteSettingsManager::isOnline(item))
		{
			online.append(item);
			onlineNames.append(item->computerName());
		}
		else
		{
			offline.append(item);
			offlineNames.append(item->computerName());
		}
	}
	if (online.isEmpty())
	{
		QMessageBox::information(this, windowTitle(), QStringLiteral("Нет компьютеров в сети."));
		return;
	}

	// хеш файла: ПК сверяют его до запуска (файлы больше 500 МБ проверяются цифровой подписью)
	QString hash;
	const auto path = m_shareFolder + QLatin1Char('/') + m_shareFile;
	QFile installer(path);
	if (installer.size() <= 500LL * 1024 * 1024 && installer.open(QIODevice::ReadOnly))
	{
		QCryptographicHash sum(QCryptographicHash::Sha256);
		while (installer.atEnd() == false)
		{
			sum.addData(installer.read(8 * 1024 * 1024));
		}
		hash = QString::fromLatin1(sum.result().toHex());
	}

	QMessageBox box(QMessageBox::Question, windowTitle(),
					QStringLiteral("Установить «%1» на %2 ПК из папки на этом компьютере?").arg(m_shareFile).arg(online.size()), QMessageBox::NoButton, this);
	box.setObjectName(QStringLiteral("shareConfirm"));
	box.setTextFormat(Qt::PlainText);
	QString details = QStringLiteral("Параметры: %1\n\nКомпьютеры (%2): %3")
						  .arg(args.isEmpty() ? QStringLiteral("без параметров") : args.join(QLatin1Char(' ')))
						  .arg(online.size()).arg(onlineNames.join(QStringLiteral(", ")));
	if (offline.isEmpty() == false)
	{
		details += QStringLiteral("\n\nНет связи, будут пропущены (%1): %2").arg(offline.size()).arg(offlineNames.join(QStringLiteral(", ")));
	}
	details += online.size() > RemoteSettingsManager::ParallelHeavy
				   ? QStringLiteral("\n\nУстановщик на диски ПК не копируется, он запускается с этого компьютера по локальной сети. ПК пойдут по очереди: по %1 за раз.").arg(RemoteSettingsManager::ParallelHeavy)
				   : QStringLiteral("\n\nУстановщик на диски ПК не копируется, он запускается с этого компьютера по локальной сети на всех выбранных ПК сразу.");
	details += QStringLiteral("\n\nНа этом ПК временно откроется папка «%1» только на чтение (порт 445 для сети кабинета) и временная учётная запись. "
							  "После установки всё закроется автоматически. Понадобится подтверждение UAC. ПК перезагружаться сами не будут.")
				   .arg(QDir::toNativeSeparators(m_shareFolder));
	box.setInformativeText(details);
	auto accept = box.addButton(QStringLiteral("Начать установку"), QMessageBox::AcceptRole);
	accept->setObjectName(QStringLiteral("shareConfirmApply"));
	accept->setProperty("kind", QStringLiteral("primary"));
	box.addButton(QStringLiteral("Отмена"), QMessageBox::RejectRole);
	MapTheme::Scrim scrim(this);
	box.exec();
	if (box.clickedButton() != accept)
	{
		return;
	}

	m_shareStatus = QStringLiteral("Открываю папку… подтвердите запрос UAC.");
	m_shareSent = false;
	// когда папка открыта, установка уходит на все ПК из списка
	auto connection = std::make_shared<QMetaObject::Connection>();
	*connection = connect(m_share, &ShareHost::ready, this, [this, connection, online, offline, args, hash](const ShareHost::Info& info) {
		disconnect(*connection);
		const auto batch = QUuid::createUuid();
		// сначала имя ПК преподавателя (IP в сети кабинета меняются), адреса — запасные
		QJsonArray servers;
		QStringList seen;
		for (const auto& address : QStringList{info.computer} + info.addresses)
		{
			if (address.isEmpty() == false && seen.contains(address, Qt::CaseInsensitive) == false)
			{
				seen.append(address);
				servers.append(address);
			}
		}
		QJsonArray list;
		for (const auto& item : args)
		{
			list.append(item);
		}
		const QJsonObject params{{QStringLiteral("servers"), servers}, {QStringLiteral("share"), info.share}, {QStringLiteral("user"), info.user},
								 {QStringLiteral("file"), m_shareFile}, {QStringLiteral("args"), list}, {QStringLiteral("sha256"), hash},
								 {QStringLiteral("detach"), m_shareUpdate}, {QStringLiteral("visible"), shareModes().at(m_shareMode).visible}};
		for (const auto& item : online)
		{
			m_manager.installFromShare(item, params, info.password, batch);
		}
		for (const auto& item : offline)
		{
			m_manager.recordSkipped(item,
									QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("prog.fromShare")},
														   {QStringLiteral("title"), QStringLiteral("Установка «%1» из папки преподавателя").arg(m_shareFile)}}},
									QStringLiteral("all"), batch);
		}
		m_shareSent = true;
		m_shareHoldUntil = QDateTime();
		m_shareStatus = QStringLiteral("Папка открыта, установка отправлена на ПК: %1.").arg(online.size());
		scheduleRender();
	});
	m_share->start(m_shareFolder);
	scheduleRender();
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
	// неотправленные изменения в панели профилем не затираются: он применяется отдельно
	applySettings(name, RemoteSettingsManager::readProfile(name).value(QStringLiteral("settings")).toArray(),
				  m_scope->currentData().toString());
}
