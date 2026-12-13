// SPDX-License-Identifier: GPL-2.0-or-later
// «Файлы ПК», сторона ученика: операции с файлами с правами вошедшего пользователя.
// Запрос и ответ — карты значений, чтобы их можно было передать одним сообщением Veyon и проверить без сети.
// Удаляется только в корзину ученика: насовсем отсюда ничего не стирается.

#pragma once

#include <QVariantMap>

namespace FileOps
{

// часть файла в одном сообщении
constexpr int ChunkSize = 256 * 1024;
// больше записей одна папка не отдаёт
constexpr int MaximumEntries = 5000;
// незаконченная передача лежит рядом под этим именем
inline const QString PartSuffix = QStringLiteral(".veyon-part");

// имя, под которым можно создать файл: без разделителей пути и служебных имён Windows
bool isSafeName(const QString& name);

// request: op = roots | list | read | write | mkdir | cancel | newfile | rename | delete | copy | move;
// path, offset, data, last, overwrite, seq; name — новое имя (rename), to — папка назначения (copy, move)
// ответ повторяет seq, op и path; при ошибке есть error (и exists, если мешает уже имеющийся файл)
QVariantMap handle(const QVariantMap& request);

// для передачи сообщением Veyon: всё, кроме содержимого файла, — в JSON (свои списки Veyon ограничивает
// 1024 элементами и малой вложенностью), содержимое (data) — отдельным набором байтов
void pack(const QVariantMap& values, QByteArray& json, QByteArray& chunk);
QVariantMap unpack(const QByteArray& json, const QByteArray& chunk);

}
