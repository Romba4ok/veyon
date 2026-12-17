// SPDX-License-Identifier: GPL-2.0-or-later
// Сторона преподавателя без окна: отправка запросов (не все сразу), сроки ответа, журнал изменений,
// очередь для выключенных компьютеров и профили. Файлы — в %APPDATA%\Veyon\RemoteSettings.

#pragma once

#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QUuid>

#include "ComputerControlInterface.h"
#include "Feature.h"

class QTimer;
class VeyonMasterInterface;

class RemoteSettingsManager : public QObject
{
	Q_OBJECT
public:
	RemoteSettingsManager(Feature::Uid featureUid, VeyonMasterInterface& master, QObject* parent);

	static bool isOnline(const ComputerControlInterface::Pointer& computer)
	{
		return computer->state() == ComputerControlInterface::State::Connected;
	}

	// этот раздел сейчас на экране: его чтение идёт впереди остальных
	void focus(const QString& category)
	{
		m_focus = category;
	}
	// чтение одной категории; only — только перечисленное (долгое читается по кнопке, а не при открытии раздела)
	void query(const ComputerControlInterface::Pointer& computer, const QString& category, const QStringList& only = {});
	// Долгие и тяжёлые для сети операции идут по очереди: не больше ParallelHeavy ПК разом (установка из папки,
	// winget, обновления Windows). После запуска обновлений Windows место держится ещё HeavyPauseMinutes:
	// ПК продолжает скачивать и после ответа
	static constexpr int ParallelHeavy = 4;
	static constexpr int HeavyPauseMinutes = 10;
	static bool isHeavyId(const QString& id);
	// сколько таких операций ждёт своей очереди
	int queuedHeavy() const;
	// последний ответ ПК по разделу: показывается сразу, пока идёт новое чтение
	Q_INVOKABLE void remember(const QString& host, const QString& category, const QJsonObject& answer);
	Q_INVOKABLE QJsonObject cached(const QString& host, const QString& category) const;
	Q_INVOKABLE QDateTime cachedAt(const QString& host, const QString& category) const;
	// ответ на запрос only дополняет прежний ответ; отложенное (status «deferred») не затирает уже прочитанное
	static QJsonObject mergeAnswer(const QJsonObject& before, const QJsonObject& fresh);
	// changes: [{id, value, key, title}]; batch объединяет одну операцию в журнале
	void apply(const ComputerControlInterface::Pointer& computer, const QJsonArray& changes,
			   const QString& scope, const QUuid& batch);
	// новый пароль локальной учётной записи; старый не нужен. forbid — запретить ей менять пароль самой.
	// Пароль уходит зашифрованным ключом самого компьютера и нигде не сохраняется
	void setPassword(const ComputerControlInterface::Pointer& computer, const QString& account, const QString& password,
					 bool forbid, const QUuid& batch);
	// отложить до появления компьютера в сети, но не дольше hours часов
	// установка из временной общей папки преподавателя: пароль папки уходит зашифрованным ключом ПК
	void installFromShare(const ComputerControlInterface::Pointer& computer, const QJsonObject& params,
						  const QString& password, const QUuid& batch);
	// сколько установок ещё идёт или ждёт очереди
	int pendingInstalls() const;
	void postpone(const ComputerControlInterface::Pointer& computer, const QJsonArray& changes,
				  const QString& scope, int hours);
	// компьютер без связи пропущен: запись в журнале, на ПК ничего не уходит
	void recordSkipped(const ComputerControlInterface::Pointer& computer, const QJsonArray& changes,
					   const QString& scope, const QUuid& batch);
	void receive(const ComputerControlInterface::Pointer& computer, const QUuid& id, const QByteArray& data);
	// убрать из очереди то, что ещё не отправлено
	void cancelPending();
	int pendingApply() const;
	int pending() const
	{
		return int(m_waiting.size() + m_running.size());
	}

	const QJsonArray& history() const
	{
		return m_history;
	}
	void clearHistory();
	const QJsonArray& postponed() const
	{
		return m_postponed;
	}
	void dropPostponed();

	static QString directory();
	static QStringList profiles();
	static QJsonObject readProfile(const QString& name);
	static bool writeProfile(const QString& name, const QJsonObject& profile);
	static void removeProfile(const QString& name);

Q_SIGNALS:
	// error пуст — answer получен
	void queried(const QString& host, const QString& category, const QString& error, const QJsonObject& answer);
	void historyChanged();
	void progressChanged();

private:
	struct Request {
		QUuid id;
		ComputerControlInterface::Pointer computer;
		QJsonObject body;
		QUuid batch;
		QTimer* deadline = nullptr;
		QString secret;	// пароль, пока не получен ключ компьютера
	};

	static bool isHeavy(const Request& request);
	int activeHolds() const;
	void forgetHost(const QString& host);
	void enqueue(Request request);
	void sendNext();
	void complete(const Request& request, const QString& error, const QJsonObject& answer);
	void runPostponed();
	void addHistory(const Request& request, const QJsonObject& change, const QJsonObject& result);

	int nextRequest() const;

	const Feature::Uid m_featureUid;
	QString m_focus;
	VeyonMasterInterface& m_master;
	QList<Request> m_waiting;
	QHash<QUuid, Request> m_running;
	QJsonArray m_history;
	QJsonArray m_postponed;

	struct Cached {
		QJsonObject data;
		QDateTime at;
	};
	QHash<QString, QHash<QString, Cached>> m_cache;
	mutable QList<QDateTime> m_holds;
};
