include(BuildVeyonPlugin)

build_veyon_plugin(filetransfer
	NAME FileTransfer
	SOURCES
	FileTransferPlugin.cpp
	FileTransferPlugin.h
	CollectOptions.h
	FileCollection.h
	FileCollectController.h
	FileCollectController.cpp
	FileCollectDialog.h
	FileCollectDialog.cpp
	FileCollectProgressDialog.h
	FileCollectProgressDialog.cpp
	FileCollectWorker.h
	FileCollectWorker.cpp
	FileTransferConfiguration.h
	FileTransferConfigurationPage.cpp
	FileTransferConfigurationPage.h
	FileTransferConfigurationPage.ui
	FileTransferController.cpp
	FileTransferController.h
	FileTransferDialog.cpp
	FileTransferDialog.h
	FileTransferUserConfiguration.h
	FileReadThread.cpp
	FileReadThread.h
	filetransfer.qrc
	# общий вид окон команд
	${CMAKE_SOURCE_DIR}/master/src/CommandDialog.cpp
	${CMAKE_SOURCE_DIR}/master/src/CommandDialog.h
	${CMAKE_SOURCE_DIR}/master/src/MapTheme.cpp
	)

target_include_directories(filetransfer PRIVATE ${CMAKE_SOURCE_DIR}/master/src)
