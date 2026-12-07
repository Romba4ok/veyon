// SPDX-License-Identifier: GPL-2.0-or-later

#include <QBuffer>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>

#include "PlanFile.h"


namespace
{

constexpr int MaximumBytes = 100 * 1024 * 1024;
constexpr int MaximumImageSide = 6000;


const MapLocation* findLocation(const QList<MapLocation>& locations, QUuid uid, const QString& name)
{
	for (const auto& location : locations)
	{
		if (location.uid == uid)
		{
			return &location;
		}
	}
	for (const auto& location : locations)
	{
		if (name.isEmpty() == false && location.name == name)
		{
			return &location;
		}
	}
	return nullptr;
}

}



QByteArray PlanFile::pack(const FloorPlan& plan, const std::function<QImage(const QString&)>& image,
						  const QList<MapLocation>& locations)
{
	QJsonObject images;
	for (const auto& floor : plan.floors)
	{
		const auto picture = floor.background.isEmpty() ? QImage() : image(floor.background);
		if (picture.isNull() == false)
		{
			QBuffer buffer;
			buffer.open(QIODevice::WriteOnly);
			picture.save(&buffer, "PNG");
			images[floor.background] = QString::fromLatin1(buffer.data().toBase64());
		}
	}

	QJsonObject locationNames;
	QJsonObject computerNames;
	for (const auto& location : locations)
	{
		locationNames[location.uid.toString()] = location.name;
		for (const auto& computer : location.computers)
		{
			computerNames[computer.networkObjectUid().toString()] = computer.displayName();
		}
	}

	return QJsonDocument(QJsonObject{
		{QStringLiteral("format"), QStringLiteral("veyon-floorplan")},
		{QStringLiteral("plan"), QJsonDocument::fromJson(plan.toJson().toUtf8()).object()},
		{QStringLiteral("images"), images},
		{QStringLiteral("locations"), locationNames},
		{QStringLiteral("computers"), computerNames}}).toJson(QJsonDocument::Compact);
}



bool PlanFile::unpack(const QByteArray& data, const QList<MapLocation>& locations, const QString& imageDirectory,
					  FloorPlan& plan, int& unmatched, QString& error)
{
	const auto root = data.size() <= MaximumBytes ? QJsonDocument::fromJson(data).object() : QJsonObject();
	if (root.value(QStringLiteral("format")).toString() != QStringLiteral("veyon-floorplan"))
	{
		error = QStringLiteral("Это не файл схем Veyon.");
		return false;
	}

	// fromJson уже отрезает пути от имён подложек
	auto loaded = FloorPlan::fromJson(QString::fromUtf8(
		QJsonDocument(root.value(QStringLiteral("plan")).toObject()).toJson(QJsonDocument::Compact)));
	if (loaded.floors.isEmpty())
	{
		error = QStringLiteral("В файле нет ни одного этажа.");
		return false;
	}

	const auto images = root.value(QStringLiteral("images")).toObject();
	const auto locationNames = root.value(QStringLiteral("locations")).toObject();
	const auto computerNames = root.value(QStringLiteral("computers")).toObject();
	unmatched = 0;

	for (auto& floor : loaded.floors)
	{
		if (floor.background.isEmpty() == false)
		{
			const auto picture = QImage::fromData(QByteArray::fromBase64(images.value(floor.background).toString().toLatin1()));
			floor.background.clear();
			if (picture.isNull() == false && picture.width() <= MaximumImageSide && picture.height() <= MaximumImageSide)
			{
				const auto name = QUuid::createUuid().toString(QUuid::WithoutBraces) + QStringLiteral(".png");
				if (QDir().mkpath(imageDirectory) == false || picture.save(imageDirectory + name) == false)
				{
					error = QStringLiteral("Не удалось сохранить подложку.");
					return false;
				}
				floor.background = name;
			}
		}

		for (auto& room : floor.rooms)
		{
			if (room.location.isNull())
			{
				continue;
			}
			const auto local = findLocation(locations, room.location, locationNames.value(room.location.toString()).toString());
			if (local)
			{
				room.location = local->uid;
			}
			else
			{
				++unmatched;
			}
		}
	}

	QHash<QUuid, RoomLayout> layouts;
	for (auto it = loaded.rooms.constBegin(); it != loaded.rooms.constEnd(); ++it)
	{
		const auto local = findLocation(locations, it.key(), locationNames.value(it.key().toString()).toString());
		if (local == nullptr)
		{
			layouts.insert(it.key(), it.value());
			continue;
		}

		auto layout = it.value();
		layout.computers.clear();
		for (auto seat = it.value().computers.constBegin(); seat != it.value().computers.constEnd(); ++seat)
		{
			const auto name = computerNames.value(seat.key().toString()).toString();
			QUuid uid;
			for (const auto& computer : local->computers)
			{
				if (computer.networkObjectUid() == seat.key())
				{
					uid = seat.key();
					break;
				}
				if (uid.isNull() && name.isEmpty() == false && computer.displayName() == name)
				{
					uid = computer.networkObjectUid();
				}
			}
			if (uid.isNull())
			{
				uid = seat.key();
				++unmatched;
			}
			layout.computers.insert(uid, seat.value());
		}
		layouts.insert(local->uid, layout);
	}
	loaded.rooms = layouts;

	plan = loaded;
	return true;
}
