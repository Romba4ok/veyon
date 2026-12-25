// SPDX-License-Identifier: GPL-2.0-or-later

#include "AndroidDevicesPage.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QTableWidget>
#include <QVBoxLayout>

#include "AndroidDevices.h"
#include "MapTheme.h"

namespace
{
enum Column { Name, Room, Mac, Ip, Columns };

const QString& directoryKey()
{
	static const QString k = QStringLiteral("NetworkObjects");
	return k;
}

const QString& directoryGroup()
{
	static const QString g = QStringLiteral("BuiltinDirectory");
	return g;
}

// встроенный каталог Veyon: тип 2 - кабинет, 3 - компьютер
QJsonArray directory()
{
	return VeyonCore::config().value(directoryKey(), directoryGroup(), QJsonArray()).toJsonArray();
}

bool looksLikeBoard(const QString& name)
{
	static const QRegularExpression named(QStringLiteral("^\\s*(доска|board|интерактивн)"), QRegularExpression::CaseInsensitiveOption);
	return named.match(name).hasMatch();
}
}


AndroidDevicesPage::AndroidDevicesPage(QWidget* parent) :
	ConfigurationPage(parent),
	m_table(new QTableWidget(0, Columns)),
	m_migrate(new QPushButton(QStringLiteral("Перенести доски из «Кабинетов и компьютеров»"))),
	m_hint(new QLabel)
{
	setWindowTitle(QStringLiteral("Android-устройства"));
	setWindowIcon(MapTheme::icon(MapTheme::Icon::Device));

	auto layout = new QVBoxLayout(this);
	auto intro = new QLabel(QStringLiteral(
		"Интерактивные доски с CaspianScreen - отдельно от компьютеров. Укажите кабинет и MAC-адрес доски (IP можно не указывать: "
		"доска находится по MAC). Master на ПК с закрытым ключом Veyon сам найдёт доску и привяжет её, если в приложении на доске "
		"загружен открытый ключ той же пары (CaspianScreen → «Ключ администратора»). Кабинеты - те же, что в «Кабинетах и компьютерах»."));
	intro->setWordWrap(true);
	layout->addWidget(intro);

	m_table->setHorizontalHeaderLabels({QStringLiteral("Название"), QStringLiteral("Кабинет"), QStringLiteral("MAC-адрес"),
										QStringLiteral("IP-адрес (необязательно)")});
	m_table->horizontalHeader()->setSectionResizeMode(Name, QHeaderView::Stretch);
	m_table->horizontalHeader()->setSectionResizeMode(Room, QHeaderView::ResizeToContents);
	m_table->horizontalHeader()->setSectionResizeMode(Mac, QHeaderView::ResizeToContents);
	m_table->horizontalHeader()->setSectionResizeMode(Ip, QHeaderView::ResizeToContents);
	m_table->verticalHeader()->hide();
	m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
	layout->addWidget(m_table, 1);

	m_hint->setWordWrap(true);
	layout->addWidget(m_hint);

	auto buttons = new QHBoxLayout;
	auto add = new QPushButton(QStringLiteral("Добавить устройство"));
	auto remove = new QPushButton(QStringLiteral("Удалить"));
	buttons->addWidget(add);
	buttons->addWidget(remove);
	buttons->addStretch();
	buttons->addWidget(m_migrate);
	layout->addLayout(buttons);

	connect(add, &QPushButton::clicked, this, &AndroidDevicesPage::addDevice);
	connect(remove, &QPushButton::clicked, this, &AndroidDevicesPage::removeDevice);
	connect(m_migrate, &QPushButton::clicked, this, &AndroidDevicesPage::migrate);
	connect(m_table, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* item) {
		if (m_filling)
		{
			return;
		}
		if (item->column() == Mac && item->text().isEmpty() == false)
		{
			const auto mac = AndroidDevices::normalMac(item->text());
			const QSignalBlocker blocker(m_table);
			item->setText(mac.isEmpty() ? item->text() : mac);
			item->setForeground(mac.isEmpty() ? QColor(0xC6, 0x28, 0x28) : palette().text().color());
			item->setToolTip(mac.isEmpty() ? QStringLiteral("Не похоже на MAC-адрес. Пример: 78:22:88:AA:E8:63") : QString());
		}
		store();
	});

	fill();
}


void AndroidDevicesPage::resetWidgets()
{
	fill();
}


QList<QPair<QUuid, QString>> AndroidDevicesPage::locations() const
{
	QList<QPair<QUuid, QString>> list;
	for (const auto& value : directory())
	{
		const auto o = value.toObject();
		if (o.value(QStringLiteral("Type")).toInt() == 2)
		{
			list.append({QUuid(o.value(QStringLiteral("Uid")).toString()), o.value(QStringLiteral("Name")).toString()});
		}
	}
	return list;
}


int AndroidDevicesPage::boardsAmongComputers() const
{
	int count = 0;
	for (const auto& value : directory())
	{
		const auto o = value.toObject();
		count += o.value(QStringLiteral("Type")).toInt() == 3 && looksLikeBoard(o.value(QStringLiteral("Name")).toString()) ? 1 : 0;
	}
	return count;
}


