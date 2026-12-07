// SPDX-License-Identifier: GPL-2.0-or-later

#include <QHash>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QStringDecoder>

#include "ComputerCsv.h"


namespace
{

constexpr int MaximumBytes = 2 * 1024 * 1024;
constexpr int MaximumRows = 5000;


// Excel сохраняет CSV в кодировке Windows, а не в UTF-8
QString decode(const QByteArray& data)
{
	const auto marked = QStringConverter::encodingForData(data);
	if (marked)
	{
		return QStringDecoder(*marked).decode(data);
	}

	QStringDecoder utf8(QStringConverter::Utf8);
	const QString text = utf8.decode(data);
	return utf8.hasError() ? QString::fromLocal8Bit(data) : text;
}


QList<QStringList> split(const QString& text, QChar delimiter)
{
	QList<QStringList> rows;
	QStringList row;
	QString cell;
	bool quoted = false;

	for (qsizetype i = 0; i < text.size(); ++i)
	{
		const auto c = text[i];
		if (quoted)
		{
			if (c != QLatin1Char('"'))
			{
				cell += c;
			}
			else if (i + 1 < text.size() && text[i + 1] == c)
			{
				cell += c;
				++i;
			}
			else
			{
				quoted = false;
			}
		}
		else if (c == QLatin1Char('"') && cell.isEmpty())
		{
			quoted = true;
		}
		else if (c == delimiter)
		{
			row.append(cell);
			cell.clear();
		}
		else if (c == QLatin1Char('\n'))
		{
			row.append(cell);
			rows.append(row);
			row.clear();
			cell.clear();
		}
		else if (c != QLatin1Char('\r'))
		{
			cell += c;
		}
	}

	if (cell.isEmpty() == false || row.isEmpty() == false)
	{
		row.append(cell);
		rows.append(row);
	}

	return rows;
}


// значения, которые Excel принял бы за формулу
bool looksLikeFormula(const QString& value)
{
	return value.isEmpty() == false && QStringLiteral("=+-@\t").contains(value.front());
}


QString clean(const QString& value)
{
	auto text = value.trimmed();
	if (text.startsWith(QLatin1Char('\'')) && looksLikeFormula(text.mid(1)))
	{
		text.remove(0, 1);
	}
	return text;
}


QString key(const QString& location, const QString& name)
{
	return location.toLower() + QLatin1Char('\n') + name.toLower();
}


QString address(const QString& host, const QString& mac)
{
	auto digits = mac.toLower();
	digits.remove(QLatin1Char(':')).remove(QLatin1Char('-'));
	return host.toLower() + QLatin1Char('\n') + digits;
}

}



ComputerCsv::Parsed ComputerCsv::parse(const QByteArray& data)
{
	Parsed result;

	if (data.size() > MaximumBytes)
	{
		result.errors.append(QStringLiteral("Файл больше 2 МБ — это не список компьютеров."));
		return result;
	}

	const auto text = decode(data);
	const auto firstLine = text.section(QLatin1Char('\n'), 0, 0);
	QChar delimiter = QLatin1Char(';');
	for (const QChar candidate : {QChar(u'\t'), QChar(u',')})
	{
		if (firstLine.count(candidate) > firstLine.count(delimiter))
		{
			delimiter = candidate;
		}
	}

	const auto rows = split(text, delimiter);

	// столбцы: кабинет, имя, адрес, MAC
	static const QList<QStringList> titles{
		{QStringLiteral("кабинет"), QStringLiteral("аудитория"), QStringLiteral("room"), QStringLiteral("location")},
		{QStringLiteral("имя"), QStringLiteral("имя пк"), QStringLiteral("компьютер"), QStringLiteral("name"), QStringLiteral("computer")},
		{QStringLiteral("адрес"), QStringLiteral("ip"), QStringLiteral("ip-адрес"), QStringLiteral("host"), QStringLiteral("hostname")},
		{QStringLiteral("mac"), QStringLiteral("mac-адрес"), QStringLiteral("mac address")}};

	QList<int> columns{0, 1, 2, 3};
	int first = 0;

	if (rows.isEmpty() == false)
	{
		QList<int> found{-1, -1, -1, -1};
		for (int column = 0; column < rows[0].size(); ++column)
		{
			const auto title = rows[0][column].trimmed().toLower();
			for (int field = 0; field < titles.size(); ++field)
			{
				if (found[field] < 0 && titles[field].contains(title))
				{
					found[field] = column;
				}
			}
		}

		if (found.count(-1) <= 2)
		{
			if (found[0] < 0 || (found[1] < 0 && found[2] < 0))
			{
				result.errors.append(QStringLiteral("В заголовке нужны столбцы «Кабинет» и «Имя» или «Адрес»."));
				return result;
			}
			columns = found;
			first = 1;
		}
	}

	static const QRegularExpression forbidden{QStringLiteral("[;\\x00-\\x1F]")};
	static const QRegularExpression macAddress{QStringLiteral("^([0-9A-Fa-f]{2}[:-]?){5}[0-9A-Fa-f]{2}$")};

	for (int number = first; number < rows.size(); ++number)
	{
		const auto& cells = rows[number];
		if (cells.join(QString()).trimmed().isEmpty())
		{
			continue;
		}

		const auto value = [&cells, &columns](int field) {
			return columns[field] < 0 ? QString() : clean(cells.value(columns[field]));
		};
		Row row{value(0), value(1), value(2), value(3), {}, {}};

		const auto fail = [&result, number](const QString& what) {
			result.errors.append(QStringLiteral("Строка %1: %2").arg(number + 1).arg(what));
		};

		if (row.name.isEmpty())
		{
			row.name = row.host;
		}
		if (row.host.isEmpty())
		{
			row.host = row.name;
		}

		if (row.location.isEmpty())
		{
			fail(QStringLiteral("не указан кабинет"));
		}
		else if (row.name.isEmpty())
		{
			fail(QStringLiteral("нет ни имени, ни адреса"));
		}
		else if ((row.location + row.name + row.host + row.mac).contains(forbidden))
		{
			fail(QStringLiteral("в значении есть «;» или перенос строки"));
		}
		else if (row.host.contains(QLatin1Char(' ')))
		{
			fail(QStringLiteral("в адресе пробел"));
		}
		else if (row.mac.isEmpty() == false && macAddress.match(row.mac).hasMatch() == false)
		{
			fail(QStringLiteral("MAC записан неверно"));
		}
		else
		{
			result.rows.append(row);
		}
	}

	if (result.rows.size() > MaximumRows)
	{
		result.errors.append(QStringLiteral("Слишком много строк (больше %1).").arg(MaximumRows));
	}
	else if (result.rows.isEmpty() && result.errors.isEmpty())
	{
		result.errors.append(QStringLiteral("В файле нет компьютеров."));
	}

	return result;
}



