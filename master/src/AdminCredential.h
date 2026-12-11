// SPDX-License-Identifier: GPL-2.0-or-later
// Общий пароль админа ученических ПК: задаётся в «Настройках», подставляется в окне удалённого
// доступа и читается lab/install.ps1 через Import-Clixml. Зашифрован DPAPI для этой учётной записи.

#pragma once

#include <QString>

namespace AdminCredential
{

QString filePath();
// «admin», пока ничего не сохранено
QString userName();
// пусто, если пароль не задан или сохранён под другой учётной записью
QString password();
bool save(const QString& userName, const QString& password);

}
