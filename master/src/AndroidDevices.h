// SPDX-License-Identifier: GPL-2.0-or-later
// Android-устройства (интерактивные доски с CaspianScreen) в настройках Veyon - отдельно от компьютеров: их заводят на
// своей вкладке Configurator «Android-устройства» (lab/plugin/AndroidDevicesPage), Master читает отсюда. Ключ настроек
// Lab/AndroidDevices - массив {Uid, Name, Location (Uid кабинета из встроенного каталога), MacAddress, HostAddress}.
// Кабинет - тот же, что у ПК; доска привязывается сама по ключу Veyon, адрес находится по MAC.
#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <QUuid>

#include "VeyonConfiguration.h"
#include "VeyonCore.h"

namespace AndroidDevices
{

struct Device
{
	QUuid uid;
	QString name;
	QUuid location;
	QString mac, ip;
};

inline const QString& key()
{
	static const QString k = QStringLiteral("AndroidDevices");
	return k;
}

inline const QString& group()
{
	static const QString g = QStringLiteral("Lab");
	return g;
}

// MAC как в Configurator у ПК: AA:BB:CC:DD:EE:FF; не MAC - пусто
inline QString normalMac(const QString& raw)
{
	QString hex = raw.toUpper();
	hex.remove(QRegularExpression(QStringLiteral("[^0-9A-F]")));
	if (hex.size() != 12)
	{
		return {};
	}
	QString out;
	for (int i = 0; i < 12; i += 2)
	{
		out += (i ? QStringLiteral(":") : QString()) + hex.mid(i, 2);
	}
	return out;
}

inline QList<Device> load()
{
	QList<Device> list;
	for (const auto& value : VeyonCore::config().value(key(), group(), QJsonArray()).toJsonArray())
	{
		const auto o = value.toObject();
		list.append({QUuid(o.value(QStringLiteral("Uid")).toString()), o.value(QStringLiteral("Name")).toString(),
					 QUuid(o.value(QStringLiteral("Location")).toString()), o.value(QStringLiteral("MacAddress")).toString(),
					 o.value(QStringLiteral("HostAddress")).toString()});
	}
	return list;
}

inline void save(const QList<Device>& list)
{
	QJsonArray array;
	for (const auto& d : list)
	{
		array.append(QJsonObject{{QStringLiteral("Uid"), d.uid.toString()}, {QStringLiteral("Name"), d.name},
								 {QStringLiteral("Location"), d.location.toString()}, {QStringLiteral("MacAddress"), d.mac},
								 {QStringLiteral("HostAddress"), d.ip}});
	}
	VeyonCore::config().setValue(key(), array, group());
}

}
