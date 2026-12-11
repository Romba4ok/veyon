include(BuildVeyonPlugin)

build_veyon_plugin(remoteaccess
	NAME RemoteAccess
	SOURCES
	RemoteAccessFeaturePlugin.h
	RemoteAccessFeaturePlugin.cpp
	RemoteAccessWidget.h
	RemoteAccessWidget.cpp
	# значки и стили общие с новыми экранами Master
	${CMAKE_SOURCE_DIR}/master/src/MapTheme.cpp
	${CMAKE_SOURCE_DIR}/master/src/AdminCredential.cpp
	remoteaccess.qrc)

target_include_directories(remoteaccess PRIVATE ${CMAKE_SOURCE_DIR}/master/src)
if(WIN32)
	target_link_libraries(remoteaccess PRIVATE crypt32)
endif()
