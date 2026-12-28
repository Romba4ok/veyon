// SPDX-License-Identifier: GPL-2.0-or-later
// Что показывать — весь экран (монитор) или одно окно, как в Discord. Выбор хранит caspian-host (source.json),
// он один на все показы: ученическим ПК («Показать мой экран») и доскам. Окно показывается, даже если его
// перекрыли другие окна; свёрнутое или закрытое окно замирает на последнем кадре (весь экран не показывается).

#pragma once

#include <QImage>
#include <QJsonObject>
#include <QString>
#include <QVector>

class QWidget;

namespace CastSourcePicker
{

// ученический ПК, чей экран можно показать остальным (вкладка «Экран ученика»)
struct Student
{
	QString name;
	QImage picture;
};

// что выбрал преподаватель в «Демонстрации»
struct Choice
{
	bool fullscreen = true;	// на весь экран с блокировкой ввода; иначе в окне
	int student = -1;		// номер в списке students; -1 — свой экран или окно (уже применено в caspian-host)
};

// POST к локальному API caspian-host этой учётной записи (адрес и ключ — %APPDATA%\CaspianScreen\window.url);
// пустой ответ — программа не отвечает или не знает запроса
QJsonObject hostCall(const QString& path, const QJsonObject& body = {}, int timeoutMs = 4000);

// окно выбора; action — надпись главной кнопки («Показать»). true — выбрано и уже применено, либо выбирать
// не из чего (нет caspian-host или он старый — показ пойдёт как раньше); false — отмена
bool pick(QWidget* parent, const QString& action = QStringLiteral("Показать"));

// то же для «Демонстрации»: ещё «на весь экран / в окне» и вкладка «Экран ученика»; окно открывается и без caspian-host
// (тогда «Экраны» — один пункт «Весь экран», показ пойдёт по VNC). choice — на входе прошлый выбор, на выходе новый
bool pickDemo(QWidget* parent, Choice& choice, const QVector<Student>& students);

// короткое описание текущего источника («Монитор 1 (основной), 1920×1080», «Окно «…»»); пусто — неизвестно
QString currentText();

}
