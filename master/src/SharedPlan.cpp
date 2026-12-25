// SPDX-License-Identifier: GPL-2.0-or-later

#include <QDir>
#include <QFile>
#include <QSaveFile>

#include "Filesystem.h"
#include "SharedPlan.h"
#include "UserConfig.h"
#include "VeyonConfiguration.h"
#include "VeyonCore.h"


namespace SharedPlan
{

QString directory()
{
	// проверка mapcheck: «user» - папка рядом с её же личными настройками (настоящую общую не трогает)
	const auto test = qEnvironmentVariable("LAB_SHARED_DIR");
	if (test == QLatin1String("user"))
	{
		return VeyonCore::filesystem().expandPath(VeyonCore::config().userConfigurationDirectory()) + QStringLiteral("/SharedPlan");
	}
	if (test.isEmpty() == false)
	{
		return test;
	}
	auto base = qEnvironmentVariable("ProgramData");
	if (base.isEmpty())
	{
		base = QStringLiteral("C:/ProgramData");
	}
	return QDir::fromNativeSeparators(base) + QStringLiteral("/Veyon CCU");
}


QString imageDirectory()
{
	return directory() + QStringLiteral("/FloorPlans/");
}


static QString file()
{
	return directory() + QStringLiteral("/floorplan.json");
}


static QString personalImages()
{
	return VeyonCore::filesystem().expandPath(VeyonCore::config().userConfigurationDirectory()) + QStringLiteral("/FloorPlans/");
}


static bool writeFile(const QString& json)
{
	if (QDir().mkpath(directory()) == false)
	{
		return false;
	}
	QSaveFile out(file());
	return out.open(QIODevice::WriteOnly) && out.write(json.toUtf8()) >= 0 && out.commit();
}


QString read(UserConfig& config)
{
	QFile in(file());
	if (in.open(QIODevice::ReadOnly))
	{
		const auto json = QString::fromUtf8(in.readAll());
		if (json.trimmed().isEmpty() == false)
		{
			return json;
		}
	}
	// общей ещё нет: схема этой учётной записи становится общей, подложки копируются рядом
	const auto own = config.floorPlan();
	if (own.trimmed().isEmpty() == false && writeFile(own))
	{
		QDir().mkpath(imageDirectory());
		const QDir images(personalImages());
		for (const auto& name : images.entryList(QDir::Files))
		{
			QFile::copy(images.filePath(name), imageDirectory() + name);
		}
	}
	return own;
}


bool write(UserConfig& config, const QString& json)
{
	config.setFloorPlan(json);
	return writeFile(json);
}

}
