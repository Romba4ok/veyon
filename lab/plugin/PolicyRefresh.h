// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <windows.h>
#include <userenv.h>

// открытые браузеры перечитывают политики из реестра только по сигналу Windows,
// без него блокировка снимается (или появляется) с опозданием до 15 минут
inline void refreshBrowserPolicies()
{
	// без RP_FORCE сигнала нет: сами групповые политики не менялись
	RefreshPolicyEx(TRUE, RP_FORCE);
}
