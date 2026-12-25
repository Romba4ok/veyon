// SPDX-License-Identifier: GPL-2.0-or-later

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <cmath>

#include "FloorPlan.h"


static QJsonArray seatToJson(const Seat& seat)
{
	return {seat.position.x(), seat.position.y(), seat.rotation};
}


static Seat seatFromJson(const QJsonValue& value)
{
	const auto array = value.toArray();
	return {{qBound(0.0, array.at(0).toDouble(), FloorPlan::RoomWidth),
			 qBound(0.0, array.at(1).toDouble(), FloorPlan::RoomHeight)},
			array.at(2).toInt() % 360};
}



QString FloorPlan::toJson() const
{
	QJsonArray floorArray;
	for (const auto& floor : floors)
	{
		QJsonArray roomArray;
		for (const auto& room : floor.rooms)
		{
			roomArray.append(QJsonObject{
				{QStringLiteral("number"), room.number},
				{QStringLiteral("location"), room.location.toString()},
				{QStringLiteral("rect"), QJsonArray{room.rect.x(), room.rect.y(), room.rect.width(), room.rect.height()}}});
		}
		floorArray.append(QJsonObject{
			{QStringLiteral("name"), floor.name},
			{QStringLiteral("background"), floor.background},
			{QStringLiteral("showBackground"), floor.showBackground},
			{QStringLiteral("transparency"), floor.transparency},
			{QStringLiteral("rooms"), roomArray}});
	}

	QJsonObject layouts;
	for (auto it = rooms.constBegin(); it != rooms.constEnd(); ++it)
	{
		QJsonObject computers;
		for (auto seat = it->computers.constBegin(); seat != it->computers.constEnd(); ++seat)
		{
			computers[seat.key().toString()] = seatToJson(seat.value());
		}
		QJsonArray desks;
		for (const auto& desk : it->desks)
		{
			desks.append(seatToJson(desk));
		}
		QJsonObject boards;
		for (auto seat = it->boards.constBegin(); seat != it->boards.constEnd(); ++seat)
		{
			boards[seat.key()] = seatToJson(seat.value());
		}
		layouts[it.key().toString()] = QJsonObject{
			{QStringLiteral("computers"), computers},
			{QStringLiteral("boards"), boards},
			{QStringLiteral("desks"), desks},
			{QStringLiteral("doorSide"), it->doorSide},
			{QStringLiteral("doorPosition"), it->doorPosition}};
	}

	return QString::fromUtf8(QJsonDocument(QJsonObject{
		{QStringLiteral("version"), 1},
		{QStringLiteral("floors"), floorArray},
		{QStringLiteral("rooms"), layouts}}).toJson(QJsonDocument::Compact));
}



FloorPlan FloorPlan::fromJson(const QString& json)
{
	FloorPlan plan;
	const auto root = QJsonDocument::fromJson(json.toUtf8()).object();

	const auto floorArray = root[QStringLiteral("floors")].toArray();
	for (const auto& value : floorArray)
	{
		const auto object = value.toObject();
		Floor floor;
		floor.name = object[QStringLiteral("name")].toString();
		// только имя файла: путь из настроек не должен уводить за пределы папки подложек
		floor.background = object[QStringLiteral("background")].toString().section(QLatin1Char('/'), -1).section(QLatin1Char('\\'), -1);
		floor.showBackground = object[QStringLiteral("showBackground")].toBool(true);
		floor.transparency = qBound(0, object[QStringLiteral("transparency")].toInt(), 90);

		const auto roomArray = object[QStringLiteral("rooms")].toArray();
		for (const auto& roomValue : roomArray)
		{
			const auto room = roomValue.toObject();
			const auto rect = room[QStringLiteral("rect")].toArray();
			floor.rooms.append({room[QStringLiteral("number")].toString(),
								QUuid(room[QStringLiteral("location")].toString()),
								QRectF(rect.at(0).toDouble(), rect.at(1).toDouble(), rect.at(2).toDouble(), rect.at(3).toDouble())});
		}
		plan.floors.append(floor);
	}

	const auto layouts = root[QStringLiteral("rooms")].toObject();
	for (auto it = layouts.constBegin(); it != layouts.constEnd(); ++it)
	{
		const auto object = it.value().toObject();
		RoomLayout layout;
		const auto computers = object[QStringLiteral("computers")].toObject();
		for (auto seat = computers.constBegin(); seat != computers.constEnd(); ++seat)
		{
			layout.computers[QUuid(seat.key())] = seatFromJson(seat.value());
		}
		const auto desks = object[QStringLiteral("desks")].toArray();
		for (const auto& desk : desks)
		{
			layout.desks.append(seatFromJson(desk));
		}
		const auto boards = object[QStringLiteral("boards")].toObject();
		for (auto seat = boards.constBegin(); seat != boards.constEnd(); ++seat)
		{
			layout.boards[seat.key()] = seatFromJson(seat.value());
		}
		layout.doorSide = qBound(0, object[QStringLiteral("doorSide")].toInt(2), 3);
		layout.doorPosition = qBound(0.0, object[QStringLiteral("doorPosition")].toDouble(0.08), 1.0);
		plan.rooms[QUuid(it.key())] = layout;
	}

	return plan;
}



QHash<QUuid, Seat> FloorPlan::arrange(const RoomLayout& layout, const QList<QUuid>& computers)
{
	QHash<QUuid, Seat> result;
	QList<QUuid> unplaced;
	for (const auto& uid : computers)
	{
		if (layout.computers.contains(uid))
		{
			result[uid] = layout.computers[uid];
		}
		else
		{
			unplaced.append(uid);
		}
	}

	const auto isFree = [&result](QPointF point) {
		for (const auto& seat : std::as_const(result))
		{
			if (std::abs(seat.position.x() - point.x()) < 170 && std::abs(seat.position.y() - point.y()) < 140)
			{
				return false;
			}
		}
		return true;
	};

	int slot = 0;
	for (const auto& uid : std::as_const(unplaced))
	{
		QPointF point;
		do
		{
			// 5 мест в ряд; если свободных не осталось, компьютеры накладываются, но не пропадают
			point = {120.0 + (slot % 5) * 190, 110.0 + ((slot / 5) % 5) * 150};
			++slot;
		}
		while (isFree(point) == false && slot < 100);
		result[uid] = {point, 0};
	}

	return result;
}
