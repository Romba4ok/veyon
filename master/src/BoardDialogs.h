// SPDX-License-Identifier: GPL-2.0-or-later
// Небольшие окна раздела «Android-устройства»: сообщение на экране, название и группа, проверка связи.

#pragma once

#include <QString>

#include "BoardLink.h"

class QWidget;

namespace BoardDialogs
{

enum class MessageAction { Cancel, Show, Clear };

// «Сообщение на экране»: boards — на сколько устройств уйдёт (для подписи); minutes 0 — пока не уберут
MessageAction message(QWidget* parent, int boards, QString& text, int& minutes);

// «Название и группа»; пустое — как задано на самом устройстве. true — сохранить
bool rename(QWidget* parent, const QString& placeholder, QString& alias, QString& group);

// итог проверки связи
void linkTest(QWidget* parent, const QString& title, const BoardLink::LinkTest& result);

// «Не получилось на этих устройствах»: ok из total
void failures(QWidget* parent, const QString& action, int ok, int total, const QStringList& lines);

}
