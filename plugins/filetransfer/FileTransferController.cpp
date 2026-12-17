// SPDX-FileCopyrightText: 2018-2026 Tobias Junghans <tobydox@veyon.io>
// SPDX-License-Identifier: GPL-2.0-or-later

#include <QFileInfo>

#include "FileReadThread.h"
#include "FileTransferController.h"
#include "FileTransferPlugin.h"


namespace
{
// GroupSize компьютеров списка, начиная с места first
ComputerControlInterfaceList groupOf(const ComputerControlInterfaceList& all, int first, int size)
{
	ComputerControlInterfaceList group;
	for (int i = first; i < all.size() && i < first + size; ++i)
	{
		group.append(all.at(i));
	}
	return group;
}
}



FileTransferController::FileTransferController(FileTransferPlugin* plugin) :
	QObject(plugin),
	m_plugin(plugin),
	m_currentFileIndex(-1),
	m_currentTransferId(),
	m_files(),
	m_flags(Transfer),
	m_interfaces(),
	m_fileReadThread(nullptr),
	m_fileState(FileStateFinished),
	m_processTimer(this),
	m_destinationDirectory()
{
	m_processTimer.setInterval(ProcessInterval);
	connect(&m_processTimer, &QTimer::timeout, this, &FileTransferController::process);
}



FileTransferController::~FileTransferController()
{
	if (m_fileReadThread)
	{
		delete m_fileReadThread;
	}
}



void FileTransferController::setFiles(const QStringList& files)
{
	m_files = files;
	m_currentFileIndex = 0;
	Q_EMIT filesChanged();
}



void FileTransferController::setInterfaces(const ComputerControlInterfaceList& interfaces)
{
	m_interfaces = interfaces;
}



void FileTransferController::setFlags(Flags flags)
{
	m_flags = flags;
}



void FileTransferController::setDestinationDirectory(const QString& destDir)
{
	m_destinationDirectory = destDir;
}



void FileTransferController::start()
{
	if (isRunning() == false && m_files.isEmpty() == false)
	{
		m_currentFileIndex = 0;
		m_fileState = FileStateOpen;

		// вся раздача целиком больше порога и компьютеров много — идёт группами
		m_all = m_interfaces;
		m_groupIndex = 0;
		m_groupCount = 1;
		qint64 total = 0;
		for (const auto& file : std::as_const(m_files))
		{
			total += QFileInfo(file).size();
		}
		if (total >= QueueFromBytes && m_all.size() > GroupSize)
		{
			m_interfaces = groupOf(m_all, 0, GroupSize);
			m_nextGroup = GroupSize;
			m_groupCount = (m_all.size() + GroupSize - 1) / GroupSize;
			Q_EMIT groupChanged(1, m_groupCount, GroupSize);
		}
		else
		{
			m_nextGroup = int(m_all.size());
		}
		m_processTimer.start();

		Q_EMIT started();
	}
}



void FileTransferController::stop()
{
	if (isRunning())
	{
		m_processTimer.stop();

		if (m_fileReadThread)
		{
			delete m_fileReadThread;
			m_fileReadThread = nullptr;
		}

		m_plugin->sendCancelMessage(m_currentTransferId, m_interfaces);
		// следующие группы не начинались; полный список нужен для повторного запуска
		if (m_all.isEmpty() == false)
		{
			m_interfaces = m_all;
		}
	}

	Q_EMIT finished();
}



const QStringList& FileTransferController::files() const
{
	return m_files;
}



int FileTransferController::currentFileIndex() const
{
	return m_currentFileIndex;
}



bool FileTransferController::isRunning() const
{
	return m_processTimer.isActive();
}



