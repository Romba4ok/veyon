// Права в нашем Master и «Панели управления»: преподаватель имеет те же возможности, что администратор.
// Раньше редакторы, «Обновить Veyon», командная строка, разделы администратора и установка программ
// открывались только членам группы «Администраторы» Windows. Теперь они открыты всем, кто работает в Master
// (доступ к самому Master решает Veyon). Вернуть прежнее разделение можно ключом конфигурации Veyon
// Lab/TeachersAreAdministrators = false. Это не защита файлов и не права на ученических ПК: операции там
// выполняет служба Veyon от своего имени.

#pragma once

#include "PlatformCoreFunctions.h"
#include "PlatformPluginInterface.h"
#include "PlatformUserFunctions.h"
#include "VeyonConfiguration.h"
#include "VeyonCore.h"

namespace UserRole
{

// учётная запись входит в группу «Администраторы» Windows (SID не зависит от языка системы) или Master запущен от администратора
inline bool isWindowsAdministrator()
{
	auto& users = VeyonCore::platform().userFunctions();
	const auto groups = users.groupsOfUser(users.queryCurrentUserProperty(PlatformUserFunctions::UserProperty::LoginName), false);
	for (const auto& group : groups)
	{
		if (users.userGroupSecurityIdentifier(group) == QStringLiteral("S-1-5-32-544"))
		{
			return true;
		}
	}

	return VeyonCore::platform().coreFunctions().isRunningAsAdmin();
}

// возможности администратора есть у всех, кто работает в Master, пока ключ не выключен
inline bool hasAdministratorRights()
{
	return VeyonCore::config().value(QStringLiteral("Lab"), QStringLiteral("TeachersAreAdministrators"), QVariant(true)).toBool() ||
		   isWindowsAdministrator();
}

}
