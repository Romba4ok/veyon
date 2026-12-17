// SPDX-License-Identifier: GPL-2.0-or-later
// Настройка Android-устройства по ADB по сети (порт 5555): разрешения без вопросов на экране, служба управления и
// ключ админа. Те же шаги, что делает adb_setup в lab/boards/pc/admin.py.

#pragma once

#include <QString>

namespace BoardAdb
{

constexpr const char* Package = "com.example.board_viewer";

// adb.exe рядом с программой или в PATH; пусто, если не найден
QString program();
// другой adb (проверка подставляет свою программу)
void setProgram(const QString& path);

// IPv4-адрес вида 192.168.1.50: в adb попадает только настоящий адрес
bool isAddress(const QString& text);

// блокирующая; вызывать не из главного потока. Пустая строка — устройство настроено, иначе причина.
// Пустой адрес — устройство по USB (должно быть одно)
QString setup(const QString& address, const QString& key);
// «Выключить (ADB)»: reboot -p по сети; нужна отладка по сети на доске
QString powerOff(const QString& address);

}