QByteArray ComputerCsv::write(const QList<Row>& rows)
{
	const auto cell = [](QString value) {
		if (looksLikeFormula(value))
		{
			value.prepend(QLatin1Char('\''));
		}
		if (value.contains(QLatin1Char(';')) || value.contains(QLatin1Char('"')) ||
			value.contains(QLatin1Char('\n')) || value.contains(QLatin1Char('\r')))
		{
			value.replace(QLatin1Char('"'), QStringLiteral("\"\""));
			value = QLatin1Char('"') + value + QLatin1Char('"');
		}
		return value;
	};

	QString text = QStringLiteral("Кабинет;Имя;Адрес;MAC;Статус;Пользователь\r\n");
	for (const auto& row : rows)
	{
		text += QStringList{cell(row.location), cell(row.name), cell(row.host), cell(row.mac),
							cell(row.status), cell(row.user)}.join(QLatin1Char(';')) + QStringLiteral("\r\n");
	}

	return QByteArrayLiteral("\xEF\xBB\xBF") + text.toUtf8();
}



QByteArray ComputerCsv::toVeyonFormat(const QList<Row>& rows)
{
	QString text;
	for (const auto& row : rows)
	{
		text += QStringList{row.location, row.name, row.host, row.mac}.join(QLatin1Char(';')) + QLatin1Char('\n');
	}
	return text.toUtf8();
}



ComputerCsv::Comparison ComputerCsv::compare(const QList<Row>& rows, const QJsonArray& directory)
{
	QHash<QString, QString> locations;
	for (const auto& value : directory)
	{
		const auto object = value.toObject();
		if (object.value(QStringLiteral("Type")).toInt() == 2)
		{
			locations[object.value(QStringLiteral("Uid")).toString()] = object.value(QStringLiteral("Name")).toString();
		}
	}

	// Veyon ищет кабинет с учётом регистра: пишем его так, как он уже назван
	QHash<QString, QString> spelling;
	for (const auto& location : std::as_const(locations))
	{
		spelling.insert(location.toLower(), location);
	}

	QSet<QString> names;
	QSet<QString> entries;
	for (const auto& value : directory)
	{
		const auto object = value.toObject();
		if (object.value(QStringLiteral("Type")).toInt() == 3)
		{
			const auto name = key(locations.value(object.value(QStringLiteral("ParentUid")).toString()),
								  object.value(QStringLiteral("Name")).toString());
			names.insert(name);
			entries.insert(name + QLatin1Char('\n') + address(object.value(QStringLiteral("HostAddress")).toString(),
															  object.value(QStringLiteral("MacAddress")).toString()));
		}
	}

	Comparison result;
	for (const auto& row : rows)
	{
		const auto name = key(row.location, row.name);
		const auto entry = name + QLatin1Char('\n') + address(row.host, row.mac);
		if (entries.contains(entry))
		{
			++result.existing;
			continue;
		}
		result.changed += names.contains(name) ? 1 : 0;
		auto added = row;
		const auto folded = row.location.toLower();
		if (spelling.contains(folded) == false)
		{
			spelling.insert(folded, row.location);
		}
		added.location = spelling.value(folded);
		result.fresh.append(added);
		entries.insert(entry);
	}

	return result;
}
