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
	remotesettings.qrc
	# общий вид окон
	${CMAKE_SOURCE_DIR}/master/src/MapTheme.cpp
	)

target_include_directories(remotesettings PRIVATE ${CMAKE_SOURCE_DIR}/master/src)
