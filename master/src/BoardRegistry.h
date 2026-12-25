// SPDX-License-Identifier: GPL-2.0-or-later
// Интерактивные доски в каталоге Veyon. Доску заводят в Configurator, как ПК: в своём кабинете, с IP и MAC.
// Такая запись - не компьютер с Veyon: Master не показывает её среди ПК и не шлёт ей команды Veyon, а рисует доской
// (кабинет и MAC берутся из каталога). Запись узнаётся по совпадению IP или MAC с доской, привязанной к программе
// трансляции, или по имени, начинающемуся с «Доска» / «Board» (ещё не привязанная доска).
// Список привязанных досок программа трансляции (caspian-host) отдаёт в /api/cast; здесь он опрашивается раз в 5 с,
// и заведённые в каталоге, но не привязанные доски тут же привязываются по ключу Veyon (BoardAdopt.h), даже если
// «Трансляцию» и карту не открывали.

#pragma once

#include <QHash>
#include <QList>
#include <QPair>
#include <QObject>
#include <QTimer>

class BoardHost;
class Computer;

class BoardRegistry : public QObject
{
	Q_OBJECT
public:
	struct Board
	{
		QString id, name, room, ip, mac;	// id - dev_id в программе трансляции
		bool online = false, live = false;
	};

	static BoardRegistry& instance();

	// привязанные доски (только версия с трансляцией: caspian-host.exe рядом с Master)
	const QList<Board>& boards() const
	{
		return m_boards;
	}

	// запись каталога Veyon - доска
	bool isBoard(const Computer& computer) const;
	bool isBoard(const QString& name, const QString& host, const QString& mac) const;
	// привязанная доска этой записи каталога (пусто - не привязана)
	QString boardFor(const QString& host, const QString& mac) const;

	static QString normalMac(const QString& mac);

Q_SIGNALS:
	void changed();

private:
	BoardRegistry();
	void poll();

	BoardHost* m_host = nullptr;
	QTimer m_timer;
	QList<Board> m_boards;
	QString m_signature;
	// записи каталога, узнанные как доски (их видят фильтр «Компьютеров» и карта): ещё не привязанные к этому ПК
	// привязываются по ключу Veyon при каждом опросе (BoardAdopt - не чаще раза в минуту на доску)
	mutable QHash<QString, QPair<QString, QString>> m_configured; // ключ (MAC или адрес) -> (адрес, MAC)
};
