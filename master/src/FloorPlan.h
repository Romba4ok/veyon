// SPDX-License-Identifier: GPL-2.0-or-later
// Схемы этажей и расстановка компьютеров в кабинетах.

#pragma once

#include <QHash>
#include <QList>
#include <QRectF>
#include <QString>
#include <QUuid>

struct FloorRoom
{
	QString number;
	QUuid location;	// кабинет (location) из каталога Veyon
	QRectF rect;	// в координатах FloorPlan::FloorSize
};

struct Floor
{
	QString name;
	QString background;	// имя файла подложки
	bool showBackground = true;
	int transparency = 0;	// 0..90 %
	QList<FloorRoom> rooms;
};

struct Seat
{
	QPointF position;	// центр, в координатах FloorPlan::RoomSize
	int rotation = 0;	// 0, 90, 180, 270
};

struct RoomLayout
{
	QHash<QUuid, Seat> computers;	// ключ — UID компьютера в Veyon
	QList<Seat> desks;
	QHash<QString, Seat> boards;	// интерактивные доски кабинета: ключ — dev_id доски в программе трансляции
	int doorSide = 2;	// 0 верх, 1 право, 2 низ, 3 лево
	double doorPosition = 0.08;	// доля длины стены
};

struct FloorPlan
{
	static constexpr double FloorWidth = 1000;
	static constexpr double FloorHeight = 700;
	static constexpr double RoomWidth = 1000;
	static constexpr double RoomHeight = 750;

	QList<Floor> floors;
	QHash<QUuid, RoomLayout> rooms;	// ключ — UID кабинета в Veyon

	QString toJson() const;
	static FloorPlan fromJson(const QString& json);

	// сохранённые места плюс свободные места для ещё не расставленных компьютеров
	static QHash<QUuid, Seat> arrange(const RoomLayout& layout, const QList<QUuid>& computers);
};
