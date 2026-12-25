// SPDX-License-Identifier: GPL-2.0-or-later
// Привязка досок из Configurator по ключу Veyon, без кода (PROTOCOL.md §5а): Master просит программу трансляции
// (/api/board/adopt), та находит доску по MAC (или IP) и привязывает её закрытым ключом Veyon этого ПК - если в приложении
// на доске загружен открытый ключ из той же пары. Одна и та же доска пробуется не чаще раза в минуту; последняя причина
// неудачи хранится, чтобы показать её в «Трансляции».
#pragma once

#include <QDateTime>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include "BoardHost.h"

namespace BoardAdopt
{

struct Attempt
{
	qint64 at = 0;
	bool busy = false;
	QString error;	// пусто - ещё не пробовали или привязана
};

inline QHash<QString, Attempt>& attempts()
{
	static QHash<QString, Attempt> map;
	return map;
}

inline QString keyOf(const QString& ip, const QString& mac)
{
	QString key = mac.toUpper();
	key.remove(QRegularExpression(QStringLiteral("[^0-9A-F]"))); // «78:22:…» из Configurator и «782288…» - одна доска
	return key.isEmpty() ? ip : key;
}

inline QString lastError(const QString& ip, const QString& mac)
{
	return attempts().value(keyOf(ip, mac)).error;
}

// попробовать привязать; done(ok) - когда программа ответила. false - пробовали недавно или пробуем сейчас
inline bool tryAdopt(BoardHost& host, const QString& ip, const QString& mac, std::function<void(bool)> done = {})
{
	if (host.state().ready == false || (ip.isEmpty() && mac.isEmpty()))
	{
		return false;
	}
	auto& attempt = attempts()[keyOf(ip, mac)];
	const auto now = QDateTime::currentMSecsSinceEpoch();
	if (attempt.busy || now - attempt.at < 60000)
	{
		return false;
	}
	attempt.busy = true;
	attempt.at = now;
	const auto key = keyOf(ip, mac);
	// поиск по MAC может опросить всю подсеть: до 20 с
	host.call(QStringLiteral("/api/board/adopt"),
			  QJsonDocument(QJsonObject{{QStringLiteral("ip"), ip}, {QStringLiteral("mac"), mac}}).toJson(QJsonDocument::Compact),
			  [key, done](const QJsonObject& reply, const QString& error) {
				  auto& attempt = attempts()[key];
				  attempt.busy = false;
				  const bool ok = error.isEmpty() && reply.value(QStringLiteral("ok")).toBool();
				  attempt.error = ok ? QString() : error.isEmpty() ? reply.value(QStringLiteral("error")).toString() : error;
				  if (done)
				  {
					  done(ok);
				  }
			  },
			  30000);
	return true;
}

}