void AndroidDevicesPage::fill()
{
	m_filling = true;
	const auto rooms = locations();
	const auto devices = AndroidDevices::load();
	m_table->setRowCount(0);
	for (const auto& device : devices)
	{
		const int row = m_table->rowCount();
		m_table->insertRow(row);
		auto name = new QTableWidgetItem(device.name);
		name->setData(Qt::UserRole, device.uid.toString());
		m_table->setItem(row, Name, name);
		m_table->setItem(row, Mac, new QTableWidgetItem(device.mac));
		m_table->setItem(row, Ip, new QTableWidgetItem(device.ip));
		auto room = new QComboBox;
		room->addItem(QStringLiteral("— выберите кабинет —"), QString());
		for (const auto& [uid, title] : rooms)
		{
			room->addItem(title, uid.toString());
		}
		room->setCurrentIndex(qMax(0, room->findData(device.location.toString())));
		connect(room, &QComboBox::currentIndexChanged, this, [this]() { store(); });
		m_table->setCellWidget(row, Room, room);
	}
	const int old = boardsAmongComputers();
	m_migrate->setVisible(old > 0);
	m_hint->setText(rooms.isEmpty() ? QStringLiteral("Сначала заведите кабинеты в «Кабинетах и компьютерах».")
					: old > 0		? QStringLiteral("Среди компьютеров заведено досок: %1. Перенесите их сюда, чтобы они не смешивались с ПК.").arg(old)
									: QString());
	m_hint->setVisible(m_hint->text().isEmpty() == false);
	m_filling = false;
}


void AndroidDevicesPage::store()
{
	QList<AndroidDevices::Device> list;
	for (int row = 0; row < m_table->rowCount(); ++row)
	{
		const auto text = [this, row](int column) { return m_table->item(row, column) ? m_table->item(row, column)->text().trimmed() : QString(); };
		const auto room = qobject_cast<QComboBox*>(m_table->cellWidget(row, Room));
		auto uid = QUuid(m_table->item(row, Name) ? m_table->item(row, Name)->data(Qt::UserRole).toString() : QString());
		if (uid.isNull())
		{
			uid = QUuid::createUuid();
			if (m_table->item(row, Name))
			{
				const QSignalBlocker blocker(m_table);
				m_table->item(row, Name)->setData(Qt::UserRole, uid.toString());
			}
		}
		const auto mac = AndroidDevices::normalMac(text(Mac));
		list.append({uid, text(Name), QUuid(room ? room->currentData().toString() : QString()), mac.isEmpty() ? text(Mac) : mac, text(Ip)});
	}
	AndroidDevices::save(list);
	Q_EMIT widgetsChanged();
}


void AndroidDevicesPage::addDevice()
{
	auto list = AndroidDevices::load();
	list.append({QUuid::createUuid(), QStringLiteral("Доска %1").arg(list.size() + 1), {}, {}, {}});
	AndroidDevices::save(list);
	fill();
	m_table->setCurrentCell(m_table->rowCount() - 1, Name);
	m_table->editItem(m_table->item(m_table->rowCount() - 1, Name));
}


void AndroidDevicesPage::removeDevice()
{
	const int row = m_table->currentRow();
	if (row < 0)
	{
		return;
	}
	const auto name = m_table->item(row, Name) ? m_table->item(row, Name)->text() : QString();
	if (QMessageBox::question(this, QStringLiteral("Удалить устройство"),
							  QStringLiteral("Удалить «%1»? Master перестанет привязывать эту доску.").arg(name)) != QMessageBox::Yes)
	{
		return;
	}
	m_table->removeRow(row);
	store();
}


void AndroidDevicesPage::migrate()
{
	auto objects = directory();
	auto list = AndroidDevices::load();
	QJsonArray kept;
	int moved = 0;
	for (const auto& value : objects)
	{
		const auto o = value.toObject();
		if (o.value(QStringLiteral("Type")).toInt() == 3 && looksLikeBoard(o.value(QStringLiteral("Name")).toString()))
		{
			list.append({QUuid(o.value(QStringLiteral("Uid")).toString()), o.value(QStringLiteral("Name")).toString(),
						 QUuid(o.value(QStringLiteral("ParentUid")).toString()), AndroidDevices::normalMac(o.value(QStringLiteral("MacAddress")).toString()),
						 o.value(QStringLiteral("HostAddress")).toString()});
			++moved;
			continue;
		}
		kept.append(value);
	}
	if (moved == 0)
	{
		return;
	}
	VeyonCore::config().setValue(directoryKey(), kept, directoryGroup());
	AndroidDevices::save(list);
	fill();
	Q_EMIT widgetsChanged();
	QMessageBox::information(this, QStringLiteral("Android-устройства"),
							 QStringLiteral("Перенесено досок: %1. Нажмите «Применить». Список «Кабинеты и компьютеры» обновится после перезапуска Configurator.").arg(moved));
}
