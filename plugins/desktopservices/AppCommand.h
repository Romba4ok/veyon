// Строка «Запустить приложение» в том виде, в каком её понимает компьютер ученика.
//
// На ученических ПК стоит официальный плагин (DesktopServicesFeaturePlugin::runApplicationAsUser): он режет строку
// по пробелам, не раскрывает %ПЕРЕМЕННЫЕ%, не понимает относительные пути, а любую ошибку запуска пишет только в журнал
// службы — преподаватель видит «ничего не произошло». Протокол менять нельзя, поэтому строку чиним здесь, до отправки:
//   • путь с пробелами без кавычек (C:\Users\Иван Петров\Documents\a.exe) берём в кавычки;
//   • %USERPROFILE%\..., относительный путь, .bat/.cmd/.msi/.lnk и т. п. запускаем через «cmd.exe /c start»:
//     переменные раскрываются уже на ПК ученика, в его окружении, а относительный путь отсчитывается от его профиля.
// Уже правильная строка (путь в кавычках, имя вроде notepad) остаётся как есть.
#pragma once

#include <QRegularExpression>
#include <QString>
#include <QStringList>

namespace AppCommand
{

struct Parts
{
	QString program;
	QString arguments; // как набрано, с ведущим пробелом, если он был
	bool quoted = false;
};

inline bool isAbsolute(const QString& path)
{
	return (path.size() >= 3 && path.at(1) == QLatin1Char(':') && (path.at(2) == QLatin1Char('\\') || path.at(2) == QLatin1Char('/'))) ||
		   path.startsWith(QStringLiteral("\\\\"));
}

inline Parts split(const QString& text)
{
	Parts parts;
	const auto line = text.trimmed();
	if (line.startsWith(QLatin1Char('"')))
	{
		const auto end = line.indexOf(QLatin1Char('"'), 1);
		parts.quoted = true;
		if (end < 0)
		{
			// кавычка не закрыта: весь остаток — путь (официальный разбор в этом случае не нашёл бы программу)
			parts.program = line.mid(1).trimmed();
		}
		else
		{
			parts.program = line.mid(1, end - 1);
			parts.arguments = line.mid(end + 1);
		}
		return parts;
	}
	// путь без кавычек: программа кончается на первом «.exe», «.bat» и т. п., за которым пробел или конец строки
	static const QRegularExpression executable(QStringLiteral(R"(^(.+?\.(?:exe|com|bat|cmd|msi|lnk|msc|cpl|vbs|js))(?=\s|$))"),
											   QRegularExpression::CaseInsensitiveOption);
	if (isAbsolute(line) || line.startsWith(QLatin1Char('%')) || line.contains(QLatin1Char('\\')))
	{
		const auto match = executable.match(line);
		if (match.hasMatch())
		{
			parts.program = match.captured(1);
			parts.arguments = line.mid(parts.program.size());
			return parts;
		}
	}
	const auto space = line.indexOf(QLatin1Char(' '));
	parts.program = space < 0 ? line : line.left(space);
	parts.arguments = space < 0 ? QString() : line.mid(space);
	return parts;
}

inline bool needsShell(const QString& program)
{
	if (program.contains(QLatin1Char('%')))
	{
		return true;
	}
	const auto dot = program.lastIndexOf(QLatin1Char('.'));
	const auto extension = dot < 0 ? QString() : program.mid(dot + 1).toLower();
	static const QStringList viaShell = {QStringLiteral("msi"), QStringLiteral("lnk"), QStringLiteral("msc"), QStringLiteral("cpl"),
										 QStringLiteral("vbs"), QStringLiteral("js"), QStringLiteral("bat"), QStringLiteral("cmd")};
	if (viaShell.contains(extension))
	{
		return true;
	}
	// относительный путь (с разделителем): прямой запуск ищет его от каталога службы, а не от профиля ученика
	return isAbsolute(program) == false && (program.contains(QLatin1Char('\\')) || program.contains(QLatin1Char('/')));
}

// знаки, которые cmd.exe считает своими, закрываем ^ (вне кавычек)
inline QString escapeForCmd(const QString& arguments)
{
	QString result;
	bool inQuotes = false;
	for (const auto ch : arguments)
	{
		if (ch == QLatin1Char('"'))
		{
			inQuotes = !inQuotes;
		}
		else if (inQuotes == false && QStringLiteral("&|<>^()").contains(ch))
		{
			result += QLatin1Char('^');
		}
		result += ch;
	}
	return result;
}

inline QString normalize(const QString& text)
{
	const auto line = text.trimmed();
	if (line.isEmpty())
	{
		return line;
	}
	const auto parts = split(line);
	if (parts.program.isEmpty())
	{
		return line;
	}
	if (needsShell(parts.program))
	{
		return QStringLiteral("\"cmd.exe\" /c start \"\" \"%1\"%2").arg(parts.program, escapeForCmd(parts.arguments));
	}
	// имя без пути (notepad, calc) оставляем как набрано; всё с путём или пробелом — в кавычки
	if (parts.quoted == false && parts.program.contains(QLatin1Char(' ')) == false && isAbsolute(parts.program) == false)
	{
		return line;
	}
	return QStringLiteral("\"%1\"%2").arg(parts.program, parts.arguments);
}

inline QStringList normalize(const QStringList& lines)
{
	QStringList result;
	for (const auto& line : lines)
	{
		const auto fixed = normalize(line);
		if (fixed.isEmpty() == false)
		{
			result.append(fixed);
		}
	}
	return result;
}

} // namespace AppCommand
