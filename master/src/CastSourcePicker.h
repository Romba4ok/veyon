// SPDX-License-Identifier: GPL-2.0-or-later
// Что показывать — весь экран (монитор) или одно окно, как в Discord. Выбор хранит caspian-host (source.json),
// он один на все показы: ученическим ПК («Показать мой экран») и доскам. Окно показывается, даже если его
// перекрыли другие окна; свёрнутое или закрытое окно замирает на последнем кадре (весь экран не показывается).

#pragma once

#include <QJsonObject>
#include <QString>

class QWidget;

namespace CastSourcePicker
{

// POST к локальному API caspian-host этой учётной записи (адрес и ключ — %APPDATA%\CaspianScreen\window.url);
// пустой ответ — программа не отвечает или не знает запроса
QJsonObject hostCall(const QString& path, const QJsonObject& body = {}, int timeoutMs = 4000);

// окно выбора; action — надпись главной кнопки («Показать»). true — выбрано и уже применено, либо выбирать
// не из чего (нет caspian-host или он старый — показ пойдёт как раньше); false — отмена
bool pick(QWidget* parent, const QString& action = QStringLiteral("Показать"));

// короткое описание текущего источника («Монитор 1 (основной), 1920×1080», «Окно «…»»); пусто — неизвестно
QString currentText();

}
