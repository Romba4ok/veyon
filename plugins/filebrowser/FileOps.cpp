// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QStorageInfo>

#include "FileOps.h"


bool FileOps::isSafeName(const QString& name)
{
	static const QStringList Reserved{
		QStringLiteral("CON"), QStringLiteral("PRN"), QStringLiteral("AUX"), QStringLiteral("NUL"),
		QStringLiteral("COM1"), QStringLiteral("COM2"), QStringLiteral("COM3"), QStringLiteral("COM4"),
		QStringLiteral("COM5"), QStringLiteral("COM6"), QStringLiteral("COM7"), QStringLiteral("COM8"),
		QStringLiteral("COM9"), QStringLiteral("LPT1"), QStringLiteral("LPT2"), QStringLiteral("LPT3"),
		QStringLiteral("LPT4"), QStringLiteral("LPT5"), QStringLiteral("LPT6"), QStringLiteral("LPT7"),
		QStringLiteral("LPT8"), QStringLiteral("LPT9")};

	if (name.isEmpty() || name.size() > 240 || name == QStringLiteral(".") || name == QStringLiteral("..") ||
		name.endsWith(QLatin1Char('.')) || name.endsWith(QLatin1Char(' ')))
	{
		return false;
	}
	if (std::any_of(name.cbegin(), name.cend(), [](QChar c) {
			return c.unicode() < 32 || QStringLiteral("\\/:*?\"<>|").contains(c);
		}))
	{
		return false;
	}
	return Reserved.contains(name.section(QLatin1Char('.'), 0, 0).toUpper()) == false;
}



namespace
{

QVariantMap entry(const QString& name, const QString& path, bool directory, qint64 size = 0,
				  const QString& time = {}, bool link = false)
{
	return {{QStringLiteral("n"), name}, {QStringLiteral("p"), path}, {QStringLiteral("d"), directory},
			{QStringLiteral("s"), size}, {QStringLiteral("t"), time}, {QStringLiteral("l"), link}};
}


QVariantList roots()
{
	static const std::pair<QStandardPaths::StandardLocation, const char*> Folders[] = {
		{QStandardPaths::DesktopLocation, "Рабочий стол"}, {QStandardPaths::DocumentsLocation, "Документы"},
		{QStandardPaths::DownloadLocation, "Загрузки"}, {QStandardPaths::PicturesLocation, "Картинки"},
		{QStandardPaths::MoviesLocation, "Видео"}, {QStandardPaths::MusicLocation, "Музыка"}};

	QVariantList result;
	for (const auto& [location, title] : Folders)
	{
		const auto path = QStandardPaths::writableLocation(location);
		if (path.isEmpty() == false && QDir(path).exists())
		{
			result.append(entry(QString::fromUtf8(title), path, true));
		}
	}
	const auto volumes = QStorageInfo::mountedVolumes();
	for (const auto& volume : volumes)
	{
		if (volume.isValid() && volume.isReady())
		{
			const auto root = volume.rootPath();
			result.append(entry(QStringLiteral("Диск %1").arg(root.left(2)), root, true));
		}
	}
	return result;
}


QVariantList list(const QString& path, bool& truncated)
{
	const auto items = QDir(path).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot,
												QDir::DirsFirst | QDir::Name | QDir::IgnoreCase | QDir::LocaleAware);
	QVariantList result;
	for (const auto& item : items)
	{
		if (item.isHidden() || item.fileName().endsWith(FileOps::PartSuffix))
		{
			continue;
		}
		if (result.size() >= FileOps::MaximumEntries)
		{
			truncated = true;
			break;
		}
		// ярлык — это файл, даже если ведёт в папку; по ссылкам на папки скачивание не ходит
		const auto shortcut = item.isShortcut();
		const auto directory = shortcut == false && item.isDir();
		result.append(entry(item.fileName(), item.absoluteFilePath(), directory,
							shortcut ? QFile(item.absoluteFilePath()).size() : directory ? 0 : item.size(),
							item.lastModified().toString(QStringLiteral("dd.MM.yyyy HH:mm")),
							directory && (item.isSymLink() || item.isJunction())));
	}
	return result;
}


// «файл.txt» → «файл — копия.txt», как при вставке в проводнике
QString freeName(const QString& folder, const QString& name, bool directory)
{
	const auto dot = directory ? -1 : name.lastIndexOf(QLatin1Char('.'));
	const auto base = dot > 0 ? name.left(dot) : name;
	const auto suffix = dot > 0 ? name.mid(dot) : QString();
	auto result = QDir(folder).filePath(name);
	for (int i = 1; QFileInfo::exists(result) && i < 100; ++i)
	{
		result = QDir(folder).filePath(base + (i == 1 ? QStringLiteral(" — копия") :
													   QStringLiteral(" — копия (%1)").arg(i)) + suffix);
	}
	return result;
}


