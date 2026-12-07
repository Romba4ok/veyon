// SPDX-License-Identifier: GPL-2.0-or-later
// Перенос схем этажей на другой компьютер одним файлом вместе с подложками.

#pragma once

#include <functional>

#include <QImage>

#include "FloorPlan.h"
#include "MapData.h"

namespace PlanFile
{

QByteArray pack(const FloorPlan& plan, const std::function<QImage(const QString&)>& image,
				const QList<MapLocation>& locations);

// Кабинеты и ПК с другими UID находятся по названиям; unmatched — сколько найти не удалось.
// Подложки сохраняются в imageDirectory под новыми именами.
bool unpack(const QByteArray& data, const QList<MapLocation>& locations, const QString& imageDirectory,
			FloorPlan& plan, int& unmatched, QString& error);

}
