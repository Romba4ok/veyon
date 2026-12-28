// SPDX-License-Identifier: GPL-2.0-or-later

#include <QAction>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QDrag>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QImageReader>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QSlider>
#include <QUuid>
#include <QVBoxLayout>
#include <QWidgetAction>

#include <QJsonArray>
#include <QJsonObject>
#include <QDateTime>
#include "BoardRegistry.h"
#include "BoardAdopt.h"
#include "BoardHost.h"
#include "BoardScreenDialog.h"
#include "SharedPlan.h"
#include "CommandBar.h"
#include "Filesystem.h"
#include "FloorCanvas.h"
#include "MapTheme.h"
#include "MapWidget.h"
#include "CastSourcePicker.h"
#include "OwnComputers.h"
#include "RoomCanvas.h"
#include "UserConfig.h"
#include "VeyonConfiguration.h"
#include "VeyonMaster.h"


using MapTheme::CheckBox;
using MapTheme::ComboBox;
using MapTheme::MenuButton;
using MapTheme::Icon;
using MapTheme::setPicture;

static constexpr int PanelWidth = 280;


static QString computerCount(int count)
{
	const auto last = count % 10, lastTwo = count % 100;
	const auto word = last == 1 && lastTwo != 11 ? QStringLiteral("компьютер") :
					  last >= 2 && last <= 4 && (lastTwo < 12 || lastTwo > 14) ? QStringLiteral("компьютера") :
																				QStringLiteral("компьютеров");
	return QStringLiteral("%1 %2").arg(count).arg(word);
}


static QLabel* label(const QString& text, const char* kind = nullptr)
{
	auto widget = new QLabel(text);
	widget->setWordWrap(false);
	if (kind)
	{
		widget->setProperty("kind", QLatin1String(kind));
	}
	return widget;
}


static QPushButton* button(const QString& text, const char* name, const char* kind = nullptr)
{
	auto widget = new QPushButton(text);
	widget->setObjectName(QLatin1String(name));
	widget->setCursor(Qt::PointingHandCursor);
	widget->setIconSize({20, 20});
	widget->setAutoDefault(false);
	if (kind)
	{
		widget->setProperty("kind", QLatin1String(kind));
	}
	return widget;
}


// пустая строка — переименование отменено
static QString askFloorName(QWidget* parent, const QString& current, bool creating = false)
{
	QDialog dialog(parent);
	dialog.setObjectName(QStringLiteral("textInputDialog"));
	dialog.setWindowTitle(creating ? QStringLiteral("Новый этаж") : QStringLiteral("Переименовать этаж"));
	dialog.setMinimumWidth(410);
	auto layout = new QVBoxLayout(&dialog);
	layout->setContentsMargins(20, 18, 20, 18);
	layout->setSpacing(14);
	auto band = new MapTheme::HeaderBand;
	auto head = new QHBoxLayout(band);
	head->setContentsMargins(0, 0, 0, 0);
	auto mark = new QLabel;
	mark->setPixmap(MapTheme::badge(MapTheme::Icon::Layers, MapTheme::PrimaryPressed, MapTheme::PrimaryLight));
	head->addWidget(mark);
	auto titles = new QVBoxLayout;
	head->addLayout(titles, 1);
	auto input = new QLineEdit(current);
	input->addAction(MapTheme::icon(MapTheme::Icon::Building, MapTheme::Primary), QLineEdit::LeadingPosition);
	auto caption = label(QStringLiteral("Название этажа"), "heading");
	caption->setBuddy(input);
	titles->addWidget(caption);
	titles->addWidget(label(QStringLiteral("Введите название для этажа"), "muted"));
	layout->addWidget(band);
	layout->addWidget(input);
	auto divider = new QFrame;
	divider->setProperty("kind", QStringLiteral("separator"));
	layout->addWidget(divider);

	auto actions = new QHBoxLayout;
	actions->addStretch();
	auto cancel = button(QStringLiteral("Отмена"), "cancelInput", "cancel");
	auto save = button(creating ? QStringLiteral("Добавить этаж") : QStringLiteral("Сохранить"),
					   "saveInput", "primary");
	actions->addWidget(cancel);
	actions->addWidget(save);
	layout->addLayout(actions);
	QObject::connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
	QObject::connect(save, &QPushButton::clicked, &dialog, &QDialog::accept);
	save->setDefault(true);
	input->setFocus();
	input->selectAll();
	return dialog.exec() == QDialog::Accepted ? input->text().trimmed() : QString();
}


static bool confirmFloorRemoval(QWidget* parent, const QString& name)
{
	const auto title = QStringLiteral("Удалить этаж");
	return MapTheme::confirmDestructive(parent, title,
		QStringLiteral("Удалить «%1» вместе с границами кабинетов? Расстановка ПК сохранится.").arg(name), title);
}


static QFrame* separator()
{
	auto line = new QFrame;
	line->setProperty("kind", QStringLiteral("separator"));
	return line;
}


static QVBoxLayout* panel(QHBoxLayout* parent)
{
	auto frame = new QFrame;
	frame->setProperty("kind", QStringLiteral("card"));
	frame->setFixedWidth(PanelWidth);
	auto layout = new QVBoxLayout(frame);
	layout->setContentsMargins(24, 24, 24, 24);
	layout->setSpacing(16);
	parent->addWidget(frame);
	return layout;
}


static QFrame* toolBar(QHBoxLayout*& layout)
{
	auto frame = new QFrame;
	frame->setProperty("kind", QStringLiteral("card"));
	layout = new QHBoxLayout(frame);
	layout->setContentsMargins(8, 8, 8, 8);
	layout->setSpacing(8);
	return frame;
}


static QFrame* divider()
{
	auto line = new QFrame;
	line->setProperty("kind", QStringLiteral("divider"));
	line->setFixedSize(1, 30);
	return line;
}


// карточка у выбранного кабинета или компьютера, всегда целиком внутри плана
class Callout : public QWidget
{
public:
	explicit Callout(QWidget* canvas) :
		QWidget(canvas),
		rows(new QVBoxLayout(this))
	{
		rows->setContentsMargins(16, Arrow + 16, 16, Arrow + 16);
		rows->setSpacing(8);
		hide();
	}

	void pointAt(const QRectF& anchor, bool preferBelow)
	{
		const auto bounds = parentWidget()->rect();
		if (anchor.isEmpty() || anchor.intersects(bounds) == false)
		{
			hide();
			return;
		}

		const auto size = sizeHint().expandedTo({220, 0});
		const auto below = anchor.bottom() + size.height() <= bounds.height() - 4;
		const auto above = anchor.top() - size.height() >= 4;
		const auto right = std::max(4, bounds.width() - size.width() - 4);
		const auto lowest = std::max(4, bounds.height() - size.height() - 4);

		double x = qBound(4.0, anchor.center().x() - size.width() / 2.0, double(right));
		double y = 0;
		if (below && (preferBelow || above == false))
		{
			m_arrow = Qt::TopEdge;
			y = anchor.bottom();
		}
		else if (above)
		{
			m_arrow = Qt::BottomEdge;
			y = anchor.top() - size.height();
		}
		else
		{
			// не помещается ни сверху, ни снизу — сбоку, без стрелки
			m_arrow = {};
			x = anchor.right() + size.width() <= bounds.width() - 4 ? anchor.right() + 4
																	: std::max(4.0, anchor.left() - size.width() - 4);
			y = qBound(4.0, anchor.center().y() - size.height() / 2.0, double(lowest));
		}

		m_tip = anchor.center().x() - x;
		setGeometry(QRect(QPoint(int(x), int(y)), size));
		if (isHidden())
		{
			MapTheme::reveal(this, false);
		}
		show();
		raise();
		update();
	}

	QVBoxLayout* const rows;

protected:
	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing);
		const auto body = QRectF(rect()).adjusted(2, Arrow, -2, -Arrow);

		MapTheme::paintShadow(p, body, 18, 1.4);

		QPainterPath shape;
		shape.addRoundedRect(body, 18, 18);
		if (m_arrow)
		{
			const auto tip = qBound(20.0, m_tip, width() - 20.0);
			const auto edge = m_arrow == Qt::TopEdge ? body.top() : body.bottom();
			const auto point = m_arrow == Qt::TopEdge ? edge - Arrow + 1 : edge + Arrow - 1;
			QPainterPath arrow;
			arrow.addPolygon(QPolygonF{{tip - Arrow, edge}, {tip, point}, {tip + Arrow, edge}});
			shape = shape.united(arrow);
		}
		p.setPen(MapTheme::Border);
		p.setBrush(MapTheme::Surface);
		p.drawPath(shape);
	}

	// щелчок по карточке не должен доходить до плана под ней
	void mousePressEvent(QMouseEvent*) override
	{
	}

private:
	static constexpr int Arrow = 9;
	Qt::Edges m_arrow;
	double m_tip = 0;
};


// список неразмещённых компьютеров, из которого их перетаскивают на план
class ComputerList_ : public QListWidget
{
protected:
	void startDrag(Qt::DropActions) override
	{
		if (currentItem())
		{
			auto mime = new QMimeData;
			mime->setData(QLatin1String(RoomCanvas::ComputerMimeType), currentItem()->data(Qt::UserRole).toUuid().toString().toLatin1());
			auto drag = new QDrag(this);
			drag->setMimeData(mime);
			drag->exec(Qt::CopyAction);
		}
	}
};



MapWidget::MapWidget(MapData& data, UserConfig& config, QWidget* parent) :
	QStackedWidget(parent),
	m_data(data),
	m_config(config),
	m_plan(FloorPlan::fromJson(SharedPlan::read(config)))
{
	addWidget(createOverviewPage());
	addWidget(createFloorEditorPage());
	addWidget(createRoomPage());
	addWidget(createPlacementPage());

	connect(&m_timer, &QTimer::timeout, this, &MapWidget::refresh);

	setFloorIndex(0);
}