bool copyTree(const QString& from, const QString& to, int depth)
{
	const QFileInfo info(from);
	if (info.isShortcut() || info.isDir() == false)
	{
		return QFile::copy(from, to);
	}
	// по ссылкам на папки не ходим: там может быть что угодно и бесконечно
	if (info.isSymLink() || info.isJunction() || depth > 20 || QDir().mkpath(to) == false)
	{
		return false;
	}
	bool complete = true;
	const auto items = QDir(from).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden);
	for (const auto& item : items)
	{
		complete = copyTree(item.absoluteFilePath(), QDir(to).filePath(item.fileName()), depth + 1) && complete;
	}
	return complete;
}


// папку нельзя вставить в неё саму
bool isInside(const QString& folder, const QString& parent)
{
	const auto child = QDir::cleanPath(folder) + QLatin1Char('/');
	return child.startsWith(QDir::cleanPath(parent) + QLatin1Char('/'), Qt::CaseInsensitive);
}

}



void FileOps::pack(const QVariantMap& values, QByteArray& json, QByteArray& chunk)
{
	auto rest = values;
	chunk = rest.take(QStringLiteral("data")).toByteArray();
	json = QJsonDocument(QJsonObject::fromVariantMap(rest)).toJson(QJsonDocument::Compact);
}



QVariantMap FileOps::unpack(const QByteArray& json, const QByteArray& chunk)
{
	auto values = QJsonDocument::fromJson(json).object().toVariantMap();
	values.insert(QStringLiteral("data"), chunk);
	return values;
}



