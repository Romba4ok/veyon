// SPDX-FileCopyrightText: 2025-2026 Tobias Junghans <tobydox@veyon.io>
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <optional>

#include <QElapsedTimer>
#include <QSet>
#include <QTimer>

#include "CollectOptions.h"
#include "ComputerControlInterface.h"
#include "FileCollection.h"

class FileTransferConfiguration;
class FileTransferPlugin;

// clazy:excludeall=ctor-missing-parent-argument
class FileCollectController : public QObject
{
	Q_OBJECT
public:
	enum class CollectingMode {
		CollectFilesFromSourceDirectory,
		PromptUserForFolder,
		PromptUserForFiles
	};
	Q_ENUM(CollectingMode)

	enum class CollectionDirectory {
		DestinationDirectory,
		DateTimeSubdirectory,
		PromptUserForName
	};
	Q_ENUM(CollectionDirectory)

	enum class CollectedFilesGroupingMode {
		None,
		PrefixFilenames,
		CreateSubdirectories
	};
	Q_ENUM(CollectedFilesGroupingMode)

	enum class CollectedFilesGroupingAttribute {
		None,
		UserLoginName,
		FullNameOfUser,
		FirstPartOfUserName,
		LastPartOfUserName,
		DeviceName,
	};
	Q_ENUM(CollectedFilesGroupingAttribute)

	enum class SubfolderHandling {
		Default,
		NonRecursive,
		Recursive,
	};
	Q_ENUM(SubfolderHandling)

	explicit FileCollectController(FileTransferPlugin* plugin);
	~FileCollectController() override;

	const FileTransferConfiguration& configuration() const;

	CollectionDirectory collectionDirectory() const
	{
		return m_collectionDirectory;
	}

	void setInterfaces(const ComputerControlInterfaceList& computerControlInterfaces);
	void setCollectionName(const QString& collectionName);

	void setCollectSourceDirectory(const QString& sourceDir);
	void setFilePattern(const QString& pattern);
	void setSubfolderHandling(SubfolderHandling subfolderHandling);
	void setDestinationDirectory(const QString& destDir);
	// параметры из окна сбора; без них (запуск через WebAPI) действуют настройки Veyon, как раньше
	void setOptions(const CollectOptions& options);

	// сколько данных пришло за этот запуск, вместе с незавершёнными файлами
	qint64 transferredBytes() const
	{
		return m_transferredBytes;
	}

	QString collectSourceDirectory() const { return m_collectSourceDirectory; }
	QString filePattern() const { return m_filePattern; }

	QString destinationDirectory() const
	{
		return m_destinationDirectory;
	}

	QString outputDirectory() const;

	QString outputFilePath(ComputerControlInterface::Pointer computerControlInterface,
						   const QString& fileName) const;

	// maps characters not allowed in file names to "_"
	static QString safeGroupingValue(QString value);

	void start();
	void stop();

	bool isRunning() const
	{
		return m_running;
	}

	int overallProgress() const;

	void initCollection(ComputerControlInterface::Pointer computerControlInterface,
						FileCollection::Id collectionId, const QStringList& files);
	void finishFileCollection(ComputerControlInterface::Pointer computerControlInterface,
							  FileCollection::Id collectionId);

	void startFileTransfer(ComputerControlInterface::Pointer computerControlInterface,
						   FileCollection::Id collectionId, FileCollection::TransferId transferId,
						   const QString& fileName, qint64 fileSize);
	void continueFileTransfer(ComputerControlInterface::Pointer computerControlInterface,
							  FileCollection::Id collectionId, FileCollection::TransferId transferId,
							  const QByteArray& dataChunk);
	void retryFileTransfer(ComputerControlInterface::Pointer computerControlInterface,
						   FileCollection::Id collectionId);
	void skipToNextFileTransfer(ComputerControlInterface::Pointer computerControlInterface,
								FileCollection::Id collectionId);
	void finishFileTransfer(ComputerControlInterface::Pointer computerControlInterface,
							FileCollection::Id collectionId, FileCollection::TransferId transferId);

	const auto& collections() const
	{
		return m_collections;
	}

Q_SIGNALS:
	void collectionsAboutToChange();
	void collectionsChanged();
	void collectionAboutToInitialize(const FileCollection::Id& fileCollection, int fileCount);
	void collectionInitialized(const FileCollection::Id& fileCollection);
	void collectionChanged(const FileCollection::Id& fileCollection);
	void overallProgressChanged();
	void started();
	void finished();

private:
	// returns the collection if it exists and is neither finished nor cancelled, otherwise nullptr
	FileCollection* activeCollection(const ComputerControlInterface::Pointer& computerControlInterface,
									 FileCollection::Id collectionId);
	void initiateNextFileTransfer(ComputerControlInterface::Pointer computerControlInterface,
								  FileCollection& collection);
	// records the current file as not collected and continues with the next one
	void skipFailedFile(ComputerControlInterface::Pointer computerControlInterface,
						FileCollection& collection, const QString& reason);

	void skipFile(ComputerControlInterface::Pointer computerControlInterface, FileCollection& collection);
	// обрыв связи и молчащие ПК: сам протокол об этом не сообщает
	void checkComputers();
	void stopIfAllEnded();
	// ядро Veyon отправляет очередной запрос на ПК, только когда от него что-то пришло (кадр раз в секунды),
	// поэтому на время сбора соединение опрашивается без пауз; false возвращает обычный режим
	static void setHurried(const ComputerControlInterface::Pointer& computer, bool on);

	FileTransferPlugin* m_plugin = nullptr;

	std::optional<CollectOptions> m_options;
	// что уже получено с каждого ПК: повторный запуск не копирует это ещё раз
	QMap<QUuid, QSet<QString>> m_received;
	// куда уже пишет этот сбор: такой файл не «прежний», и чужую работу нельзя ни затереть, ни отсеять
	QSet<QString> m_written;
	// папка каждого ПК не меняется при повторном запуске
	QMap<QUuid, QString> m_folders;
	qint64 m_transferredBytes = 0;
	QTimer m_watchdog;
	QElapsedTimer m_runTime;

	QMap<ComputerControlInterface::Pointer, FileCollection> m_collections{};

	QString m_destinationDirectory;
	QString m_collectionName;
	CollectionDirectory m_collectionDirectory;
	CollectedFilesGroupingMode m_collectedFilesGroupingMode;
	std::array<CollectedFilesGroupingAttribute, 3> m_collectedFilesGroupingAttributes;

	QString m_collectSourceDirectory;
	QString m_filePattern;
	SubfolderHandling m_subfolderHandling = SubfolderHandling::Default;

	bool m_running = false;
};
