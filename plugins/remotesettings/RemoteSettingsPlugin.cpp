// SPDX-License-Identifier: GPL-2.0-or-later

#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>

#include "CleanupDialog.h"
#include "FeatureMessage.h"
#include "RemoteSettingsDialog.h"
#include "RemoteSettingsManager.h"
#include "RemoteSettingsPlugin.h"
#include "VeyonCore.h"
#include "VeyonMasterInterface.h"
#include "VeyonServerInterface.h"

#ifdef Q_OS_WIN
#include <windows.h>
#endif


namespace
{

QByteArray resource(const QString& name)
{
	QFile file(QStringLiteral(":/remotesettings/") + name);
	if (file.open(QIODevice::ReadOnly) == false)
	{
		return {};
	}
	auto data = file.readAll();
	if (data.startsWith("\xEF\xBB\xBF"))
	{
		data.remove(0, 3);
	}
	return data;
}


QByteArray failure(const QString& message)
{
	return QJsonDocument(QJsonObject{{QStringLiteral("v"), RemoteSettingsPlugin::ProtocolVersion},
									 {QStringLiteral("error"), message}}).toJson(QJsonDocument::Compact);
}

}



RemoteSettingsPlugin::RemoteSettingsPlugin(QObject* parent) :
	QObject(parent),
	m_feature(QStringLiteral("RemoteSettings"),
			  Feature::Flags(Feature::Flag::Action) | Feature::Flag::AllComponents,
			  Feature::Uid(QStringLiteral("7f1d6a3b-2c4e-4d8a-9b17-5e0c3a8f2d11")), Feature::Uid(),
			  QStringLiteral("Панель управления"), {},
			  QStringLiteral("Настройки Windows на выбранных компьютерах"), QString{}),
	m_cleanup(QStringLiteral("RoomCleanup"),
			  Feature::Flags(Feature::Flag::Action) | Feature::Flag::Master,
			  Feature::Uid(QStringLiteral("a94d2c7e-61b0-4f35-8c1a-7d5e2b930f46")), Feature::Uid(),
			  QStringLiteral("Навести порядок"), {},
			  QStringLiteral("Закрыть программы учеников, выйти из аккаунтов и вернуть обои"), QString{}),
	m_features({m_feature, m_cleanup})
{
}



bool RemoteSettingsPlugin::startFeature(VeyonMasterInterface& master, const Feature& feature,
										const ComputerControlInterfaceList& computerControlInterfaces)
{
	if (feature.uid() != m_feature.uid() && feature.uid() != m_cleanup.uid())
	{
		return false;
	}

	if (m_manager == nullptr)
	{
		m_manager = new RemoteSettingsManager(m_feature.uid(), master, this);
	}

	if (feature.uid() == m_cleanup.uid())
	{
		if (computerControlInterfaces.isEmpty() == false)
		{
			auto dialog = new CleanupDialog(*m_manager, master, computerControlInterfaces);
			dialog->setAttribute(Qt::WA_DeleteOnClose);
			dialog->show();
		}
		return true;
	}

	if (m_dialog)
	{
		if (computerControlInterfaces.isEmpty() == false)
		{
			m_dialog->setTargets(computerControlInterfaces);
		}
		m_dialog->applyStartRequest();
	}
	else
	{
		m_dialog = new RemoteSettingsDialog(*m_manager, master, computerControlInterfaces);
		m_dialog->setAttribute(Qt::WA_DeleteOnClose);
	}

	m_dialog->show();
	m_dialog->raise();
	m_dialog->activateWindow();

	return true;
}



bool RemoteSettingsPlugin::handleFeatureMessage(ComputerControlInterface::Pointer computerControlInterface,
												const FeatureMessage& message)
{
	if (message.featureUid() != m_feature.uid())
	{
		return false;
	}

	if (m_manager && message.command<FeatureCommand>() == FeatureCommand::Reply)
	{
		m_manager->receive(computerControlInterface, message.argument(Argument::RequestId).toUuid(),
						   message.argument(Argument::Data).toByteArray());
	}

	return true;
}