void FileTransferController::process()
{
	switch (m_fileState)
	{
	case FileStateOpen:
		if (openFile())
		{
			m_fileState = FileStateTransferring;
		}
		else
		{
			m_fileState = FileStateFinished;
		}
		break;

	case FileStateTransferring:
		if (transferFile())
		{
			m_fileState = FileStateFinished;
		}
		break;

	case FileStateFinished:
		finishFile();

		if (++m_currentFileIndex >= m_files.count())
		{
			if (m_flags.testFlag(OpenTransferFolder))
			{
				m_plugin->sendOpenTransferFolderMessage(m_interfaces);
			}

			m_plugin->sendStopWorkerMessage(m_interfaces);

			if (m_nextGroup < m_all.size())
			{
				// следующая группа получает те же файлы с начала
				m_interfaces = groupOf(m_all, m_nextGroup, GroupSize);
				m_nextGroup += GroupSize;
				++m_groupIndex;
				m_currentFileIndex = 0;
				m_fileState = FileStateOpen;
				Q_EMIT groupChanged(m_groupIndex + 1, m_groupCount, GroupSize);
			}
			else
			{
				m_processTimer.stop();
				m_interfaces = m_all;
				Q_EMIT finished();
			}
		}
		else
		{
			m_fileState = FileStateOpen;
		}
		break;
	}

	updateProgress();
}



bool FileTransferController::openFile()
{
	if (m_currentFileIndex >= m_files.count())
	{
		return false;
	}

	m_fileReadThread = new FileReadThread(m_files.value(m_currentFileIndex), this);

	if (m_fileReadThread->start() == false)
	{
		delete m_fileReadThread;
		m_fileReadThread = nullptr;
		Q_EMIT errorOccurred(tr("Could not open file %1 for reading. "
								"Please check your permissions. "
								"The file will be skipped, remaining files will still be transferred.")
								 .arg(m_files.value(m_currentFileIndex)));
		return false;
	}

	// start reading initial chunk in background
	m_fileReadThread->readNextChunk(ChunkSize);

	m_currentTransferId = QUuid::createUuid();

	m_plugin->sendStartMessage(m_currentTransferId, QFileInfo(m_files.value(m_currentFileIndex)).fileName(),
							   m_flags.testFlag(OverwriteExistingFiles), m_interfaces,
							   m_destinationDirectory);

	return true;
}



bool FileTransferController::transferFile()
{
	if (m_fileReadThread == nullptr)
	{
		// something went wrong so finish this file
		return true;
	}

	// wait for all clients to catch up and current data chunk to be read completely
	if (allQueuesEmpty() == false || m_fileReadThread->isChunkReady() == false)
	{
		return false;
	}

	m_plugin->sendDataMessage(m_currentTransferId, m_fileReadThread->currentChunk(), m_interfaces);

	m_fileReadThread->readNextChunk(ChunkSize);

	return m_fileReadThread->atEnd();
}



void FileTransferController::finishFile()
{
	if (m_fileReadThread)
	{
		delete m_fileReadThread;
		m_fileReadThread = nullptr;

		m_plugin->sendFinishMessage(m_currentTransferId, QFileInfo(m_files.value(m_currentFileIndex)).fileName(),
									m_flags.testFlag(OpenFilesInApplication), m_interfaces);

		m_currentTransferId = QUuid();
	}
}



void FileTransferController::updateProgress()
{
	// у раздачи по группам каждая группа — своя доля общего хода
	if (m_files.isEmpty() == false && m_fileReadThread)
	{
		Q_EMIT progressChanged((m_groupIndex * 100 + m_currentFileIndex * 100 / m_files.count() +
								m_fileReadThread->progress() / m_files.count()) / m_groupCount);
	}
	else if (m_files.count() > 0 && m_currentFileIndex >= m_files.count() && m_groupIndex + 1 >= m_groupCount)
	{
		Q_EMIT progressChanged(100);
	}
}



bool FileTransferController::allQueuesEmpty()
{
	for (const auto& controlInterface : std::as_const(m_interfaces))
	{
		if (controlInterface->isMessageQueueEmpty() == false)
		{
			return false;
		}
	}

	return true;
}
