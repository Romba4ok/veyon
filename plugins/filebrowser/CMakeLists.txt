include(BuildVeyonPlugin)

build_veyon_plugin(filebrowser
	NAME FileBrowser
	SOURCES
	FileBrowserPlugin.cpp
	FileBrowserPlugin.h
	FileBrowserDialog.cpp
	FileBrowserDialog.h
	FileOps.cpp
	FileOps.h
	# общий вид окон
	${CMAKE_SOURCE_DIR}/master/src/MapTheme.cpp
	)

target_include_directories(filebrowser PRIVATE ${CMAKE_SOURCE_DIR}/master/src)