// кому разрешено слать команды, решает сам Veyon (ключи или вход и правила доступа): неподтверждённое
// соединение до этой функции не доходит. Выполняются только операции из списков agent.ps1
bool RemoteSettingsPlugin::handleFeatureMessage(VeyonServerInterface& server, const MessageContext& messageContext,
												const FeatureMessage& message)
{
	if (message.featureUid() != m_feature.uid())
	{
		return false;
	}

	if (message.command<FeatureCommand>() != FeatureCommand::Request)
	{
		return true;
	}

	m_server = &server;
	const auto id = message.argument(Argument::RequestId).toUuid();
	// повтор того же запроса не выполняется второй раз
	if (id.isNull() || m_seen.contains(id))
	{
		return true;
	}
	m_seen.append(id);
	while (m_seen.size() > 500)
	{
		m_seen.removeFirst();
	}

	m_tasks.enqueue({messageContext, id, message.argument(Argument::Data).toByteArray()});

	const auto request = QJsonDocument::fromJson(m_tasks.last().request).object();
	const auto operation = request.value(QStringLiteral("op")).toString();
	QString error;
	if (message.argument(Argument::Version).toInt() != ProtocolVersion)
	{
		error = QStringLiteral("версии программы преподавателя и ученического ПК различаются: обновите Veyon");
	}
	else if (QStringList{QStringLiteral("query"), QStringLiteral("apply"), QStringLiteral("key"),
					  QStringLiteral("password"), QStringLiteral("install")}.contains(operation) == false)
	{
		error = QStringLiteral("неизвестная операция");
	}
	else if (m_tasks.size() > 30)
	{
		error = QStringLiteral("слишком много запросов подряд");
	}

	if (error.isEmpty() == false)
	{
		m_tasks.removeLast();
		FeatureMessage reply{m_feature.uid(), FeatureCommand::Reply};
		reply.addArgument(Argument::RequestId, id).addArgument(Argument::Data, failure(error));
		server.sendFeatureMessageReply(messageContext, reply);
		return true;
	}

	if (operation == QStringLiteral("apply"))
	{
		// журнал на самом ПК: какие настройки менялись, без значений
		QStringList changed;
		const auto changes = request.value(QStringLiteral("changes")).toArray();
		for (const auto& change : changes)
		{
			changed.append(change.toObject().value(QStringLiteral("id")).toString());
		}
		vInfo() << "remote settings apply" << changed;
	}
	else if (operation == QStringLiteral("password"))
	{
		vInfo() << "remote settings: new password for account" << request.value(QStringLiteral("account")).toString();
	}
	else if (operation == QStringLiteral("install"))
	{
		// только имя файла: пароль и параметры в журнал не пишутся
		vInfo() << "remote settings: install from teacher share" << request.value(QStringLiteral("file")).toString();
	}

	runNext();

	return true;
}



void RemoteSettingsPlugin::runNext()
{
	if (m_process || m_tasks.isEmpty())
	{
		return;
	}

#ifndef Q_OS_WIN
	finish(failure(QStringLiteral("панель управления работает только с Windows")));
	return;
#endif

	const auto bootstrap = QString::fromUtf8(resource(QStringLiteral("bootstrap.ps1")));
	const auto encoded = QByteArray(reinterpret_cast<const char*>(bootstrap.utf16()), bootstrap.size() * 2).toBase64();
	const QJsonObject input{
		{QStringLiteral("script"), QString::fromUtf8(resource(QStringLiteral("agent.ps1")))},
		{QStringLiteral("request"), QJsonDocument::fromJson(m_tasks.head().request).object()}};
	const auto operationName = input.value(QStringLiteral("request")).toObject().value(QStringLiteral("op")).toString();
	const auto apply = operationName == QStringLiteral("apply");
	const auto install = operationName == QStringLiteral("install");

	m_process = new QProcess(this);
	connect(m_process, &QProcess::finished, this, [this]() {
		auto answer = m_process->readAllStandardOutput().trimmed();
		if (QJsonDocument::fromJson(answer).isObject() == false)
		{
			vWarning() << "remote settings agent:" << m_process->readAllStandardError().left(2000);
			answer = failure(QStringLiteral("сценарий на компьютере не ответил"));
		}
		finish(answer);
	});
	connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
		if (error == QProcess::FailedToStart)
		{
			finish(failure(QStringLiteral("не удалось запустить PowerShell")));
		}
	});

	m_deadline = new QTimer(m_process);
	m_deadline->setSingleShot(true);
	connect(m_deadline, &QTimer::timeout, m_process, [this]() { m_process->kill(); });
	// удаление программ идёт долго, чтение — нет
	m_deadline->start(install ? 60 * 60 * 1000 : apply ? 15 * 60 * 1000 : 3 * 60 * 1000);

#ifdef Q_OS_WIN
	// без этого на экране ПК, где идёт чтение настроек, мигает окно PowerShell (на ПК преподавателя это видно)
	m_process->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* arguments) {
		arguments->flags = (arguments->flags & ~DWORD(CREATE_NEW_CONSOLE)) | CREATE_NO_WINDOW;
	});
#endif
	m_process->start(qEnvironmentVariable("SystemRoot") + QStringLiteral("/System32/WindowsPowerShell/v1.0/powershell.exe"),
					 {QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"), QStringLiteral("-WindowStyle"), QStringLiteral("Hidden"),
					  QStringLiteral("-EncodedCommand"), QString::fromLatin1(encoded)});
	m_process->write(QJsonDocument(input).toJson(QJsonDocument::Compact));
	m_process->closeWriteChannel();
}



void RemoteSettingsPlugin::finish(const QByteArray& answer)
{
	if (m_process)
	{
		m_process->disconnect(this);
		m_process->deleteLater();
		m_process = nullptr;
		m_deadline = nullptr;
	}

	if (m_tasks.isEmpty())
	{
		return;
	}

	const auto task = m_tasks.dequeue();
	if (m_server)
	{
		FeatureMessage reply{m_feature.uid(), FeatureCommand::Reply};
		reply.addArgument(Argument::RequestId, task.id).addArgument(Argument::Data, answer);
		m_server->sendFeatureMessageReply(task.context, reply);
	}

	QTimer::singleShot(0, this, &RemoteSettingsPlugin::runNext);
}
