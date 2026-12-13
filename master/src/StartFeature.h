// SPDX-License-Identifier: GPL-2.0-or-later
// Запуск функции Veyon без зависания окна.

#pragma once

#include "ComputerControlInterface.h"
#include "Feature.h"
#include "FeatureManager.h"
#include "VeyonCore.h"

// Штатные «Блокировка экрана» и «Демонстрация» на главном потоке ищут в сети имя каждого полученного ПК,
// а на неотвечающий уходит по две секунды. Команду такие ПК всё равно не получат, поэтому режим им не
// передаётся — только запоминается, чтобы Veyon включил его после подключения.
inline void startFeature(VeyonMasterInterface& master, const Feature& feature,
						 const ComputerControlInterfaceList& computers)
{
	if (feature.testFlag(Feature::Flag::Mode) == false)
	{
		VeyonCore::featureManager().startFeature(master, feature, computers);
		return;
	}

	ComputerControlInterfaceList connected;
	for (const auto& computer : computers)
	{
		if (computer->state() == ComputerControlInterface::State::Connected)
		{
			connected.append(computer);
		}
		else
		{
			computer->setDesignatedModeFeature(feature.uid());
		}
	}
	VeyonCore::featureManager().startFeature(master, feature, connected);
}
