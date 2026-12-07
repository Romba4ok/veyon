include(BuildVeyonPlugin)

build_veyon_plugin(textmessage
	NAME TextMessage
	SOURCES
	TextMessageFeaturePlugin.cpp
	TextMessageDialog.cpp
	TextMessageSanitizer.cpp
	TextMessageFeaturePlugin.h
	TextMessageDialog.h
	TextMessageSanitizer.h
	textmessage.qrc
	# общий вид окон команд
	${CMAKE_SOURCE_DIR}/master/src/CommandDialog.cpp
	${CMAKE_SOURCE_DIR}/master/src/CommandDialog.h
	${CMAKE_SOURCE_DIR}/master/src/MapTheme.cpp
	)

target_include_directories(textmessage PRIVATE ${CMAKE_SOURCE_DIR}/master/src)