void MapWidget::reload()
{
	m_dirty = false;
	m_plan = FloorPlan::fromJson(SharedPlan::read(m_config));
	setFloorIndex(0);
	setCurrentIndex(OverviewPage);
}



void MapWidget::setActive(bool active)
{
	m_active = active;
	if (active)
	{
		QTimer::singleShot(0, this, &MapWidget::loadBoards); // состояние досок для счётчиков кабинетов
	}
	if (active)
	{
		refreshWatch();
		refresh();
		m_timer.start(1000);
	}
	else
	{
		m_timer.stop();
		m_boardTimer.stop();
		m_data.watch({}, false);
	}
}



bool MapWidget::leaveEditor()
{
	if (m_dirty == false || (currentIndex() != FloorEditorPage && currentIndex() != PlacementPage))
	{
		return true;
	}

	if (QMessageBox::question(this, QStringLiteral("Несохранённые изменения"),
							  QStringLiteral("Отменить несохранённые изменения?"),
							  QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
	{
		return false;
	}

	m_dirty = false;
	return true;
}



void MapWidget::showOverview()
{
	if (leaveEditor() == false)
	{
		return;
	}

	setCurrentIndex(OverviewPage);
	setFloorIndex(m_floor);
	loadBoards();
}



void MapWidget::showRoom(QUuid location, QUuid computer)
{
	if (location.isNull() || leaveEditor() == false)
	{
		return;
	}

	m_location = location;
	m_locations = m_data.locations();
	m_shownLayout = m_plan.rooms.value(location);
	setCurrentIndex(RoomPage);

	const auto computers = m_data.location(location).computers;
	m_roomCanvas->setRoom(&m_shownLayout, computers);
	applyBoards();
	loadBoards();

	const auto floorName = m_floor < m_plan.floors.size() ? m_plan.floors[m_floor].name : QString();
	const auto number = QRegularExpression(QStringLiteral("^(\\d+) этаж$")).match(floorName).captured(1);
	m_backButton->setText(number.isEmpty() ? QStringLiteral("  К карте этажа") : QStringLiteral("  К %1 этажу").arg(number));

	const QSignalBlocker blocker(m_roomBox);
	m_roomBox->clear();
	if (m_floor < m_plan.floors.size())
	{
		for (const auto& room : std::as_const(m_plan.floors[m_floor].rooms))
		{
			if (room.location.isNull() == false)
			{
				m_roomBox->addItem(roomTitle(room.location), room.location);
			}
		}
	}
	if (m_roomBox->findData(location) < 0)
	{
		m_roomBox->addItem(roomTitle(location), location);
	}
	m_roomBox->setCurrentIndex(m_roomBox->findData(location));

	m_editPlacementButton->setVisible(m_data.isAdministrator());
	refreshWatch();
	m_roomCanvas->selectComputer(computer);
	refresh();
}



void MapWidget::editFloor()
{
	if (m_data.isAdministrator() == false || leaveEditor() == false)
	{
		return;
	}

	if (m_floor >= m_plan.floors.size())
	{
		addFloor();
		return;
	}

	m_editedFloor = m_plan.floors[m_floor];
	m_locations = m_data.locations();
	m_dirty = false;
	setCurrentIndex(FloorEditorPage);

	m_editorChip->setText(m_editedFloor.name + QStringLiteral("      "));
	m_editorCanvas->setFloor(&m_editedFloor, background(m_editedFloor.background));
	m_selectTool->setChecked(true);
	m_editorCanvas->setMode(FloorCanvas::Mode::Select);

	{
		const QSignalBlocker boxBlocker(m_locationBox);
		const QSignalBlocker showBlocker(m_showBackground);
		const QSignalBlocker sliderBlocker(m_transparency);
		m_locationBox->clear();
		m_locationBox->addItem(QStringLiteral("— не связан —"), QUuid());
		for (const auto& location : std::as_const(m_locations))
		{
			m_locationBox->addItem(location.name, location.uid);
		}
		m_showBackground->setChecked(m_editedFloor.showBackground);
		m_transparency->setValue(m_editedFloor.transparency);
		m_transparencyLabel->setText(QStringLiteral("%1%").arg(m_editedFloor.transparency));
	}

	refreshWatch();
	refreshEditorPanel();
}



void MapWidget::editPlacement(QUuid location)
{
	if (m_data.isAdministrator() == false || location.isNull() || leaveEditor() == false)
	{
		return;
	}

	m_location = location;
	m_locations = m_data.locations();
	m_editedLayout = m_plan.rooms.value(location);
	m_dirty = false;
	setCurrentIndex(PlacementPage);

	m_placementCanvas->setRoom(&m_editedLayout, m_data.location(location).computers);
	applyBoards();
	loadBoards();
	m_placementSelectTool->setChecked(true);
	m_placementCanvas->setTool(RoomCanvas::Tool::Select);
	m_placementSubtitle->setText(roomTitle(location));

	refreshWatch();
	refreshUnplaced();
}



ComputerControlInterfaceList MapWidget::selectedInterfaces() const
{
	ComputerControlInterfaceList result;
	if (currentIndex() == RoomPage)
	{
		for (const auto& computer : m_roomCanvas->selectedComputers())
		{
			if (const auto controlInterface = m_data.controlInterface(computer))
			{
				result.append(controlInterface);
			}
		}
	}
	return result;
}



QWidget* MapWidget::createOverviewPage()
{
	auto page = new QWidget;
	auto rows = new QVBoxLayout(page);
	rows->setContentsMargins(24, 24, 24, 16);
	rows->setSpacing(16);

	auto header = new QHBoxLayout;
	header->addWidget(label(QStringLiteral("Карта кабинетов"), "title"), 1);
	m_editFloorButton = button(QStringLiteral("Настроить этаж"), "editFloor");
	setPicture(m_editFloorButton, Icon::Pencil);
	m_renameFloorButton = button(QStringLiteral("Переименовать этаж"), "renameOverviewFloor");
	m_deleteFloorButton = button(QStringLiteral("Удалить этаж"), "deleteOverviewFloor");
	m_deleteFloorButton->setProperty("kind", QStringLiteral("danger"));
	setPicture(m_deleteFloorButton, Icon::Close);
	connect(m_renameFloorButton, &QPushButton::clicked, this, &MapWidget::renameCurrentFloor);
	connect(m_deleteFloorButton, &QPushButton::clicked, this, &MapWidget::deleteCurrentFloor);
	header->addWidget(m_renameFloorButton);
	header->addWidget(m_deleteFloorButton);
	header->addWidget(m_editFloorButton);
	rows->addLayout(header);

	auto controls = new QHBoxLayout;
	controls->setSpacing(16);
	m_floorBox = new ComboBox;
	m_floorBox->setObjectName(QStringLiteral("floorBox"));
	m_floorBox->setMinimumWidth(210);
	m_search = new QLineEdit;
	m_search->setObjectName(QStringLiteral("search"));
	m_search->setPlaceholderText(QStringLiteral("Найти кабинет или ПК"));
	m_search->setMaximumWidth(480);
	m_search->addAction(MapTheme::icon(Icon::Search), QLineEdit::LeadingPosition);
	controls->addWidget(m_floorBox);
	controls->addWidget(m_search, 1);
	controls->addWidget(divider());
	for (const auto& [icon, color, text] : {std::tuple{Icon::Monitor, MapTheme::Success, QStringLiteral("В сети")},
											std::tuple{Icon::MonitorOff, MapTheme::Offline, QStringLiteral("Не в сети")}})
	{
		auto picture = new QLabel;
		picture->setPixmap(MapTheme::icon(icon, color).pixmap(26, 26));
		auto entry = new QHBoxLayout;
		entry->setSpacing(8);
		entry->addWidget(picture);
		entry->addWidget(label(text));
		controls->addLayout(entry);
	}
	controls->addStretch();
	rows->addLayout(controls);

	m_floorCanvas = new FloorCanvas;
	m_floorCanvas->setAccessibleName(QStringLiteral("План этажа: стрелки выбирают кабинет, Enter открывает"));
	m_floorCanvas->drawContent = [this](QPainter& painter, const FloorRoom& room, const QRectF& rect) {
		paintRoomComputers(painter, room, rect);
	};
	rows->addWidget(m_floorCanvas, 1);

	auto overlay = new QVBoxLayout(m_floorCanvas);
	overlay->setContentsMargins(16, 16, 16, 16);
	m_overviewHint = label({}, "muted");
	m_overviewHint->setAlignment(Qt::AlignCenter);
	overlay->addStretch();
	overlay->addWidget(m_overviewHint);
	overlay->addStretch();
	auto zoomRow = new QHBoxLayout;
	auto zoomIn = button(QStringLiteral("+"), "zoomIn");
	auto zoomOut = button(QStringLiteral("−"), "zoomOut");
	zoomIn->setAccessibleName(QStringLiteral("Увеличить"));
	zoomOut->setAccessibleName(QStringLiteral("Уменьшить"));
	zoomRow->addWidget(zoomIn);
	zoomRow->addWidget(zoomOut);
	zoomRow->addStretch();
	overlay->addLayout(zoomRow);

	m_roomCallout = new Callout(m_floorCanvas);
	m_roomCallout->setObjectName(QStringLiteral("roomCallout"));
	m_roomName = label({}, "subheading");
	m_roomSummary = label({});
	m_roomSummary->setObjectName(QStringLiteral("roomSummary"));
	m_openRoomButton = button(QStringLiteral("Открыть кабинет"), "openRoom", "primary");
	m_roomCallout->rows->addWidget(m_roomName);
	m_roomCallout->rows->addWidget(m_roomSummary);
	m_roomCallout->rows->addWidget(m_openRoomButton);

	connect(m_floorBox, &QComboBox::activated, this, [this](int index) {
		if (index >= m_plan.floors.size())
		{
			addFloor();
			return;
		}
		setFloorIndex(index);
	});
	connect(m_search, &QLineEdit::textChanged, this, &MapWidget::search);
	connect(m_editFloorButton, &QPushButton::clicked, this, &MapWidget::editFloor);
	connect(zoomIn, &QPushButton::clicked, this, [this]() { m_floorCanvas->zoom(1.25); });
	connect(zoomOut, &QPushButton::clicked, this, [this]() { m_floorCanvas->zoom(0.8); });
	connect(m_floorCanvas, &FloorCanvas::selectionChanged, this, &MapWidget::refreshOverview);
	connect(m_floorCanvas, &FloorCanvas::viewChanged, this, &MapWidget::refreshOverview);

	const auto open = [this]() {
		if (const auto room = selectedRoom())
		{
			showRoom(room->location);
		}
	};
	connect(m_floorCanvas, &FloorCanvas::roomActivated, this, open);
	connect(m_openRoomButton, &QPushButton::clicked, this, open);
	connect(m_search, &QLineEdit::returnPressed, this, open);

	return page;
}



QWidget* MapWidget::createFloorEditorPage()
{
	auto page = new QWidget;
	auto rows = new QVBoxLayout(page);
	rows->setContentsMargins(24, 24, 24, 16);
	rows->setSpacing(16);

	auto header = new QHBoxLayout;
	header->setSpacing(16);
	auto back = button(QStringLiteral("К карте"), "editorBack");
	setPicture(back, Icon::Back);
	m_editorChip = new MenuButton;
	m_editorChip->setObjectName(QStringLiteral("floorMenu"));
	m_editorChip->setCursor(Qt::PointingHandCursor);
	m_editorChip->setToolTip(QStringLiteral("Переименовать или удалить этаж"));
	auto floorMenu = new QMenu(m_editorChip);
	auto rename = floorMenu->addAction(MapTheme::icon(Icon::Pencil), QStringLiteral("Переименовать этаж…"));
	rename->setObjectName(QStringLiteral("renameFloor"));
	auto removeFloor = floorMenu->addAction(MapTheme::icon(Icon::Close), QStringLiteral("Удалить этаж…"));
	removeFloor->setObjectName(QStringLiteral("deleteFloor"));
	m_editorChip->setMenu(floorMenu);
	auto cancel = button(QStringLiteral("Отмена"), "editorCancel");
	auto save = button(QStringLiteral("Сохранить"), "saveFloor", "primary");
	header->addWidget(back);
	header->addWidget(divider());
	header->addWidget(label(QStringLiteral("Редактор этажа"), "title"));
	header->addWidget(m_editorChip);
	header->addStretch();
	header->addWidget(cancel);
	header->addWidget(save);
	rows->addLayout(header);

	auto columns = new QHBoxLayout;
	columns->setSpacing(16);
	rows->addLayout(columns, 1);

	auto left = new QVBoxLayout;
	left->setSpacing(16);
	columns->addLayout(left, 1);

	QHBoxLayout* tools = nullptr;
	left->addWidget(toolBar(tools));
	m_selectTool = button(QStringLiteral("Выбрать"), "selectTool");
	setPicture(m_selectTool, Icon::Cursor);
	m_drawTool = button(QStringLiteral("Кабинет"), "drawTool");
	setPicture(m_drawTool, Icon::DrawRoom);
	m_drawTool->setToolTip(QStringLiteral("Нарисовать кабинет"));

	auto backgroundButton = new MenuButton(QStringLiteral("Подложка       "));
	backgroundButton->setObjectName(QStringLiteral("backgroundMenu"));
	backgroundButton->setCursor(Qt::PointingHandCursor);
	backgroundButton->setIconSize({20, 20});
	setPicture(backgroundButton, Icon::Image);
	auto backgroundMenu = new QMenu(backgroundButton);
	auto upload = backgroundMenu->addAction(MapTheme::icon(Icon::Image), QStringLiteral("Загрузить изображение…"));
	upload->setObjectName(QStringLiteral("uploadBackground"));
	m_showBackground = backgroundMenu->addAction(QStringLiteral("Показывать подложку"));
	m_showBackground->setCheckable(true);
	auto transparencyBox = new QWidget;
	auto sliderRow = new QHBoxLayout(transparencyBox);
	sliderRow->setContentsMargins(28, 6, 12, 6);
	m_transparency = new QSlider(Qt::Horizontal);
	m_transparency->setRange(0, 90);
	m_transparency->setMinimumWidth(130);
	m_transparency->setAccessibleName(QStringLiteral("Прозрачность подложки"));
	m_transparencyLabel = label({});
	m_transparencyLabel->setMinimumWidth(40);
	sliderRow->addWidget(label(QStringLiteral("Прозрачность")));
	sliderRow->addWidget(m_transparency, 1);
	sliderRow->addWidget(m_transparencyLabel);
	auto transparencyAction = new QWidgetAction(backgroundMenu);
	transparencyAction->setDefaultWidget(transparencyBox);
	backgroundMenu->addAction(transparencyAction);
	backgroundButton->setMenu(backgroundMenu);

	auto snap = new CheckBox(QStringLiteral("Сетка"));
	snap->setObjectName(QStringLiteral("floorSnap"));
	snap->setToolTip(QStringLiteral("Показывать сетку и привязывать к ней"));
	auto group = new QButtonGroup(page);
	for (auto tool : {m_selectTool, m_drawTool})
	{
		tool->setCheckable(true);
		group->addButton(tool);
	}
	tools->addWidget(m_selectTool);
	tools->addWidget(m_drawTool);
	tools->addWidget(backgroundButton);
	tools->addStretch();
	tools->addWidget(divider());
	tools->addWidget(snap);
	tools->addSpacing(8);

	m_editorCanvas = new FloorCanvas;
	left->addWidget(m_editorCanvas, 1);
	snap->setChecked(true);
	m_editorCanvas->setSnap(true);

	// панель стоит всегда: если бы она появлялась по выбору, план прыгал бы под мышью
	auto side = panel(columns);
	m_editorHint = label(QStringLiteral("Выберите кабинет на плане или нарисуйте новый."), "muted");
	m_editorHint->setWordWrap(true);
	side->addWidget(m_editorHint);
	m_roomFields = new QWidget;
	m_roomFields->setObjectName(QStringLiteral("roomFields"));
	auto fields = new QVBoxLayout(m_roomFields);
	fields->setContentsMargins(0, 0, 0, 0);
	fields->setSpacing(8);
	m_editedRoomName = label({}, "heading");
	fields->addWidget(m_editedRoomName);
	fields->addWidget(label(QStringLiteral("Номер")));
	m_numberEdit = new QLineEdit;
	m_numberEdit->setObjectName(QStringLiteral("roomNumber"));
	m_numberEdit->setAccessibleName(QStringLiteral("Номер кабинета"));
	m_numberEdit->setMaxLength(24);
	fields->addWidget(m_numberEdit);
	fields->addWidget(label(QStringLiteral("Кабинет в Veyon")));
	m_locationBox = new ComboBox;
	m_locationBox->setObjectName(QStringLiteral("locationBox"));
	m_locationBox->setAccessibleName(QStringLiteral("Кабинет в Veyon"));
	fields->addWidget(m_locationBox);
	fields->addSpacing(8);
	m_openPlacementButton = button(QStringLiteral("Открыть схему ПК"), "openPlacement");
	setPicture(m_openPlacementButton, Icon::Monitor);
	fields->addWidget(m_openPlacementButton);
	m_deleteRoomButton = button(QStringLiteral("Удалить кабинет"), "deleteRoom", "danger");
	fields->addWidget(m_deleteRoomButton);
	side->addWidget(m_roomFields);
	side->addStretch();

	connect(back, &QPushButton::clicked, this, &MapWidget::showOverview);
	connect(cancel, &QPushButton::clicked, this, [this]() {
		m_dirty = false;
		showOverview();
	});
	connect(save, &QPushButton::clicked, this, [this]() {
		if (saveFloor())
		{
			showOverview();
		}
	});
	connect(rename, &QAction::triggered, this, [this]() {
		const auto name = askFloorName(this, m_editedFloor.name);
		if (name.isEmpty() == false && name != m_editedFloor.name)
		{
			m_editedFloor.name = name;
			m_editorChip->setText(name + QStringLiteral("      "));
			m_dirty = true;
		}
	});
	connect(removeFloor, &QAction::triggered, this, [this]() {
		if (confirmFloorRemoval(this, m_editedFloor.name) == false)
		{
			return;
		}
		m_plan.floors.removeAt(m_floor);
		store();
		m_floor = 0;
		m_dirty = false;
		showOverview();
	});
	connect(m_selectTool, &QPushButton::clicked, this, [this]() { m_editorCanvas->setMode(FloorCanvas::Mode::Select); });
	connect(m_drawTool, &QPushButton::clicked, this, [this]() { m_editorCanvas->setMode(FloorCanvas::Mode::Draw); });
	connect(upload, &QAction::triggered, this, &MapWidget::loadBackground);
	connect(snap, &QCheckBox::toggled, this, [this](bool on) { m_editorCanvas->setSnap(on); });
	connect(m_editorCanvas, &FloorCanvas::selectionChanged, this, &MapWidget::refreshEditorPanel);
	connect(m_editorCanvas, &FloorCanvas::changed, this, [this]() { m_dirty = true; });
	connect(m_numberEdit, &QLineEdit::textEdited, this, [this](const QString& text) {
		const auto index = m_editorCanvas->selected();
		if (index >= 0)
		{
			m_editedFloor.rooms[index].number = text;
			m_editedRoomName->setText(QStringLiteral("Кабинет %1").arg(text));
			m_dirty = true;
			m_editorCanvas->update();
		}
	});
	connect(m_locationBox, &QComboBox::activated, this, [this]() {
		const auto index = m_editorCanvas->selected();
		if (index >= 0)
		{
			m_editedFloor.rooms[index].location = m_locationBox->currentData().toUuid();
			m_dirty = true;
			refreshEditorPanel();
		}
	});
	connect(m_openPlacementButton, &QPushButton::clicked, this, [this]() {
		const auto index = m_editorCanvas->selected();
		if (index < 0)
		{
			return;
		}
		const auto location = m_editedFloor.rooms[index].location;
		if (m_dirty && QMessageBox::question(this, QStringLiteral("Схема ПК"), QStringLiteral("Сохранить этаж перед переходом?"),
											 QMessageBox::Save | QMessageBox::Cancel, QMessageBox::Save) != QMessageBox::Save)
		{
			return;
		}
		if (saveFloor())
		{
			editPlacement(location);
		}
	});
	connect(m_deleteRoomButton, &QPushButton::clicked, this, [this]() { m_editorCanvas->removeSelected(); });
	connect(m_showBackground, &QAction::toggled, this, [this](bool on) {
		m_editedFloor.showBackground = on;
		m_dirty = true;
		m_editorCanvas->update();
	});
	connect(m_transparency, &QSlider::valueChanged, this, [this](int value) {
		m_editedFloor.transparency = value;
		m_transparencyLabel->setText(QStringLiteral("%1%").arg(value));
		m_dirty = true;
		m_editorCanvas->update();
	});

	return page;
}



QWidget* MapWidget::createRoomPage()
{
	auto page = new QWidget;
	auto rows = new QVBoxLayout(page);
	rows->setContentsMargins(24, 24, 24, 16);
	rows->setSpacing(16);

	auto header = new QHBoxLayout;
	header->setSpacing(16);
	m_backButton = button({}, "roomBack");
	setPicture(m_backButton, Icon::Back);
	// название кабинета — оно же список для перехода в соседний
	m_roomBox = new ComboBox;
	m_roomBox->setObjectName(QStringLiteral("roomBox"));
	m_roomBox->setAccessibleName(QStringLiteral("Кабинет"));
	m_roomBox->setSizeAdjustPolicy(QComboBox::AdjustToContents);
	m_onlineChip = label({}, "online");
	m_offlineChip = label({}, "offline");
	m_editPlacementButton = button(QStringLiteral("Расстановка"), "editPlacement");
	setPicture(m_editPlacementButton, Icon::Pencil);
	header->addWidget(m_backButton);
	header->addWidget(divider());
	header->addWidget(m_roomBox);
	header->addSpacing(8);
	header->addWidget(m_onlineChip);
	header->addWidget(m_offlineChip);
	header->addStretch();
	header->addWidget(m_editPlacementButton);
	rows->addLayout(header);

	// та же панель, что в «Компьютерах»; цель — выбранный на плане ПК или весь кабинет
	m_commandBar = new CommandBar(m_data, {
		[this]() { return selectedInterfaces(); },
		[this]() { return m_roomInterfaces; },
		[this](const Feature& item) { runInRoom(item); },
		[this]() {
			m_roomCanvas->selectComputer({});
			refreshRoom();
		},
		[this]() {
			m_roomCanvas->selectAllComputers();
			refreshRoom();
		},
		[](int shown) {
			return shown == 0 ? QStringLiteral("Нет компьютеров") : QStringLiteral("Все ПК кабинета: %1").arg(shown);
		},
		false});
	m_roomScreenshot = button(QStringLiteral("Снимок"), "roomScreenshot");
	setPicture(m_roomScreenshot, Icon::Camera);
	m_roomScreenshot->setToolTip(QStringLiteral("Снимок выбранного ПК, а без выбора — всех в кабинете"));
	m_commandBar->addButton(m_roomScreenshot);
	connect(m_roomScreenshot, &QPushButton::clicked, this, [this]() {
		const auto features = m_data.master().features();
		for (const auto& item : features)
		{
			if (item.name() == QStringLiteral("Screenshot"))
			{
				runInRoom(item);
				return;
			}
		}
	});
	rows->addWidget(m_commandBar);

	m_roomCanvas = new RoomCanvas(m_data, false);
	// доска на схеме кабинета: щелчок открывает её экран (смотреть и управлять мышью)
	connect(m_roomCanvas, &RoomCanvas::boardActivated, this, [this](const QString& id) {
		QString name = id;
		for (const auto& row : std::as_const(m_boardRows))
		{
			if (row.id == id)
			{
				name = row.name;
			}
		}
		auto dialog = new BoardScreenDialog(id, name, window());
		dialog->setAttribute(Qt::WA_DeleteOnClose);
		dialog->show();
	});
	m_roomCanvas->setAccessibleName(QStringLiteral("План кабинета: стрелки выбирают компьютер, Enter открывает экран"));
	rows->addWidget(m_roomCanvas, 1);

	m_computerCallout = new Callout(m_roomCanvas);
	m_computerCallout->setObjectName(QStringLiteral("computerCallout"));
	m_computerName = label({}, "subheading");
	m_computerState = label({}, "offline");
	m_viewButton = button(QStringLiteral("Просмотр экрана"), "viewScreen", "primary");
	setPicture(m_viewButton, Icon::Monitor);
	m_controlButton = button(QStringLiteral("Управление"), "control");
	setPicture(m_controlButton, Icon::Cursor);
	m_computerCallout->rows->addWidget(m_computerName);
	m_computerCallout->rows->addWidget(m_computerState, 0, Qt::AlignLeft);
	m_computerCallout->rows->addWidget(m_viewButton);
	m_computerCallout->rows->addWidget(m_controlButton);

	// выбранная доска: состояние и действия, как у ПК (двойной щелчок по доске открывает её экран)
	m_boardCallout = new Callout(m_roomCanvas);
	m_boardCallout->setObjectName(QStringLiteral("boardCallout"));
	m_boardName = label({}, "subheading");
	m_boardState = label({}, "offline");
	auto boardScreen = button(QStringLiteral("Экран доски"), "boardScreen", "primary");
	setPicture(boardScreen, Icon::Monitor);
	m_boardCast = button(QStringLiteral("Показать мой экран"), "boardCast");
	setPicture(m_boardCast, Icon::Cast);
	m_boardCallout->rows->addWidget(m_boardName);
	m_boardCallout->rows->addWidget(m_boardState, 0, Qt::AlignLeft);
	m_boardCallout->rows->addWidget(boardScreen);
	m_boardCallout->rows->addWidget(m_boardCast);
	auto boardPower = button(QStringLiteral("Выключить доску"), "boardPower");
	setPicture(boardPower, Icon::Power);
	m_boardCallout->rows->addWidget(boardPower);
	m_boardWake = button(QStringLiteral("Включить доску"), "boardWake", "primary");
	setPicture(m_boardWake, Icon::Power);
	m_boardWake->setToolTip(QStringLiteral("Включение по сети (Wake-on-LAN): работает, если это разрешено в настройках доски"));
	m_boardCallout->rows->addWidget(m_boardWake);
	m_boardPower = boardPower;
	connect(m_boardWake, &QPushButton::clicked, this, [this]() {
		const auto id = m_roomCanvas->selectedBoard();
		if (m_boardHost == nullptr || id.isEmpty())
		{
			return;
		}
		QString mac, ip;
		for (const auto& row : std::as_const(m_boardRows))
		{
			if (row.id == id)
			{
				mac = row.mac;
				ip = row.ip;
			}
		}
		// MAC из Configurator - для доски, которую ПК ещё ни разу не видел в сети
		m_boardHost->call(QStringLiteral("/api/board/wake"),
						  QJsonDocument(QJsonObject{{QStringLiteral("dev_id"), id.startsWith(QLatin1String("cfg:")) ? QString() : id},
													{QStringLiteral("mac"), mac}, {QStringLiteral("ip"), ip}}).toJson(QJsonDocument::Compact),
						  [this](const QJsonObject&, const QString& error) {
			QMessageBox::information(this, QStringLiteral("Доска"),
									 error.isEmpty() ? QStringLiteral("Пакет включения отправлен. Если доска умеет включаться по сети, через минуту-две она будет в сети.") : error);
		});
	});
	connect(boardPower, &QPushButton::clicked, this, [this]() {
		const auto id = m_roomCanvas->selectedBoard();
		if (m_boardHost == nullptr || id.isEmpty() ||
			MapTheme::confirmDestructive(this, QStringLiteral("Выключить доску?"),
										 QStringLiteral("Доска выключится полностью. Включить её снова можно только кнопкой на самой доске или её пультом."),
										 QStringLiteral("Выключить")) == false)
		{
			return;
		}
		const auto body = QJsonDocument(QJsonObject{{QStringLiteral("dev_id"), id}, {QStringLiteral("cmd"), QJsonObject{{QStringLiteral("c"), QStringLiteral("poweroff")}}}})
							  .toJson(QJsonDocument::Compact);
		m_boardHost->call(QStringLiteral("/api/board/cmd"), body, [this](const QJsonObject&, const QString& error) {
			if (error.isEmpty() == false)
			{
				QMessageBox::warning(this, QStringLiteral("Доска"), error);
			}
		}, 15000);
	});
	connect(boardScreen, &QPushButton::clicked, this, [this]() { Q_EMIT m_roomCanvas->boardActivated(m_roomCanvas->selectedBoard()); });
	connect(m_boardCast, &QPushButton::clicked, this, [this]() {
		const auto id = m_roomCanvas->selectedBoard();
		if (m_boardHost == nullptr || id.isEmpty())
		{
			return;
		}
		const bool live = m_boardCast->property("live").toBool();
		if (live == false && CastSourcePicker::pick(window()) == false)
		{
			return;
		}
		const auto body = live ? QJsonDocument(QJsonObject{{QStringLiteral("dev_id"), id}}).toJson(QJsonDocument::Compact)
							   : QJsonDocument(QJsonObject{{QStringLiteral("dev_ids"), QJsonArray{id}}}).toJson(QJsonDocument::Compact);
		m_boardCast->setEnabled(false);
		m_boardHost->call(live ? QStringLiteral("/api/cast/stop") : QStringLiteral("/api/cast/start"), body,
						  [this](const QJsonObject&, const QString& error) {
			m_boardCast->setEnabled(true);
			if (error.isEmpty() == false)
			{
				QMessageBox::warning(this, QStringLiteral("Доска"), error);
			}
			loadBoards();
		}, 30000);
	});
	connect(m_roomCanvas, &RoomCanvas::selectionChanged, this, &MapWidget::refreshBoardCallout);
	connect(m_roomCanvas, &RoomCanvas::viewChanged, this, &MapWidget::refreshBoardCallout);

	connect(m_backButton, &QPushButton::clicked, this, &MapWidget::showOverview);
	connect(m_roomBox, &QComboBox::activated, this, [this]() { showRoom(m_roomBox->currentData().toUuid()); });
	connect(m_editPlacementButton, &QPushButton::clicked, this, [this]() { editPlacement(m_location); });
	connect(m_roomCanvas, &RoomCanvas::selectionChanged, this, &MapWidget::refreshRoom);
	connect(m_roomCanvas, &RoomCanvas::viewChanged, this, &MapWidget::refreshRoom);

	const auto access = [this](bool control) {
		if (m_data.startRemoteAccess(m_roomCanvas->selectedComputer(), control) == false)
		{
			QMessageBox::warning(this, QStringLiteral("Удалённый доступ"), QStringLiteral("Не удалось открыть окно доступа."));
		}
	};
	connect(m_viewButton, &QPushButton::clicked, this, [access]() { access(false); });
	connect(m_controlButton, &QPushButton::clicked, this, [access]() { access(true); });
	connect(m_roomCanvas, &RoomCanvas::computerActivated, this, [this, access]() {
		if (m_viewButton->isEnabled())
		{
			access(false);
		}
	});

	return page;
}



QWidget* MapWidget::createPlacementPage()
{
	auto page = new QWidget;
	auto rows = new QVBoxLayout(page);
	rows->setContentsMargins(24, 16, 24, 16);
	rows->setSpacing(16);

	auto header = new QHBoxLayout;
	header->setSpacing(16);
	auto back = button(QStringLiteral("К кабинету"), "placementBack");
	setPicture(back, Icon::Back);
	header->addWidget(back);
	auto titles = new QVBoxLayout;
	titles->setSpacing(0);
	titles->addWidget(label(QStringLiteral("Расстановка ПК"), "title"));
	m_placementSubtitle = label({}, "muted");
	titles->addWidget(m_placementSubtitle);
	header->addLayout(titles, 1);
	auto cancel = button(QStringLiteral("Отмена"), "placementCancel");
	auto save = button(QStringLiteral("Сохранить"), "savePlacement", "primary");
	header->addWidget(cancel);
	header->addWidget(save);
	rows->addLayout(header);

	auto columns = new QHBoxLayout;
	columns->setSpacing(16);
	rows->addLayout(columns, 1);
	auto left = new QVBoxLayout;
	left->setSpacing(16);
	columns->addLayout(left, 1);

	QHBoxLayout* tools = nullptr;
	left->addWidget(toolBar(tools));
	m_placementSelectTool = button(QStringLiteral("Выбрать"), "placementSelect");
	setPicture(m_placementSelectTool, Icon::Cursor);
	auto desk = button(QStringLiteral("Стол"), "deskTool");
	setPicture(desk, Icon::Desk);
	auto door = button(QStringLiteral("Дверь"), "doorTool");
	setPicture(door, Icon::Door);
	auto snap = new CheckBox(QStringLiteral("Сетка"));
	snap->setToolTip(QStringLiteral("Показывать сетку и привязывать к ней"));
	snap->setChecked(true);
	auto group = new QButtonGroup(page);
	for (auto tool : {m_placementSelectTool, desk, door})
	{
		tool->setCheckable(true);
		group->addButton(tool);
		tools->addWidget(tool);
	}
	tools->addStretch();
	auto zoomOut = button(QStringLiteral("−"), "placementZoomOut");
	auto zoomIn = button(QStringLiteral("+"), "placementZoomIn");
	zoomOut->setAccessibleName(QStringLiteral("Уменьшить"));
	zoomIn->setAccessibleName(QStringLiteral("Увеличить"));
	tools->addWidget(zoomOut);
	tools->addWidget(zoomIn);
	tools->addWidget(divider());
	tools->addWidget(snap);
	tools->addSpacing(8);

	m_placementCanvas = new RoomCanvas(m_data, true);
	left->addWidget(m_placementCanvas, 1);

	auto side = panel(columns);
	side->addWidget(label(QStringLiteral("Не на схеме"), "heading"));
	auto hint = label(QStringLiteral("Перетащите ПК на свободное место"), "muted");
	hint->setWordWrap(true);
	side->addWidget(hint);
	m_allPlaced = label(QStringLiteral("Все компьютеры на схеме."), "muted");
	m_allPlaced->setWordWrap(true);
	side->addWidget(m_allPlaced);
	m_unplaced = new ComputerList_;
	m_unplaced->setObjectName(QStringLiteral("unplaced"));
	m_unplaced->setAccessibleName(QStringLiteral("Компьютеры не на схеме"));
	m_unplaced->setDragEnabled(true);
	m_unplaced->setIconSize({20, 20});
	side->addWidget(m_unplaced, 1);

	// действия выбранного стола или ПК
	m_seatBox = new QWidget;
	m_seatBox->setObjectName(QStringLiteral("seatBox"));
	auto seat = new QVBoxLayout(m_seatBox);
	seat->setContentsMargins(0, 0, 0, 0);
	seat->setSpacing(8);
	seat->addWidget(separator());
	m_placementName = label({}, "subheading");
	m_rotateButton = button(QStringLiteral("Повернуть на 90°"), "rotate");
	setPicture(m_rotateButton, Icon::Rotate);
	m_removeButton = button(QStringLiteral("Убрать с плана"), "removeSeat");
	seat->addWidget(m_placementName);
	seat->addWidget(m_rotateButton);
	seat->addWidget(m_removeButton);
	side->addWidget(m_seatBox);

	const auto leave = [this]() {
		const auto location = m_location;
		if (leaveEditor())
		{
			showRoom(location);
		}
	};
	connect(back, &QPushButton::clicked, this, leave);
	connect(cancel, &QPushButton::clicked, this, [this, leave]() {
		m_dirty = false;
		leave();
	});
	connect(save, &QPushButton::clicked, this, &MapWidget::savePlacement);
	connect(m_placementSelectTool, &QPushButton::clicked, this, [this]() { m_placementCanvas->setTool(RoomCanvas::Tool::Select); });
	connect(desk, &QPushButton::clicked, this, [this]() { m_placementCanvas->setTool(RoomCanvas::Tool::Desk); });
	connect(door, &QPushButton::clicked, this, [this]() { m_placementCanvas->setTool(RoomCanvas::Tool::Door); });
	connect(snap, &QCheckBox::toggled, this, [this](bool on) { m_placementCanvas->setSnap(on); });
	connect(zoomOut, &QPushButton::clicked, this, [this]() { m_placementCanvas->zoom(0.85); });
	connect(zoomIn, &QPushButton::clicked, this, [this]() { m_placementCanvas->zoom(1 / 0.85); });
	connect(m_rotateButton, &QPushButton::clicked, this, [this]() { m_placementCanvas->rotateSelected(); });
	connect(m_removeButton, &QPushButton::clicked, this, [this]() { m_placementCanvas->removeSelected(); });
	connect(m_placementCanvas, &RoomCanvas::changed, this, [this]() {
		m_dirty = true;
		refreshUnplaced();
	});
	connect(m_placementCanvas, &RoomCanvas::selectionChanged, this, &MapWidget::refreshUnplaced);

	return page;
}



void MapWidget::refresh()
{
	switch (currentIndex())
	{
	case OverviewPage:
	{
		// каталог Veyon может обновиться, пока карта открыта
		const auto total = [this]() {
			qsizetype count = 0;
			for (const auto& location : std::as_const(m_locations))
			{
				count += location.computers.size() + 1;
			}
			return count;
		};
		const auto previous = total();
		m_locations = m_data.locations();
		if (previous != total())
		{
			refreshWatch();
		}
		refreshOverview();
		m_floorCanvas->update();
		break;
	}
	case RoomPage:
		refreshRoom();
		m_roomCanvas->update();
		break;
	case PlacementPage:
		m_placementCanvas->update();
		break;
	default:
		break;
	}
}



void MapWidget::refreshWatch()
{
	if (m_active == false)
	{
		return;
	}

	ComputerList computers;
	if (currentIndex() == OverviewPage && m_floor < m_plan.floors.size())
	{
		for (const auto& room : std::as_const(m_plan.floors[m_floor].rooms))
		{
			computers += m_data.location(room.location).computers;
		}
	}
	else if (currentIndex() == RoomPage || currentIndex() == PlacementPage)
	{
		computers = m_data.location(m_location).computers;
	}

	m_data.watch(computers, currentIndex() == RoomPage);
}



const FloorRoom* MapWidget::selectedRoom() const
{
	if (m_floor >= m_plan.floors.size())
	{
		return nullptr;
	}
	const auto index = m_floorCanvas->selected();
	const auto& rooms = m_plan.floors.at(m_floor).rooms;
	return index >= 0 && index < rooms.size() ? &rooms.at(index) : nullptr;
}



QString MapWidget::roomTitle(QUuid location) const
{
	for (const auto& floor : m_plan.floors)
	{
		for (const auto& room : floor.rooms)
		{
			if (room.location == location && room.number.isEmpty() == false)
			{
				return QStringLiteral("Кабинет %1").arg(room.number);
			}
		}
	}
	return m_data.location(location).name;
}



static int onlineCount(const MapData& data, const ComputerList& computers)
{
	int count = 0;
	for (const auto& computer : computers)
	{
		count += data.state(computer.networkObjectUid()) == ComputerControlInterface::State::Connected ? 1 : 0;
	}
	return count;
}



void MapWidget::refreshOverview()
{
	QString hint;
	if (m_plan.floors.isEmpty())
	{
		hint = m_data.isAdministrator() ? QStringLiteral("Этажей пока нет. Нажмите «Настроить этаж».")
										: QStringLiteral("Карта ещё не загружена: «Настройки» → «Схемы этажей» → «Загрузить из файла…».");
	}
	else if (m_floor < m_plan.floors.size() && m_plan.floors[m_floor].rooms.isEmpty())
	{
		hint = QStringLiteral("На этом этаже ещё нет кабинетов.");
	}
	m_overviewHint->setText(hint);

	const auto room = selectedRoom();
	if (room == nullptr)
	{
		m_openRoomButton->setEnabled(false);
		m_roomCallout->hide();
		return;
	}

	const auto location = m_data.location(room->location);
	const auto linked = location.uid.isNull() == false;
	const auto boards = boardCount(location.name);
	const auto online = onlineCount(m_data, location.computers) + boards.first;
	m_roomName->setText(QStringLiteral("Кабинет %1").arg(room->number));
	m_roomSummary->setText(linked ? QStringLiteral("<span style='color:%1'>%2 в сети</span> · "
												   "<span style='color:%3'>%4 не в сети</span>%5")
										.arg(MapTheme::SuccessText.name()).arg(online)
										.arg(MapTheme::TextSecondary.name()).arg(location.computers.size() + boards.second - online)
										.arg(boards.second ? QStringLiteral("<br>Доска: %1").arg(boards.first ? QStringLiteral("в сети") : QStringLiteral("не в сети")) : QString())
								  : QStringLiteral("Не связан с Veyon"));
	m_openRoomButton->setEnabled(linked);
	m_roomCallout->pointAt(m_floorCanvas->selectedRect(), false);
}



void MapWidget::refreshRoom()
{
	const auto computers = m_data.location(m_location).computers;
	// доски кабинета считаются вместе с ПК: включена - «в сети», выключена или закрыто приложение - «не в сети»
	const auto boards = boardCount(m_data.location(m_location).name);
	const auto online = onlineCount(m_data, computers) + boards.first;
	m_onlineChip->setText(QStringLiteral("%1 в сети").arg(online));
	m_offlineChip->setText(QStringLiteral("%1 не в сети").arg(computers.size() + boards.second - online));
	m_onlineChip->setToolTip(boards.second ? QStringLiteral("Вместе с интерактивной доской") : QString());

	const auto selected = m_roomCanvas->selectedComputer();
	QString name;
	for (const auto& computer : computers)
	{
		if (computer.networkObjectUid() == selected)
		{
			name = computer.displayName();
		}
	}
	m_computerName->setText(name);

	const auto state = m_data.state(selected);
	const auto connected = name.isEmpty() == false && state == ComputerControlInterface::State::Connected;
	const auto kind = name.isEmpty() ? QStringLiteral("offline") : MapData::stateKind(state);
	if (m_computerState->property("kind").toString() != kind)
	{
		m_computerState->setProperty("kind", kind);
		m_computerState->style()->unpolish(m_computerState);
		m_computerState->style()->polish(m_computerState);
	}
	m_computerState->setText(QStringLiteral("● ") + MapData::stateText(state));

	// кнопка скрыта, если функция запрещена в настройках, и неактивна без подключения
	m_viewButton->setVisible(m_data.remoteFeature(false).isValid());
	m_controlButton->setVisible(m_data.remoteFeature(true).isValid());
	m_viewButton->setEnabled(connected);
	m_controlButton->setEnabled(connected);
	m_computerCallout->pointAt(name.isEmpty() ? QRectF() : m_roomCanvas->selectedRect(), true);

	m_roomInterfaces = m_data.interfaces(computers);
	const auto features = m_data.master().features();
	m_roomScreenshot->setVisible(std::any_of(features.begin(), features.end(), [](const Feature& item) {
		return item.name() == QStringLiteral("Screenshot");
	}));
	const auto selection = selectedInterfaces();
	m_roomScreenshot->setEnabled(CommandBar::connectedCount(m_data, selection.isEmpty() ? m_roomInterfaces : selection) > 0);
	m_commandBar->refresh();
}



void MapWidget::runInRoom(const Feature& item)
{
	refreshRoom();
	const auto selection = selectedInterfaces();
	const auto computers = selection.isEmpty() ? m_roomInterfaces : selection;

	m_data.keep(computers);
	CommandBar::runOn(m_data.master(), item, computers);
	refreshRoom();
}



void MapWidget::refreshEditorPanel()
{
	const auto index = m_editorCanvas->selected();
	const auto room = index >= 0 && index < m_editedFloor.rooms.size() ? m_editedFloor.rooms.at(index) : FloorRoom{};
	const auto selected = index >= 0;

	if (m_numberEdit->text() != room.number)
	{
		m_numberEdit->setText(room.number);
	}
	m_numberEdit->setEnabled(selected);
	m_locationBox->setEnabled(selected);
	m_roomFields->setVisible(selected);
	m_editorHint->setVisible(selected == false);
	m_editedRoomName->setText(QStringLiteral("Кабинет %1").arg(room.number));
	m_locationBox->setCurrentIndex(std::max(0, m_locationBox->findData(room.location)));
	m_openPlacementButton->setEnabled(selected && room.location.isNull() == false);
	m_deleteRoomButton->setEnabled(selected);
}



void MapWidget::refreshUnplaced()
{
	const auto computers = m_data.location(m_location).computers;
	const auto selected = m_placementCanvas->selectedComputer();

	QString name = QStringLiteral("Стол");
	m_unplaced->clear();
	for (const auto& computer : computers)
	{
		const auto uid = computer.networkObjectUid();
		if (uid == selected)
		{
			name = computer.displayName();
		}
		if (m_editedLayout.computers.contains(uid) == false)
		{
			const auto online = m_data.state(uid) == ComputerControlInterface::State::Connected;
			auto item = new QListWidgetItem(MapTheme::icon(online ? Icon::Monitor : Icon::MonitorOff,
														   online ? MapTheme::Success : MapTheme::Offline),
											computer.displayName(), m_unplaced);
			item->setData(Qt::UserRole, uid);
		}
	}

	m_placementName->setText(name);
	m_seatBox->setVisible(m_placementCanvas->hasSelection());
	m_allPlaced->setVisible(m_unplaced->count() == 0);
}



void MapWidget::setFloorIndex(int index)
{
	m_floor = qBound(0, index, std::max(0, int(m_plan.floors.size()) - 1));
	m_locations = m_data.locations();

	const QSignalBlocker blocker(m_floorBox);
	m_floorBox->clear();
	for (const auto& floor : std::as_const(m_plan.floors))
	{
		m_floorBox->addItem(floor.name);
	}
	if (m_data.isAdministrator())
	{
		m_floorBox->addItem(QStringLiteral("+ Добавить этаж"));
	}
	m_floorBox->setCurrentIndex(m_plan.floors.isEmpty() ? -1 : m_floor);
	m_floorBox->setPlaceholderText(QStringLiteral("Нет этажей"));
	m_editFloorButton->setVisible(m_data.isAdministrator());
	for (auto action : {m_renameFloorButton, m_deleteFloorButton})
	{
		action->setVisible(m_data.isAdministrator() && m_floor < m_plan.floors.size());
	}

	if (m_floor < m_plan.floors.size())
	{
		m_floorCanvas->setFloor(&m_plan.floors[m_floor], background(m_plan.floors[m_floor].background));
	}
	else
	{
		m_floorCanvas->setFloor(nullptr, {});
	}

	refreshWatch();
	refreshOverview();
}



void MapWidget::search(const QString& text)
{
	const auto needle = text.trimmed();
	if (needle.isEmpty())
	{
		return;
	}

	for (int floor = 0; floor < m_plan.floors.size(); ++floor)
	{
		const auto& rooms = m_plan.floors[floor].rooms;
		for (int index = 0; index < rooms.size(); ++index)
		{
			const auto location = m_data.location(rooms[index].location);
			auto found = rooms[index].number.contains(needle, Qt::CaseInsensitive) ||
						 location.name.contains(needle, Qt::CaseInsensitive);
			for (const auto& computer : location.computers)
			{
				found = found || computer.displayName().contains(needle, Qt::CaseInsensitive);
			}

			if (found)
			{
				if (floor != m_floor)
				{
					setFloorIndex(floor);
				}
				m_floorCanvas->setSelected(index);
				return;
			}
		}
	}
}



void MapWidget::renameCurrentFloor()
{
	if (m_data.isAdministrator() == false || m_floor >= m_plan.floors.size())
	{
		return;
	}

	const auto name = askFloorName(this, m_plan.floors[m_floor].name);
	if (name.isEmpty() == false && name != m_plan.floors[m_floor].name)
	{
		m_plan.floors[m_floor].name = name;
		store();
		setFloorIndex(m_floor);
	}
}



void MapWidget::deleteCurrentFloor()
{
	if (m_data.isAdministrator() == false || m_floor >= m_plan.floors.size() ||
		confirmFloorRemoval(this, m_plan.floors[m_floor].name) == false)
	{
		return;
	}

	// холст держит указатель на удаляемый этаж
	m_floorCanvas->setFloor(nullptr, {});
	m_plan.floors.removeAt(m_floor);
	store();
	setFloorIndex(0);
}



void MapWidget::addFloor()
{
	const auto name = askFloorName(this, QStringLiteral("%1 этаж").arg(m_plan.floors.size() + 1), true);
	if (name.isEmpty())
	{
		setFloorIndex(m_floor);
		return;
	}

	Floor floor;
	floor.name = name;
	// append может переместить этажи в памяти, а холст держит указатель
	m_floorCanvas->setFloor(nullptr, {});
	m_plan.floors.append(floor);
	store();
	setFloorIndex(int(m_plan.floors.size()) - 1);
	editFloor();
}



void MapWidget::loadBoards()
{
	if (BoardHost::castOnly() == false)
	{
		return; // доски на схеме - только в версии с трансляцией (caspian-host.exe рядом с Master)
	}
	if (m_boardHost == nullptr)
	{
		m_boardHost = new BoardHost(this);
		m_boardTimer.setInterval(5000);
		connect(&m_boardTimer, &QTimer::timeout, this, &MapWidget::loadBoards);
		connect(m_boardHost, &BoardHost::changed, this, [this]() {
			// программа трансляции стала готова: состояние досок - сразу, а не через 5 с (на схеме этажа их иначе не было видно)
			if (m_boardHost->state().ready && (m_boardTimer.isActive() == false || m_boardRows.isEmpty()))
			{
				m_boardTimer.start();
				loadBoards();
			}
		});
		m_boardHost->begin(false);
		// таймер идёт всё время, пока открыта «Карта кабинетов»: иначе первый вызов, пришедший до показа окна, его
		// останавливал, и доски на схеме этажа появлялись только после захода в кабинет
		m_boardTimer.start();
		if (m_boardHost->state().ready == false)
		{
			return;
		}
	}
	if (m_active == false)
	{
		m_boardTimer.stop();
		return;
	}
	if (isVisible() == false)
	{
		// окно ещё не показано (запуск Master): повторить, как только карта появится, а не через 5 с
		if (m_boardRows.isEmpty())
		{
			QTimer::singleShot(500, this, &MapWidget::loadBoards);
		}
		return;
	}
	if (m_boardTimer.isActive() == false)
	{
		m_boardTimer.start();
	}
	if (m_boardHost->state().ready == false)
	{
		return;
	}
	m_boardHost->call(QStringLiteral("/api/cast"), {}, [this](const QJsonObject& cast, const QString& error) {
		if (error.isEmpty() == false)
		{
			return;
		}
		m_boardRows.clear();
		for (const auto& value : cast.value(QStringLiteral("devices")).toArray())
		{
			const auto device = value.toObject();
			m_boardRows.append({device.value(QStringLiteral("dev_id")).toString(), device.value(QStringLiteral("name")).toString(),
								device.value(QStringLiteral("room")).toString(), device.value(QStringLiteral("ip")).toString(),
								BoardRegistry::normalMac(device.value(QStringLiteral("mac")).toString()),
								device.value(QStringLiteral("online")).toBool(), device.value(QStringLiteral("viewing")).toBool()});
		}
		// доски из Configurator: кабинет и MAC - оттуда; заведённая, но не привязанная - тоже на схеме (серая)
		m_locations = m_data.locations();
		for (const auto& location : std::as_const(m_locations))
		{
			for (const auto& entry : location.boards)
			{
				const auto mac = BoardRegistry::normalMac(entry.macAddress());
				bool linked = false;
				for (auto& row : m_boardRows)
				{
					if ((mac.isEmpty() == false && row.mac == mac) || (entry.hostName().isEmpty() == false && row.ip == entry.hostName()))
					{
						row.room = location.name;
						if (row.mac.isEmpty())
						{
							row.mac = mac;
						}
						linked = true;
					}
				}
				if (linked == false)
				{
					m_boardRows.append({QStringLiteral("cfg:") + entry.networkObjectUid().toString(), entry.displayName(), location.name,
										entry.hostName(), mac, false, false});
					// привязываем по ключу Veyon сами (если на доске загружен открытый ключ), как в «Трансляции»
					BoardAdopt::tryAdopt(*m_boardHost, entry.hostName(), mac, [this](bool ok) {
						if (ok)
						{
							loadBoards();
						}
					});
				}
			}
		}
		// для разбора «доска не видна на схеме»: что пришло от программы трансляции (пишется только при изменении)
		QString summary;
		for (const auto& row : std::as_const(m_boardRows))
		{
			summary += QStringLiteral("%1 [%2] %3%4; ").arg(row.name, row.room, row.online ? QStringLiteral("в сети") : QStringLiteral("не в сети"),
															row.live ? QStringLiteral(", показ") : QString());
		}
		if (summary != m_boardSummary)
		{
			m_boardSummary = summary;
			vWarning() << "доски для карты:" << summary << "кабинет на экране:" << m_data.location(m_location).name;
		}
		applyBoards();
		nextBoardShot();
	});
}



QUuid MapWidget::teacherRoom(QString* name) const
{
	const auto now = QDateTime::currentMSecsSinceEpoch();
	if (m_teacherRoomAt == 0 || now - m_teacherRoomAt > 30000)
	{
		m_teacherRoomAt = now;
		m_teacherRoom = findTeacherRoom(&m_teacherName);
	}
	if (name)
	{
		*name = m_teacherName;
	}
	return m_teacherRoom;
}



QUuid MapWidget::findTeacherRoom(QString* name) const
{
	// имя этого ПК без поиска в сети (в mapcheck подменяется)
	const auto local = qEnvironmentVariableIsSet("MAPCHECK_HOSTNAME") ? qEnvironmentVariable("MAPCHECK_HOSTNAME") : QHostInfo::localHostName();
	*name = local;
	const auto locations = m_locations.isEmpty() ? m_data.locations() : m_locations;
	// ПК преподавателя заведён в каталоге Veyon
	if (qEnvironmentVariableIsSet("MAPCHECK_HOSTNAME") == false)
	{
		const auto addresses = QNetworkInterface::allAddresses();
		for (const auto& location : locations)
		{
			for (const auto& computer : location.computers)
			{
				if (isOwnComputerName(computer.hostName(), local, addresses))
				{
					return location.uid;
				}
			}
		}
	}
	// номер кабинета в имени ПК: Teacher-604, 604-teacher, PREP604
	static const QRegularExpression digits(QStringLiteral("\\d{2,4}"));
	auto match = digits.globalMatch(local);
	while (match.hasNext())
	{
		const auto number = match.next().captured();
		const QRegularExpression word(QStringLiteral("(^|\\D)%1(\\D|$)").arg(number));
		for (const auto& location : locations)
		{
			if (word.match(location.name).hasMatch())
			{
				return location.uid;
			}
		}
		for (const auto& floor : m_plan.floors)
		{
			for (const auto& room : floor.rooms)
			{
				if (room.number.trimmed() == number && room.location.isNull() == false)
				{
					return room.location;
				}
			}
		}
	}
	return {};
}



QPair<int, int> MapWidget::boardCount(const QString& room) const
{
	int online = 0, total = 0;
	for (const auto& row : m_boardRows)
	{
		if (room.isEmpty() == false && row.room == room)
		{
			++total;
			online += row.online ? 1 : 0;
		}
	}
	return {online, total};
}



void MapWidget::applyBoards()
{
	// доска стоит в кабинете, который ей выбрали в «Трансляции» (по названию кабинета Veyon)
	const auto room = m_data.location(m_location).name;
	QList<RoomCanvas::BoardMark> marks;
	// проверка mapcheck room: ненастоящие доски «id|имя;...» в показанном кабинете
	for (const auto& item : qEnvironmentVariable("MAPCHECK_BOARDS").split(QLatin1Char(';'), Qt::SkipEmptyParts))
	{
		marks.append({item.section(QLatin1Char('|'), 0, 0), item.section(QLatin1Char('|'), 1, 1), item.section(QLatin1Char('|'), 2, 2) == QLatin1String("live"), true, {}});
	}
	for (const auto& row : std::as_const(m_boardRows))
	{
		if (room.isEmpty() == false && row.room == room)
		{
			marks.append({row.id, row.name, row.live, row.online, m_boardShots.value(row.id)});
		}
	}
	// этот ПК преподавателя - только в своём кабинете: где стоит, управлять им отсюда не нужно
	QString teacherName;
	if (m_location.isNull() == false && teacherRoom(&teacherName) == m_location)
	{
		RoomCanvas::BoardMark teacher;
		teacher.id = RoomCanvas::teacherId();
		teacher.name = teacherName;
		teacher.teacher = true;
		marks.append(teacher);
	}
	m_roomCanvas->setBoards(marks);
	m_placementCanvas->setBoards(marks);
	m_floorCanvas->update(); // значки досок на схеме этажа
	refreshBoardCallout();
	if (currentIndex() == RoomPage)
	{
		refreshRoom();
	}
	else if (currentIndex() == OverviewPage)
	{
		refreshOverview();
	}
}



// Экран доски на схеме: по одной доске за раз, каждая не чаще раза в 5 с. Доска, которая показывает этот ПК,
// не снимается: на её снимке снова этот экран со схемой, картинка уходила бы в «зеркало в зеркале»
void MapWidget::nextBoardShot()
{
	if (m_boardHost == nullptr || m_boardShotBusy || currentIndex() != RoomPage || m_boardHost->state().ready == false)
	{
		return;
	}
	const auto room = m_data.location(m_location).name;
	const auto now = QDateTime::currentMSecsSinceEpoch();
	QString pick;
	for (const auto& row : std::as_const(m_boardRows))
	{
		if (row.room == room && row.online && row.live == false && now - m_boardShotAt.value(row.id) > 5000)
		{
			pick = row.id;
			break;
		}
	}
	if (pick.isEmpty())
	{
		return;
	}
	m_boardShotBusy = true;
	m_boardShotAt[pick] = now;
	const auto body = QJsonDocument(QJsonObject{{QStringLiteral("dev_id"), pick}, {QStringLiteral("w"), 480}}).toJson(QJsonDocument::Compact);
	m_boardHost->callRaw(QStringLiteral("/api/board/shot"), body, [this, pick](const QByteArray& jpeg, const QString& error) {
		m_boardShotBusy = false;
		QPixmap picture;
		if (error.isEmpty() && picture.loadFromData(jpeg, "JPEG"))
		{
			m_boardShots[pick] = picture;
			applyBoards();
		}
		nextBoardShot();
	}, 8000);
}



void MapWidget::refreshBoardCallout()
{
	if (m_boardCallout == nullptr)
	{
		return;
	}
	const auto id = m_roomCanvas->selectedBoard();
	const BoardRow* row = nullptr;
	for (const auto& item : std::as_const(m_boardRows))
	{
		if (item.id == id)
		{
			row = &item;
		}
	}
	if (id.isEmpty() || row == nullptr || currentIndex() != RoomPage)
	{
		m_boardCallout->hide();
		return;
	}
	m_boardName->setText(QStringLiteral("Доска %1").arg(row->name));
	const auto kind = row->live ? QStringLiteral("online") : row->online ? QStringLiteral("online") : QStringLiteral("offline");
	if (m_boardState->property("kind").toString() != kind)
	{
		m_boardState->setProperty("kind", kind);
		m_boardState->style()->unpolish(m_boardState);
		m_boardState->style()->polish(m_boardState);
	}
	m_boardState->setText(row->live ? QStringLiteral("● Показывает экран этого ПК") : row->online ? QStringLiteral("● В сети") : QStringLiteral("● Не в сети"));
	m_boardCast->setText(row->live ? QStringLiteral("Остановить показ") : QStringLiteral("Показать мой экран"));
	// выключенной доске - «Включить», включённой - показ и «Выключить»
	m_boardWake->setVisible(row->online == false);
	m_boardPower->setVisible(row->online);
	m_boardCast->setEnabled(row->online);
	if (row->id.startsWith(QLatin1String("cfg:")))
	{
		// заведена в Configurator, но к этому ПК не привязана: экран и показ - после «Трансляция» → «Привязать»
		const auto why = BoardAdopt::lastError(row->ip, row->mac);
		m_boardState->setText(why.isEmpty() ? QStringLiteral("● Не привязана к этому ПК: привязываю по ключу…")
											: QStringLiteral("● Не привязана к этому ПК: %1").arg(why));
		m_boardState->setWordWrap(true);
		m_boardCast->setEnabled(false);
	}
	m_boardCast->setProperty("live", row->live);
	m_boardCallout->pointAt(m_roomCanvas->selectedBoardRect(), true);
}



QString MapWidget::backgroundDirectory() const
{
	return SharedPlan::imageDirectory(); // общая для всех учётных записей, как и сама схема
}



QImage MapWidget::background(const QString& fileName) const
{
	if (fileName.isEmpty())
	{
		return {};
	}

	QImage image(backgroundDirectory() + fileName);
	if (image.isNull())
	{
		// подложка, загруженная до общей папки, лежит в настройках этой учётной записи
		image = QImage(VeyonCore::filesystem().expandPath(VeyonCore::config().userConfigurationDirectory()) + QStringLiteral("/FloorPlans/") + fileName);
	}
	if (image.isNull())
	{
		// общий план можно разложить по компьютерам через папку шаблонов Veyon
		image = QImage(VeyonCore::filesystem().expandPath(VeyonCore::config().configurationTemplatesDirectory()) +
					   QStringLiteral("/FloorPlans/") + fileName);
	}
	return image;
}



void MapWidget::loadBackground()
{
	const auto fileName = QFileDialog::getOpenFileName(this, QStringLiteral("Загрузить подложку"), QDir::homePath(),
													   QStringLiteral("Изображения (*.png *.jpg *.jpeg *.bmp)"));
	if (fileName.isEmpty())
	{
		return;
	}

	QImageReader reader(fileName);
	reader.setAutoTransform(true);
	auto image = reader.read();
	if (image.isNull())
	{
		QMessageBox::warning(this, QStringLiteral("Подложка"), QStringLiteral("Не удалось прочитать изображение."));
		return;
	}
	if (image.width() > 3000 || image.height() > 3000)
	{
		image = image.scaled(3000, 3000, Qt::KeepAspectRatio, Qt::SmoothTransformation);
	}

	const auto name = QUuid::createUuid().toString(QUuid::WithoutBraces) + QStringLiteral(".png");
	if (QDir().mkpath(backgroundDirectory()) == false || image.save(backgroundDirectory() + name) == false)
	{
		QMessageBox::warning(this, QStringLiteral("Подложка"), QStringLiteral("Не удалось сохранить подложку."));
		return;
	}

	m_editedFloor.background = name;
	m_editedFloor.showBackground = true;
	m_showBackground->setChecked(true);
	const auto selected = m_editorCanvas->selected();
	m_editorCanvas->setFloor(&m_editedFloor, image);
	m_editorCanvas->setSelected(selected);
	m_dirty = true;
}



bool MapWidget::store()
{
	SharedPlan::write(m_config, m_plan.toJson()); // общая для всех учётных записей и личная копия
	if (m_config.isStoreWritable() == false)
	{
		QMessageBox::warning(this, QStringLiteral("Сохранение"),
							 QStringLiteral("Нет доступа на запись в файл настроек. Схема пропадёт после перезапуска."));
		return false;
	}
	m_config.flushStore();
	return true;
}



bool MapWidget::saveFloor()
{
	if (m_floor >= m_plan.floors.size())
	{
		return false;
	}

	m_plan.floors[m_floor] = m_editedFloor;
	if (store() == false)
	{
		return false;
	}
	m_dirty = false;
	return true;
}



void MapWidget::savePlacement()
{
	m_plan.rooms[m_location] = m_editedLayout;
	if (store())
	{
		m_dirty = false;
		showRoom(m_location);
	}
}



void MapWidget::paintRoomComputers(QPainter& painter, const FloorRoom& room, const QRectF& rect)
{
	if (room.location.isNull())
	{
		return;
	}

	ComputerList computers;
	for (const auto& location : std::as_const(m_locations))
	{
		if (location.uid == room.location)
		{
			computers = location.computers;
		}
	}

	QList<QUuid> uids;
	for (const auto& computer : std::as_const(computers))
	{
		uids.append(computer.networkObjectUid());
	}

	// та же расстановка, что и на экране кабинета, вписанная в границы на плане
	const auto seats = FloorPlan::arrange(m_plan.rooms.value(room.location), uids);
	const auto area = rect.adjusted(3, 3, -3, -3);
	const auto toArea = [&area](QPointF position) {
		return QPointF(area.left() + position.x() / FloorPlan::RoomWidth * area.width(), area.top() + position.y() / FloorPlan::RoomHeight * area.height());
	};
	// этот ПК преподавателя - только в своём кабинете, на месте из «Расстановки»
	const bool teacherHere = room.location == teacherRoom();
	const auto teacherSeat = RoomCanvas::teacherSeat(m_plan.rooms.contains(room.location) ? &m_plan.rooms[room.location] : nullptr);
	// значок не крупнее самого тесного промежутка между местами: соседние ПК не налезают друг на друга
	QList<QPointF> points;
	for (const auto& seat : seats)
	{
		points.append(toArea(seat.position));
	}
	if (teacherHere)
	{
		points.append(toArea(teacherSeat.position));
	}
	auto size = qBound(9.0, std::min(rect.width() / 7, rect.height() / 5), 26.0);
	for (int i = 0; i < points.size(); ++i)
	{
		for (int j = i + 1; j < points.size(); ++j)
		{
			const auto gap = std::max(std::abs(points[i].x() - points[j].x()), std::abs(points[i].y() - points[j].y()));
			size = std::min(size, std::max(6.0, gap - 1));
		}
	}

	for (auto it = seats.constBegin(); it != seats.constEnd(); ++it)
	{
		const auto center = toArea(it->position);
		const auto online = m_data.state(it.key()) == ComputerControlInterface::State::Connected;
		MapTheme::paintIcon(painter, online ? Icon::Monitor : Icon::MonitorOff,
							{center.x() - size / 2, center.y() - size / 2, size, size},
							online ? MapTheme::Success : MapTheme::Offline);
	}

	// этот ПК преподавателя - такой же значок монитора, как у ПК, оранжевый
	if (teacherHere)
	{
		const auto center = toArea(teacherSeat.position);
		MapTheme::paintIcon(painter, Icon::Monitor, {center.x() - size / 2, center.y() - size / 2, size, size}, MapTheme::PrimaryText);
	}

	// интерактивные доски кабинета - широкий значок на их месте у стены: зелёный в сети, серый нет, оранжевый - показывает этот ПК
	QString roomName;
	for (const auto& location : std::as_const(m_locations))
	{
		if (location.uid == room.location)
		{
			roomName = location.name;
		}
	}
	const auto layout = m_plan.rooms.value(room.location);
	int index = 0;
	for (const auto& board : std::as_const(m_boardRows))
	{
		if (roomName.isEmpty() || board.room != roomName)
		{
			continue;
		}
		QPointF position(FloorPlan::RoomWidth * (0.5 + 0.3 * index++), 40);
		int rotation = 0;
		if (layout.boards.contains(board.id))
		{
			position = layout.boards.value(board.id).position;
			rotation = layout.boards.value(board.id).rotation;
		}
		const QPointF center(area.left() + position.x() / FloorPlan::RoomWidth * area.width(),
							 area.top() + position.y() / FloorPlan::RoomHeight * area.height());
		QSizeF mark(size * 2.4, std::max(size * 0.7, 8.0));
		if (rotation % 180 != 0)
		{
			mark.transpose();
		}
		QRectF box(center - QPointF(mark.width() / 2, mark.height() / 2), mark);
		box.moveLeft(qBound(area.left(), box.left(), area.right() - box.width()));
		box.moveTop(qBound(area.top(), box.top(), area.bottom() - box.height()));
		// выключенная - светлая с тёмно-серой рамкой: сплошная серая полоса терялась среди серых значков ПК и стены
		if (board.online || board.live)
		{
			painter.setPen(QPen(MapTheme::Surface, 1.5));
			painter.setBrush(board.live ? MapTheme::Primary : MapTheme::Success);
		}
		else
		{
			painter.setPen(QPen(MapTheme::TextSecondary, 1.5));
			painter.setBrush(MapTheme::Neutral);
		}
		painter.drawRoundedRect(box, 3, 3);
	}
}
