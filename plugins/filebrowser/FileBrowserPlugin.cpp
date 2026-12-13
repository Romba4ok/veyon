// SPDX-License-Identifier: GPL-2.0-or-later

#include <QMessageBox>

#include "ComputerControlInterface.h"
#include "FeatureMessage.h"
#include "FeatureWorkerManager.h"
#include "FileBrowserDialog.h"
#include "FileBrowserPlugin.h"
#include "FileOps.h"
#include "PlatformPluginInterface.h"
#include "PlatformUserFunctions.h"
#include "VeyonCore.h"
#include "VeyonMasterInterface.h"
#include "VeyonServerInterface.h"
#include "VeyonWorkerInterface.h"


FileBrowserPlugin::FileBrowserPlugin(QObject* parent) :
	QObject(parent),
	m_feature(QStringLiteral("FileBrowser"),
			  Feature::Flags(Feature::Flag::Action) | Feature::Flag::AllComponents,
			  Feature::Uid(QStringLiteral("c8a1f0d3-5b64-4c29-9e7a-1d3f8b6a4c52")), Feature::Uid(),
			  QStringLiteral("Файлы ПК"), {},
			  QStringLiteral("Смотреть папки ученика, отправить и забрать файлы"), QString{}),
	m_features({m_feature})
{
}



QStringList FileBrowserPlugin::sensitiveArguments(Feature::Uid featureUid) const
{
	return featureUid == m_feature.uid() ? sensitiveArgumentKeys({Argument::Data, Argument::Chunk}) : QStringList{};
}



bool FileBrowserPlugin::startFeature(VeyonMasterInterface& master, const Feature& feature,
									 const ComputerControlInterfaceList& computerControlInterfaces)
{
	if (feature.uid() != m_feature.uid())
	{
		return false;
	}

	if (computerControlInterfaces.size() != 1)
	{
		QMessageBox::information(master.mainWindow(), m_feature.displayName(),
								 QStringLiteral("Отметьте один компьютер: файлы открываются по одному."));
		return true;
	}

	const auto computer = computerControlInterfaces.first();
	auto& dialog = m_dialogs[computer.data()];
	if (dialog.isNull())
	{
		dialog = new FileBrowserDialog(computer->computerName(), master.mainWindow());
		dialog->setAttribute(Qt::WA_DeleteOnClose);
		connect(dialog.data(), &FileBrowserDialog::request, this, [this, computer](const QVariantMap& values) {
			QByteArray data;
			QByteArray chunk;
			FileOps::pack(values, data, chunk);
			sendFeatureMessage(FeatureMessage(m_feature.uid(), FeatureCommand::Request)
								   .addArgument(Argument::RequestId, QUuid::createUuid())
								   .addArgument(Argument::Data, data)
								   .addArgument(Argument::Chunk, chunk),
							   {computer});
		});
		dialog->show();
		dialog->start();
	}
	else
	{
		dialog->show();
		dialog->raise();
		dialog->activateWindow();
	}

	return true;
}



bool FileBrowserPlugin::handleFeatureMessage(ComputerControlInterface::Pointer computerControlInterface,
											 const FeatureMessage& message)
{
	if (message.featureUid() != m_feature.uid())
	{
		return false;
	}

	const auto dialog = m_dialogs.value(computerControlInterface.data());
	if (dialog && message.command<FeatureCommand>() == FeatureCommand::Reply)
	{
		dialog->received(FileOps::unpack(message.argument(Argument::Data).toByteArray(),
										 message.argument(Argument::Chunk).toByteArray()));
	}

	return true;
}



bool FileBrowserPlugin::handleFeatureMessage(VeyonServerInterface& server, const MessageContext& messageContext,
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

	// без вошедшего пользователя запрос встал бы в очередь и выполнился позже, когда его уже не ждут
	if (VeyonCore::platform().userFunctions().isAnyUserLoggedOn() == false)
	{
		auto values = FileOps::unpack(message.argument(Argument::Data).toByteArray(), {});
		values.insert(QStringLiteral("error"), QStringLiteral("на компьютере никто не вошёл в Windows"));
		QByteArray data;
		QByteArray chunk;
		FileOps::pack(values, data, chunk);
		server.sendFeatureMessageReply(messageContext, FeatureMessage(m_feature.uid(), FeatureCommand::Reply)
														   .addArgument(Argument::Data, data));
		return true;
	}

	const auto id = message.argument(Argument::RequestId).toUuid();
	m_contexts.insert(id, messageContext);
	m_order.append(id);
	while (m_order.size() > 100)
	{
		m_contexts.remove(m_order.takeFirst());
	}

	server.featureWorkerManager().sendMessageToUnmanagedSessionWorker(message);

	return true;
}



bool FileBrowserPlugin::handleFeatureMessageFromWorker(VeyonServerInterface& server, const FeatureMessage& message)
{
	if (message.featureUid() != m_feature.uid())
	{
		return false;
	}

	const auto id = message.argument(Argument::RequestId).toUuid();
	if (m_contexts.contains(id) == false)
	{
		return true;
	}
	m_order.removeOne(id);
	return server.sendFeatureMessageReply(m_contexts.take(id), message);
}



bool FileBrowserPlugin::handleFeatureMessage(VeyonWorkerInterface& worker, const FeatureMessage& message)
{
	if (message.featureUid() != m_feature.uid() || message.command<FeatureCommand>() != FeatureCommand::Request)
	{
		return false;
	}

	const auto answer = FileOps::handle(FileOps::unpack(message.argument(Argument::Data).toByteArray(),
														message.argument(Argument::Chunk).toByteArray()));
	QByteArray data;
	QByteArray chunk;
	FileOps::pack(answer, data, chunk);
	worker.sendFeatureMessageReply(FeatureMessage(m_feature.uid(), FeatureCommand::Reply)
									   .addArgument(Argument::RequestId, message.argument(Argument::RequestId))
									   .addArgument(Argument::Data, data)
									   .addArgument(Argument::Chunk, chunk));

	return true;
}
