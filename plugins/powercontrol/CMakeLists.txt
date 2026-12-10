include(BuildVeyonPlugin)

build_veyon_plugin(powercontrol
	NAME PowerControl
	SOURCES
	PowerControlFeaturePlugin.cpp
	PowerControlFeaturePlugin.h
	PowerDownTimeInputDialog.cpp
	PowerDownTimeInputDialog.h
	PowerDownTimeInputDialog.ui
	${CMAKE_SOURCE_DIR}/master/src/MapTheme.cpp
	powercontrol.qrc
	)
target_include_directories(powercontrol PRIVATE ${CMAKE_SOURCE_DIR}/master/src)
