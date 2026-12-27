// SPDX-License-Identifier: GPL-2.0-or-later
// «Демонстрация» видеопотоком: Master (demo.dll) включает в caspian-host показ для ПК (/api/pc/start) и шлёт
// ученическим ПК эту функцию lab.dll с адресами, портом и ключом; там окно ScreenCastView принимает поток
// GET /pcstream?t=<ключ>. «Показать экран ученика»: выбранному ученику - SourceStart (его lab.dll шлёт свой экран
// на POST /pcrelay?t=<ключ источника>, ScreenCastSource), остальным - тот же Start. Номера команд и аргументов - с 100, чтобы не совпасть с остальными функциями lab.dll.

#pragma once

#include <QUuid>

namespace ScreenCast
{

inline QUuid featureUid()
{
	return QUuid(QStringLiteral("8c2c7a4e-33a4-4a8f-9b53-0a2f4a8f6c07"));
}

enum Command
{
	Start = 100,	// показать (повторяется раз в 10 с: так подхватывают ПК, включившиеся позже)
	Stop = 101,
	SourceStart = 102,	// стать источником: слать свой экран на ПК преподавателя (повторяется раз в 10 с)
	SourceStop = 103,
};

enum Arg
{
	Hosts = 100,		// адреса ПК преподавателя (QStringList)
	Port = 101,
	Token = 102,
	Fullscreen = 103,	// на весь экран с блокировкой ввода, иначе окно
	RelayToken = 104,	// ключ источника для /pcrelay
};

}
