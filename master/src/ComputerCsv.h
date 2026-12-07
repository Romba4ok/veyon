// SPDX-License-Identifier: GPL-2.0-or-later
// CSV со списком компьютеров: разбор, запись и сравнение с каталогом Veyon.

#pragma once

#include <QJsonArray>
#include <QList>
#include <QString>
#include <QStringList>

namespace ComputerCsv
{

struct Row
{
	QString location;
	QString name;
	QString host;
	QString mac;
	QString status;
	QString user;
};

struct Parsed
{
	QList<Row> rows;
	QStringList errors;	// если не пусто, импортировать нельзя
};

struct Comparison
{
	QList<Row> fresh;	// таких записей в каталоге нет
	int existing = 0;
	int changed = 0;	// из новых: имя в кабинете занято записью с другим адресом или MAC
};

Parsed parse(const QByteArray& data);

// для Excel: UTF-8 с пометкой, разделитель «;»
QByteArray write(const QList<Row>& rows);

// то, что читает «veyon-cli networkobjects import … format»
QByteArray toVeyonFormat(const QList<Row>& rows);

// directory — NetworkObjects встроенного каталога Veyon
Comparison compare(const QList<Row>& rows, const QJsonArray& directory);

}
