include(BuildVeyonPlugin)

build_veyon_plugin(screenlock
	NAME ScreenLock
	SOURCES
	ScreenLockFeaturePlugin.cpp ScreenLockFeaturePlugin.h screenlock.qrc)

# OwnComputers.h лежит рядом с Master (штатный removeLocalHostInterfaces заменён там без поиска имён в сети)
target_include_directories(screenlock PRIVATE ${CMAKE_SOURCE_DIR}/master/src)
