// SPDX-License-Identifier: GPL-2.0-or-later
// «Панель управления»: настройки Windows на выбранных компьютерах. На ПК преподавателя — окно,
// на ученическом ПК — запуск вшитого сценария agent.ps1 с правами службы Veyon.

#pragma once

#include <QPointer>
#include <QProcess>
#include <QQueue>
#include <QUuid>

#include "FeatureProviderInterface.h"
#include "MessageContext.h"

class QTimer;
class RemoteSettingsDialog;
class RemoteSettingsManager;

class RemoteSettingsPlugin : public QObject, FeatureProviderInterface, PluginInterface
{
	Q_OBJECT
	Q_PLUGIN_METADATA(IID "io.veyon.Veyon.Plugins.RemoteSettings")
	Q_INTERFACES(PluginInterface FeatureProviderInterface)
public:
	enum class FeatureCommand {
		Request,
		Reply,
	};

	enum class Argument {
		RequestId,
		Version,
		Data,
	};

	// версия обмена: старый компонент отвечает ошибкой, а не выполняет непонятое
	static constexpr int ProtocolVersion = 1;

	explicit RemoteSettingsPlugin(QObject* parent = nullptr);

	Plugin::Uid uid() const override
	{
		return Plugin::Uid{QStringLiteral("3e9a5c1d-8b72-4f06-a1d4-6c2b9e7f4a52")};
	}

	QVersionNumber version() const override
	{
		return QVersionNumber(1, 0);
	}

	QString name() const override
	{
		return QStringLiteral("RemoteSettings");
	}

	QString description() const override
	{
		return QStringLiteral("Панель управления: настройки Windows на выбранных компьютерах");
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

private:
	struct Task {
		MessageContext context;
		QUuid id;
		QByteArray request;
	};

	void runNext();
	void finish(const QByteArray& answer);

	const Feature m_feature;
	// «Навести порядок»: своя кнопка на панели команд, работает тем же сценарием
	const Feature m_cleanup;
	const FeatureList m_features;

	// преподаватель
	RemoteSettingsManager* m_manager = nullptr;
	QPointer<RemoteSettingsDialog> m_dialog;

	// ученический ПК: по одному сценарию за раз — иначе они мешают друг другу в реестре
	VeyonServerInterface* m_server = nullptr;
	QQueue<Task> m_tasks;
	QList<QUuid> m_seen;
	QProcess* m_process = nullptr;
	QTimer* m_deadline = nullptr;
};
