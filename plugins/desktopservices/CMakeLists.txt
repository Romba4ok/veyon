include(BuildVeyonPlugin)

build_veyon_plugin(desktopservices
	NAME DesktopServices
	SOURCES
	DesktopServiceObject.cpp
	DesktopServicesConfigurationPage.cpp
	DesktopServicesConfigurationPage.ui
	DesktopServicesFeaturePlugin.cpp
	ServiceDialog.cpp
	ServiceDialog.h
	# общий вид окон команд
	${CMAKE_SOURCE_DIR}/master/src/CommandDialog.cpp
	${CMAKE_SOURCE_DIR}/master/src/CommandDialog.h
	${CMAKE_SOURCE_DIR}/master/src/ProgramPicker.cpp
	${CMAKE_SOURCE_DIR}/master/src/ProgramPicker.h
	${CMAKE_SOURCE_DIR}/master/src/MapTheme.cpp
	DesktopServiceObject.h
	DesktopServicesConfiguration.h
	DesktopServicesConfigurationPage.h
	DesktopServicesFeaturePlugin.h
	desktopservices.qrc
	)

target_include_directories(desktopservices PRIVATE ${CMAKE_SOURCE_DIR}/master/src)
