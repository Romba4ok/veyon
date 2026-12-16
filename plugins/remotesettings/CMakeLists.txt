include(BuildVeyonPlugin)

build_veyon_plugin(remotesettings
	NAME RemoteSettings
	SOURCES
	RemoteSettingsPlugin.cpp
	RemoteSettingsPlugin.h
	RemoteSettingsManager.cpp
	RemoteSettingsManager.h
	RemoteSettingsDialog.cpp
	RemoteSettingsDialog.h
	CleanupDialog.cpp
	CleanupDialog.h
	ShareHost.cpp
	ShareHost.h
	remotesettings.qrc
	# общий вид окон команд
	${CMAKE_SOURCE_DIR}/master/src/CommandDialog.cpp
	${CMAKE_SOURCE_DIR}/master/src/CommandDialog.h
	# общий вид окон
	${CMAKE_SOURCE_DIR}/master/src/MapTheme.cpp
	${CMAKE_SOURCE_DIR}/master/src/AdminCredential.cpp
	)

target_include_directories(remotesettings PRIVATE ${CMAKE_SOURCE_DIR}/master/src)
if(WIN32)
	target_link_libraries(remotesettings PRIVATE crypt32 shell32)
endif()