QVariantMap FileOps::handle(const QVariantMap& request)
{
	const auto operation = request.value(QStringLiteral("op")).toString();
	const auto path = request.value(QStringLiteral("path")).toString();
	QVariantMap reply{{QStringLiteral("seq"), request.value(QStringLiteral("seq"))},
					  {QStringLiteral("op"), operation}, {QStringLiteral("path"), path}};
	const auto fail = [&reply](const QString& text) {
		reply.insert(QStringLiteral("error"), text);
		return reply;
	};

	if (operation == QStringLiteral("roots"))
	{
		reply.insert(QStringLiteral("entries"), roots());
		return reply;
	}
	if (QDir::isAbsolutePath(path) == false)
	{
		return fail(QStringLiteral("нужен полный путь"));
	}

	if (operation == QStringLiteral("list"))
	{
		if (QDir(path).exists() == false)
		{
			return fail(QStringLiteral("такой папки нет"));
		}
		if (QDir(path).isReadable() == false)
		{
			return fail(QStringLiteral("у ученика нет доступа к этой папке"));
		}
		bool truncated = false;
		reply.insert(QStringLiteral("entries"), list(path, truncated));
		reply.insert(QStringLiteral("truncated"), truncated);
		return reply;
	}

	const auto offset = request.value(QStringLiteral("offset")).toLongLong();

	if (operation == QStringLiteral("delete") || operation == QStringLiteral("rename") ||
		operation == QStringLiteral("copy") || operation == QStringLiteral("move"))
	{
		const QFileInfo source(path);
		if (source.exists() == false && source.isSymLink() == false)
		{
			return fail(QStringLiteral("такого файла уже нет"));
		}
		// диски и папки профиля целиком не трогаются
		if (QDir(path).isRoot() || isInside(QDir::homePath(), path))
		{
			return fail(QStringLiteral("эту папку менять нельзя"));
		}

		if (operation == QStringLiteral("delete"))
		{
			QFile file(path);
			if (file.moveToTrash() == false)
			{
				return fail(QStringLiteral("не удалось убрать в корзину: файл открыт или на этом диске нет корзины"));
			}
			return reply;
		}

		if (operation == QStringLiteral("rename"))
		{
			const auto name = request.value(QStringLiteral("name")).toString();
			if (isSafeName(name) == false)
			{
				return fail(QStringLiteral("недопустимое имя"));
			}
			const auto target = source.dir().filePath(name);
			// смена только регистра букв — это тот же файл
			if (QFileInfo::exists(target) && target.compare(source.absoluteFilePath(), Qt::CaseInsensitive) != 0)
			{
				return fail(QStringLiteral("такое имя уже занято"));
			}
			if (QDir().rename(path, target) == false)
			{
				return fail(QStringLiteral("не удалось переименовать: файл открыт или защищён"));
			}
			return reply;
		}

		const auto folder = request.value(QStringLiteral("to")).toString();
		if (QDir::isAbsolutePath(folder) == false || QDir(folder).exists() == false)
		{
			return fail(QStringLiteral("такой папки нет"));
		}
		if (source.isDir() && isInside(folder, path))
		{
			return fail(QStringLiteral("нельзя вставить папку в неё саму"));
		}

		if (operation == QStringLiteral("copy"))
		{
			if (copyTree(path, freeName(folder, source.fileName(), source.isDir()), 0) == false)
			{
				return fail(QStringLiteral("скопировано не всё: что-то открыто или защищено"));
			}
			return reply;
		}

		const auto target = QDir(folder).filePath(source.fileName());
		if (QDir::cleanPath(target).compare(QDir::cleanPath(source.absoluteFilePath()), Qt::CaseInsensitive) == 0)
		{
			return reply;
		}
		if (QFileInfo::exists(target))
		{
			return fail(QStringLiteral("в той папке уже есть такое имя"));
		}
		const auto moved = source.isDir() ? QDir().rename(path, target) : QFile::rename(path, target);
		if (moved == false)
		{
			return fail(QStringLiteral("не удалось переместить: открыт, защищён или папка с другого диска"));
		}
		return reply;
	}

	if (operation == QStringLiteral("read"))
	{
		QFile file(path);
		if (file.open(QIODevice::ReadOnly) == false || file.seek(offset) == false)
		{
			return fail(QStringLiteral("не удалось прочитать: %1").arg(file.errorString()));
		}
		const auto data = file.read(ChunkSize);
		reply.insert(QStringLiteral("data"), data);
		reply.insert(QStringLiteral("eof"), offset + data.size() >= file.size());
		return reply;
	}

	if (operation == QStringLiteral("cancel"))
	{
		QFile::remove(path + PartSuffix);
		return reply;
	}

	if (isSafeName(QFileInfo(path).fileName()) == false)
	{
		return fail(QStringLiteral("недопустимое имя"));
	}

	if (operation == QStringLiteral("mkdir"))
	{
		if (QDir().mkpath(path) == false)
		{
			return fail(QStringLiteral("не удалось создать папку"));
		}
		return reply;
	}

	if (operation == QStringLiteral("newfile"))
	{
		QFile file(path);
		if (QFileInfo::exists(path))
		{
			return fail(QStringLiteral("такое имя уже занято"));
		}
		if (file.open(QIODevice::WriteOnly | QIODevice::NewOnly) == false)
		{
			return fail(QStringLiteral("не удалось создать: %1").arg(file.errorString()));
		}
		return reply;
	}

	if (operation == QStringLiteral("write"))
	{
		const auto data = request.value(QStringLiteral("data")).toByteArray();
		const auto overwrite = request.value(QStringLiteral("overwrite")).toBool();
		const auto last = request.value(QStringLiteral("last")).toBool();
		const auto exists = [&]() {
			reply.insert(QStringLiteral("exists"), true);
			return fail(QStringLiteral("такой файл уже есть"));
		};
		if (offset == 0 && overwrite == false && QFileInfo::exists(path))
		{
			return exists();
		}

		QFile part(path + PartSuffix);
		if (part.open(offset == 0 ? QIODevice::WriteOnly | QIODevice::Truncate : QIODevice::ReadWrite) == false)
		{
			return fail(QStringLiteral("не удалось записать: %1").arg(part.errorString()));
		}
		if (part.size() != offset || part.seek(offset) == false)
		{
			return fail(QStringLiteral("передача прервалась, отправьте файл ещё раз"));
		}
		if (part.write(data) != data.size() || part.flush() == false)
		{
			return fail(QStringLiteral("не удалось записать: %1").arg(part.errorString()));
		}
		part.close();

		if (last)
		{
			if (QFileInfo::exists(path))
			{
				if (overwrite == false)
				{
					return exists();
				}
				if (QFile::remove(path) == false)
				{
					return fail(QStringLiteral("не удалось заменить файл: он открыт или защищён"));
				}
			}
			if (part.rename(path) == false)
			{
				return fail(QStringLiteral("не удалось сохранить: %1").arg(part.errorString()));
			}
		}
		return reply;
	}

	return fail(QStringLiteral("неизвестная операция"));
}
