// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QStringList>

// Удалённое управление Windows (WinRM) на ученических ПК закрыто для всех. Veyon Master, прошедший вход по
// ключу, просит открыть его для своего адреса: адреса админских ПК не надо закреплять в установщике.
namespace ManagementAccess
{
// открыть порт WinRM этим адресам (только IPv4)
void allow(const QStringList& addresses);
// только те адреса, что лежат в сетях этого ПК: виртуальные адаптеры преподавателя открывать незачем
QStringList sameNetwork(const QStringList& addresses);
// закрыть тем, о ком не просили дольше 12 часов
void expire();
}
