// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "ScreenCastSource.h"

#include <memory>
#include <QPointer>

#include "ConfigurationPagePluginInterface.h"
#include "Feature.h"
#include "FeatureProviderInterface.h"

class BlockDialog;
class ExamGuard;
class LessonBlock;
class QDialog;
class Recorder;

class LabPlugin : public QObject, FeatureProviderInterface, PluginInterface, ConfigurationPagePluginInterface
{
	Q_OBJECT
	Q_PLUGIN_METADATA(IID "io.veyon.Veyon.Plugins.Lab")
	Q_INTERFACES(PluginInterface FeatureProviderInterface ConfigurationPagePluginInterface)
public:
	// вкладка Configurator «Android-устройства» (доски отдельно от ПК): AndroidDevicesPage
	ConfigurationPage* createConfigurationPage() override;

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

	bool handleFeatureMessage(ComputerControlInterface::Pointer computerControlInterface,
							  const FeatureMessage& message) override;
	bool handleFeatureMessage(VeyonServerInterface& server, const MessageContext& messageContext,
							  const FeatureMessage& message) override;

	bool handleFeatureMessage(VeyonWorkerInterface& worker, const FeatureMessage& message) override;

	// список программ компьютеров для окон выбора (их зовёт ProgramPicker из любого плагина)
	Q_INVOKABLE void listPrograms(const ComputerControlInterfaceList& computers);
	// то же, что кнопки окна «Блокировка»; по сети их зовёт проверка mapcheck live
	Q_INVOKABLE void blockLesson(const ComputerControlInterfaceList& computers, const QStringList& sites,
								 const QStringList& programs, int minutes, bool closeBrowsers);
	Q_INVOKABLE void unblockLesson(const ComputerControlInterfaceList& computers);

Q_SIGNALS:
	void programsListed(const QString& host, const QStringList& programs);

private:
	enum class FeatureCommand {
		StartExam,
		StopExam,
		AllowManagement,
		ListPrograms,
		Programs,
		Block,
		Unblock,
		BlockStatus,
	};

	enum class Argument {
		Url,
		Addresses,
		Programs,
		Sites,
		Minutes,
		CloseBrowsers,
		Blocked,
	};

	// просит ученические ПК открыть WinRM для этого компьютера и после паузы запускает next
	void allowManagement(const ComputerControlInterfaceList& computers, const std::function<void()>& next);
	void startExam(VeyonMasterInterface& master, const ComputerControlInterfaceList& computers);
	void stopExam();
	void showBlock(VeyonMasterInterface& master, const ComputerControlInterfaceList& computers);
	// ask=false (запись вместе с экзаменом): без окна выбора, с сохранёнными качеством и папкой
	void startRecording(VeyonMasterInterface& master, const ComputerControlInterfaceList& computers, bool ask = true);
	void stopRecording();
	void install(VeyonMasterInterface& master, const ComputerControlInterfaceList& computers, bool updateVeyon);
	void console(VeyonMasterInterface& master, const ComputerControlInterfaceList& computers);

	const Feature m_examFeature;
	const Feature m_recordFeature;
	const Feature m_updateFeature;
	const Feature m_installFeature;
	const Feature m_consoleFeature;
	const Feature m_blockFeature;
	// «Демонстрация» видеопотоком (ScreenCastProtocol.h): на ученическом ПК - окно ScreenCastView
	const Feature m_castFeature;
	const FeatureList m_features;
	QPointer<QWidget> m_castWindow;
	QString m_castToken;
	void startCast(const FeatureMessage& message);
	void stopCast(bool quit = true);
	// «Показать экран ученика»: этот ПК шлёт свой экран на ПК преподавателя (ScreenCastSource)
	std::unique_ptr<ScreenCastSource> m_source;
	void startSource(const FeatureMessage& message);
	void stopSource(bool quit = true);
	void quitIfIdle();

	Recorder* m_recorder = nullptr;
	ComputerControlInterfaceList m_recorded; // в живом режиме на время записи
	QPointer<QDialog> m_recordingDialog;

	// на ПК преподавателя
	ComputerControlInterfaceList m_examComputers;
	QPointer<QDialog> m_examDialog;
	QStringList m_examSites;
	QStringList m_examPrograms;
	QPointer<BlockDialog> m_blockDialog;
	LessonBlock* m_block = nullptr;

	// на ученическом ПК
	ExamGuard* m_guard = nullptr;
	QTimer* m_examTimeout = nullptr;
	QTimer* m_policyTimeout = nullptr;
};
