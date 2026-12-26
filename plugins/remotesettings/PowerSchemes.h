// SPDX-License-Identifier: GPL-2.0-or-later
// Схемы электропитания ПК преподавателя: их можно выбрать в «Активной схеме», даже если на ученических ПК таких нет.
// Выбранная схема уходит вместе с файлом (powercfg /export): агент на ПК ученика создаёт её (/import, тот же GUID и
// имя), если её там нет, и делает активной. Список - через Windows API (имена в Юникоде, как их показывает powercfg).

#pragma once

#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QProcess>
#include <QUuid>

#include <windows.h>
#include <powrprof.h>

namespace PowerSchemes
{

struct Scheme
{
	QString guid;	// без фигурных скобок, как у powercfg
	QString name;
};

inline QList<Scheme> local()
{
	QList<Scheme> result;
	for (ULONG index = 0; ; ++index)
	{
		GUID guid;
		DWORD size = sizeof(guid);
		if (PowerEnumerate(nullptr, nullptr, nullptr, ACCESS_SCHEME, index, reinterpret_cast<UCHAR*>(&guid), &size) != ERROR_SUCCESS)
		{
			break;
		}
		DWORD bytes = 0;
		if (PowerReadFriendlyName(nullptr, &guid, nullptr, nullptr, nullptr, &bytes) != ERROR_SUCCESS || bytes == 0)
		{
			continue;
		}
		QByteArray buffer(int(bytes), 0);
		if (PowerReadFriendlyName(nullptr, &guid, nullptr, nullptr, reinterpret_cast<UCHAR*>(buffer.data()), &bytes) != ERROR_SUCCESS)
		{
			continue;
		}
		const auto name = QString::fromWCharArray(reinterpret_cast<const wchar_t*>(buffer.constData())).trimmed();
		const auto id = QUuid(guid).toString(QUuid::WithoutBraces);
		if (name.isEmpty() == false)
		{
			result.append({id, name});
		}
	}
	return result;
}

// варианты для «Активной схемы»: [{value, label}] - схемы этого ПК
inline QJsonArray options()
{
	static QJsonArray cached;
	static bool done = false;
	if (done == false)
	{
		done = true;
		for (const auto& scheme : local())
		{
			cached.append(QJsonObject{{QStringLiteral("value"), scheme.name}, {QStringLiteral("label"), scheme.name}});
		}
	}
	return cached;
}

// значения схемы, отличные от «Сбалансированной»: [[подгруппа, параметр, от сети, от аккумулятора]].
// Файл .pow ссылается на параметры оборудования этого ПК (видеокарта и т. п.), и на другом ПК powercfg /import
// отказывает («Не удается найти файл»): тогда агент делает копию «Сбалансированной» и переносит эти значения
inline QJsonArray values(const GUID& scheme)
{
	static const GUID balanced{0x381b4222, 0xf694, 0x41f0, {0x96, 0x85, 0xff, 0x5b, 0xb2, 0x60, 0xdf, 0x2e}};
	static const GUID noSubgroup{0xfea3413e, 0x7e05, 0x4911, {0x9a, 0x71, 0x70, 0x03, 0x31, 0xf1, 0xc2, 0x94}}; // NO_SUBGROUP_GUID
	const auto id = [](const GUID& guid) { return QUuid(guid).toString(QUuid::WithoutBraces); };
	QJsonArray result;
	QList<GUID> subgroups{noSubgroup};
	for (ULONG index = 0; ; ++index)
	{
		GUID sub;
		DWORD size = sizeof(sub);
		if (PowerEnumerate(nullptr, &scheme, nullptr, ACCESS_SUBGROUP, index, reinterpret_cast<UCHAR*>(&sub), &size) != ERROR_SUCCESS)
		{
			break;
		}
		subgroups.append(sub);
	}
	for (const auto& sub : std::as_const(subgroups))
	{
		for (ULONG index = 0; ; ++index)
		{
			GUID setting;
			DWORD size = sizeof(setting);
			if (PowerEnumerate(nullptr, &scheme, &sub, ACCESS_INDIVIDUAL_SETTING, index, reinterpret_cast<UCHAR*>(&setting), &size) != ERROR_SUCCESS)
			{
				break;
			}
			DWORD ac = 0, dc = 0, baseAc = 0, baseDc = 0;
			if (PowerReadACValueIndex(nullptr, &scheme, &sub, &setting, &ac) != ERROR_SUCCESS ||
				PowerReadDCValueIndex(nullptr, &scheme, &sub, &setting, &dc) != ERROR_SUCCESS)
			{
				continue;
			}
			const bool known = PowerReadACValueIndex(nullptr, &balanced, &sub, &setting, &baseAc) == ERROR_SUCCESS &&
							   PowerReadDCValueIndex(nullptr, &balanced, &sub, &setting, &baseDc) == ERROR_SUCCESS;
			if (known && ac == baseAc && dc == baseDc)
			{
				continue;
			}
			result.append(QJsonArray{IsEqualGUID(sub, noSubgroup) ? QStringLiteral("NO_SUBGROUP_GUID") : id(sub), id(setting),
									 double(ac), double(dc)});
		}
	}
	return result;
}

// файл схемы с этим именем с ПК преподавателя: {guid, name, data (base64 .pow), values}; пусто - такой схемы здесь нет
inline QJsonObject exported(const QString& name)
{
	static QHash<QString, QJsonObject> cache;
	if (cache.contains(name))
	{
		return cache.value(name);
	}
	QJsonObject result;
	for (const auto& scheme : local())
	{
		if (scheme.name != name)
		{
			continue;
		}
		const auto path = QDir::temp().filePath(QStringLiteral("veyon-scheme-%1.pow").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
		QProcess process;
		process.start(QStringLiteral("powercfg.exe"), {QStringLiteral("/export"), QDir::toNativeSeparators(path), scheme.guid});
		if (process.waitForFinished(15000) && process.exitCode() == 0)
		{
			QFile file(path);
			if (file.open(QIODevice::ReadOnly))
			{
				const auto data = file.readAll();
				if (data.isEmpty() == false && data.size() < 512 * 1024)
				{
					result = {{QStringLiteral("guid"), scheme.guid}, {QStringLiteral("name"), scheme.name},
							  {QStringLiteral("data"), QString::fromLatin1(data.toBase64())}};
				}
			}
		}
		QFile::remove(path);
		const QUuid guid(scheme.guid);
		const auto changes = values(static_cast<GUID>(guid));
		if (result.isEmpty())
		{
			result = {{QStringLiteral("guid"), scheme.guid}, {QStringLiteral("name"), scheme.name}};
		}
		result.insert(QStringLiteral("values"), changes);
		break;
	}
	cache.insert(name, result);
	return result;
}

// к выбору «Активной схемы» прикладывается файл схемы, если она есть на этом ПК
inline QJsonArray attach(const QJsonArray& changes)
{
	QJsonArray result;
	for (const auto& value : changes)
	{
		auto change = value.toObject();
		if (change.value(QStringLiteral("id")).toString() == QStringLiteral("power.scheme") &&
			change.contains(QStringLiteral("scheme")) == false && change.value(QStringLiteral("value")).isString())
		{
			const auto scheme = exported(change.value(QStringLiteral("value")).toString());
			if (scheme.isEmpty() == false)
			{
				change.insert(QStringLiteral("scheme"), scheme);
			}
		}
		result.append(change);
	}
	return result;
}

}
