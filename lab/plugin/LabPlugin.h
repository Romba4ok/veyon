// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QPointer>

#include "Feature.h"
#include "FeatureProviderInterface.h"

class ExamGuard;
class QDialog;
class Recorder;

class LabPlugin : public QObject, FeatureProviderInterface, PluginInterface
{
	Q_OBJECT
	Q_PLUGIN_METADATA(IID "io.veyon.Veyon.Plugins.Lab")
	Q_INTERFACES(PluginInterface FeatureProviderInterface)
public:
	explicit LabPlugin(QObject* parent = nullptr);
	~LabPlugin() override;

	Plugin::Uid uid() const override
	{
		return Plugin::Uid{QStringLiteral("5b0f3f0e-8a57-4c4e-9d0b-2f6a1f0c7a11")};
	}

	QVersionNumber version() const override
	{
		return QVersionNumber(1, 0);
	}

	QString name() const override
	{
		return QStringLiteral("Lab");
	}

	QString description() const override
	{
		return QStringLiteral("Режим экзамена, запись экранов, обновление Veyon и установка программ");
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

	bool handleFeatureMessage(VeyonServerInterface& server, const MessageContext& messageContext,
							  const FeatureMessage& message) override;

	bool handleFeatureMessage(VeyonWorkerInterface& worker, const FeatureMessage& message) override;

private:
	enum class FeatureCommand {
		StartExam,
		StopExam,
		AllowManagement,
	};

	enum class Argument {
		Url,
		Addresses,
	};

	// просит ученические ПК открыть WinRM для этого компьютера и после паузы запускает next
	void allowManagement(const ComputerControlInterfaceList& computers, const std::function<void()>& next);
	void startExam(VeyonMasterInterface& master, const ComputerControlInterfaceList& computers);
	void stopExam();
	void startRecording(VeyonMasterInterface& master, const ComputerControlInterfaceList& computers);
	void stopRecording();
	void install(VeyonMasterInterface& master, const ComputerControlInterfaceList& computers, bool updateVeyon);
	void console(VeyonMasterInterface& master, const ComputerControlInterfaceList& computers);

	const Feature m_examFeature;
	const Feature m_recordFeature;
	const Feature m_updateFeature;
	const Feature m_installFeature;
	const Feature m_consoleFeature;
	const FeatureList m_features;

	Recorder* m_recorder = nullptr;
	QPointer<QDialog> m_recordingDialog;

	// на ПК преподавателя
	ComputerControlInterfaceList m_examComputers;
	QPointer<QDialog> m_examDialog;
	QString m_examUrl;

	// на ученическом ПК
	ExamGuard* m_guard = nullptr;
	QTimer* m_examTimeout = nullptr;
	QTimer* m_policyTimeout = nullptr;
};
