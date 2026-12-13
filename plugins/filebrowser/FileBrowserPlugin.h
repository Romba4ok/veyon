// SPDX-License-Identifier: GPL-2.0-or-later
// «Файлы ПК»: на ПК преподавателя — окно с папками ученика; служба на ученическом ПК передаёт запрос
// рабочему процессу вошедшего пользователя, и файлы читаются и пишутся с его правами.

#pragma once

#include <QHash>
#include <QPointer>
#include <QUuid>

#include "FeatureProviderInterface.h"
#include "MessageContext.h"

class FileBrowserDialog;

class FileBrowserPlugin : public QObject, FeatureProviderInterface, PluginInterface
{
	Q_OBJECT
	Q_PLUGIN_METADATA(IID "io.veyon.Veyon.Plugins.FileBrowser")
	Q_INTERFACES(PluginInterface FeatureProviderInterface)
public:
	enum class FeatureCommand {
		Request,
		Reply,
	};
	Q_ENUM(FeatureCommand)

	enum class Argument {
		RequestId,
		Data,
		Chunk,
	};
	Q_ENUM(Argument)

	explicit FileBrowserPlugin(QObject* parent = nullptr);

	Plugin::Uid uid() const override
	{
		return Plugin::Uid{QStringLiteral("b2d4f6a8-31c7-4e95-8a0b-6f1c9d2e7a43")};
	}

	QVersionNumber version() const override
	{
		return QVersionNumber(1, 0);
	}

	QString name() const override
	{
		return QStringLiteral("FileBrowser");
	}

	QString description() const override
	{
		return QStringLiteral("Файлы ПК: смотреть папки ученика, отправлять и забирать файлы");
	}

	QString vendor() const override
	{
		return QStringLiteral("Local");
	}

	QString copyright() const override
	{
		return QStringLiteral("Local");
	}

	const FeatureList& featureList() const override
	{
		return m_features;
	}

	// содержимое и имена файлов в журнал не пишутся
	QStringList sensitiveArguments(Feature::Uid featureUid) const override;

	bool controlFeature(Feature::Uid, Operation, const QVariantMap&, const ComputerControlInterfaceList&) override
	{
		return false;
	}

	bool startFeature(VeyonMasterInterface& master, const Feature& feature,
					  const ComputerControlInterfaceList& computerControlInterfaces) override;

	using FeatureProviderInterface::handleFeatureMessage;

	bool handleFeatureMessage(ComputerControlInterface::Pointer computerControlInterface,
							  const FeatureMessage& message) override;

	bool handleFeatureMessage(VeyonServerInterface& server, const MessageContext& messageContext,
							  const FeatureMessage& message) override;

	bool handleFeatureMessageFromWorker(VeyonServerInterface& server, const FeatureMessage& message) override;

	bool handleFeatureMessage(VeyonWorkerInterface& worker, const FeatureMessage& message) override;

private:
	const Feature m_feature;
	const FeatureList m_features;

	// преподаватель: по окну на компьютер
	QHash<const ComputerControlInterface*, QPointer<FileBrowserDialog>> m_dialogs;

	// служба на ученическом ПК: кому отдать ответ рабочего процесса
	QHash<QUuid, MessageContext> m_contexts;
	QList<QUuid> m_order;
};
