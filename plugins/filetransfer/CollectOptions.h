// SPDX-License-Identifier: GPL-2.0-or-later
// Что брать и как раскладывать при сборе файлов. Всё решает компьютер преподавателя:
// на ученических ПК работает обычный Veyon.

#pragma once

#include <algorithm>

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStringList>

struct CollectOptions
{
	enum class Layout {
		PerComputer,
		PerRoomAndComputer,
		SingleFolder,
	};

	enum class Conflict {
		Rename,
		Skip,
		Overwrite,
	};

	QStringList extensions;		// без точки, в нижнем регистре; пусто — все файлы
	bool recursive = false;
	bool keepStructure = true;
	bool skipTemporary = true;
	qint64 maximumFileSize = 0;	// 0 — без ограничения
	Layout layout = Layout::PerComputer;
	Conflict conflict = Conflict::Rename;

	// ".docx, *.pdf py" → docx, pdf, py; invalid — первое, что не похоже на расширение
	static QStringList parseExtensions(const QString& text, QString* invalid = nullptr)
	{
		static const QRegularExpression separators(QStringLiteral("[\\s,;]+"));
		static const QRegularExpression valid(QStringLiteral("^[\\p{L}\\p{N}_+#-]+(\\.[\\p{L}\\p{N}_+#-]+)?$"),
											  QRegularExpression::UseUnicodePropertiesOption);
		QStringList result;
		const auto items = text.split(separators, Qt::SkipEmptyParts);
		for (auto item : items)
		{
			const auto original = item;
			if (item.startsWith(QLatin1Char('*')))
			{
				item.remove(0, 1);
			}
			if (item.startsWith(QLatin1Char('.')))
			{
				item.remove(0, 1);
			}
			if (valid.match(item).hasMatch() == false)
			{
				if (invalid)
				{
					*invalid = original;
				}
				return {};
			}
			if (result.contains(item.toLower()) == false)
			{
				result.append(item.toLower());
			}
		}
		return result;
	}

	// фильтр для самого ученического ПК, чтобы он не перечислял лишнее. Veyon 4.11.6 читает его как
	// регулярное выражение без якорей, поэтому «\.(docx|pdf)$»: ни пробелов, ни «*», ни «;» и «,»
	QString studentPattern() const
	{
		QStringList escaped;
		for (const auto& extension : extensions)
		{
			escaped.append(QRegularExpression::escape(extension));
		}
		return escaped.isEmpty() ? QString() : QStringLiteral("\\.(%1)$").arg(escaped.join(QLatin1Char('|')));
	}

	static bool isTemporary(const QString& name)
	{
		static const QRegularExpression temporary(
			QStringLiteral("^~|\\.(tmp|temp|part|crdownload|swp)$|^(thumbs\\.db|desktop\\.ini)$"),
			QRegularExpression::CaseInsensitiveOption);
		return temporary.match(name).hasMatch();
	}

	// path — путь относительно собираемой папки, как его прислал ученический ПК
	bool accepts(const QString& path, qint64 size) const
	{
		const auto relative = QDir::fromNativeSeparators(path);
		const auto name = relative.section(QLatin1Char('/'), -1);
		// настройка на ученическом ПК может включить подпапки и без нас
		if (recursive == false && relative.contains(QLatin1Char('/')))
		{
			return false;
		}
		if (skipTemporary && isTemporary(name))
		{
			return false;
		}
		if (maximumFileSize > 0 && size > maximumFileSize)
		{
			return false;
		}
		if (extensions.isEmpty())
		{
			return true;
		}
		return std::any_of(extensions.cbegin(), extensions.cend(), [&name](const QString& extension) {
			return name.endsWith(QLatin1Char('.') + extension, Qt::CaseInsensitive);
		});
	}

	// папка компьютера внутри папки сбора; room и computer уже пригодны для имён файлов
	QString folder(const QString& room, const QString& computer) const
	{
		switch (layout)
		{
		case Layout::PerComputer: return computer;
		case Layout::PerRoomAndComputer: return room.isEmpty() ? computer : room + QLatin1Char('/') + computer;
		case Layout::SingleFolder: break;
		}
		return {};
	}

	QString relativePath(const QString& folder, const QString& path) const
	{
		const auto relative = QDir::fromNativeSeparators(path);
		const auto kept = keepStructure ? relative : relative.section(QLatin1Char('/'), -1);
		return folder.isEmpty() ? kept : folder + QLatin1Char('/') + kept;
	}

	// «Работа (2).docx», пока имя занято
	static QString freePath(const QString& path)
	{
		const QFileInfo info(path);
		const auto name = info.fileName();
		const auto dot = name.lastIndexOf(QLatin1Char('.'));
		const auto base = dot > 0 ? name.left(dot) : name;
		const auto suffix = dot > 0 ? name.mid(dot) : QString();
		auto candidate = path;
		for (int number = 2; QFileInfo::exists(candidate); ++number)
		{
			candidate = info.path() + QLatin1Char('/') + base + QStringLiteral(" (%1)").arg(number) + suffix;
		}
		return candidate;
	}
};
