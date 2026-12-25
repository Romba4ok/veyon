// SPDX-License-Identifier: GPL-2.0-or-later
// Схема кабинетов (этажи, кабинеты, места ПК и досок) общая для всех учётных записей этого ПК: %ProgramData%\Veyon CCU\
// floorplan.json и подложки в FloorPlans\. Раньше она жила в настройках пользователя (UserConfig::floorPlan), и у
// администратора не было схемы, нарисованной под учётной записью преподавателя. Личная копия по-прежнему пишется:
// если общая папка недоступна на запись, схема не пропадёт. Папку с правом изменения для «Пользователей» создаёт установщик.

#pragma once

#include <QString>

class UserConfig;

namespace SharedPlan
{

// общая папка (LAB_SHARED_DIR подменяет её в проверках mapcheck)
QString directory();
QString imageDirectory(); // с «/» на конце

// общая схема; её нет - личная (и она сразу переносится в общую, вместе с подложками)
QString read(UserConfig& config);
// в общую и в личную; false - общая недоступна на запись (личная записана)
bool write(UserConfig& config, const QString& json);

}
