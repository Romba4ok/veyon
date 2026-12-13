// SPDX-License-Identifier: GPL-2.0-or-later
// Блокировка на уроке (ученический ПК): сайты — политиками браузеров, программы — завершением.
// Работает в veyon-server с правами системы, переживает перезагрузку и сама снимается по сроку.

#pragma once

#include <QObject>
#include <QStringList>
#include <QTimer>

// программы из меню «Пуск» всех пользователей: «название\tпуть к .exe»
QStringList installedPrograms();


class LessonBlock : public QObject
{
public:
	// root — ветка реестра с состоянием и политиками; проверка подставляет свою в HKEY_CURRENT_USER
	explicit LessonBlock(const QString& root = QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE"), QObject* parent = nullptr);

	// «https://www.youtube.com/watch» → «youtube.com»; пусто, если это не адрес сайта
	static QString host(const QString& site);
	// имя .exe из имени или пути в кавычках; пусто, если закрывать это нельзя (Windows, Veyon)
	static QString program(const QString& value);

	// minutes = 0 — пока не снимут
	void apply(const QStringList& sites, const QStringList& programs, int minutes);
	void clear();
	// после перезапуска и после того, как экзамен убрал свои политики
	void restore();
	// закрыть открытые браузеры, чтобы уже загруженная страница не осталась на экране
	static void closeBrowsers();

private:
	void writeSites(const QStringList& hosts);
	void removeSites();
	void enforce();
	QString stateKey() const;

	const QString m_root;
	QStringList m_programs;
	QTimer m_timer;
};
