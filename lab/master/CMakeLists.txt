# Собирает veyon-master из master/src и плагины с новыми окнами против официального Veyon.
# -DVEYON_DIR=<папка с veyon-core.dll> -DQCA_INCLUDE_DIR=<qca>/include/QtCrypto
cmake_minimum_required(VERSION 3.16)
project(veyon-lab-master CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 6.10 REQUIRED COMPONENTS Concurrent Network Widgets)

set(VERSION_MAJOR 4)
set(VERSION_MINOR 11)
set(VERSION_PATCH 6)
set(VERSION_STRING "${VERSION_MAJOR}.${VERSION_MINOR}.${VERSION_PATCH}")
set(VEYON_PLUGIN_DIR plugins)
set(VEYON_TRANSLATIONS_DIR translations)
set(SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/../..)

configure_file(${SOURCE}/core/src/veyonconfig.h.in veyonconfig.h)

file(GLOB MASTER_SOURCES ${SOURCE}/master/src/*.cpp ${SOURCE}/master/src/*.h)
list(FILTER MASTER_SOURCES EXCLUDE REGEX "/main\\.cpp$")

# всё, кроме main(), в библиотеке: её же использует проверочная программа
add_library(master-ui STATIC ${MASTER_SOURCES} ${SOURCE}/master/resources/master.qrc
	${SOURCE}/master/resources/fonts.qrc ${SOURCE}/lab/brand/brand.qrc)
target_include_directories(master-ui PUBLIC ${CMAKE_CURRENT_BINARY_DIR} ${SOURCE}/master/src ${SOURCE}/core/src ${QCA_INCLUDE_DIR})
target_link_libraries(master-ui PUBLIC Qt6::Concurrent Qt6::Network Qt6::Widgets ${VEYON_DIR}/veyon-core.dll crypt32)

# windres не читает пути с кириллицей, поэтому значок копируется рядом
file(COPY ${SOURCE}/lab/brand/logo.ico DESTINATION ${CMAKE_CURRENT_BINARY_DIR})
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/icon.rc "IDI_ICON1 ICON \"logo.ico\"\n")
add_executable(veyon-master WIN32 ${SOURCE}/master/src/main.cpp ${CMAKE_CURRENT_BINARY_DIR}/icon.rc)
target_link_libraries(veyon-master PRIVATE -Wl,--whole-archive master-ui -Wl,--no-whole-archive)

# окно удалённого просмотра живёт в плагине
set(VEYON_PLUGIN_BUILD_VERSION ${VERSION_STRING})
configure_file(${SOURCE}/cmake/modules/VeyonPluginBuildVersion.cpp.in build-version.cpp @ONLY)
set(REMOTEACCESS ${SOURCE}/plugins/remoteaccess)
add_library(remoteaccess MODULE
	${REMOTEACCESS}/RemoteAccessFeaturePlugin.h ${REMOTEACCESS}/RemoteAccessFeaturePlugin.cpp
	${REMOTEACCESS}/RemoteAccessWidget.h ${REMOTEACCESS}/RemoteAccessWidget.cpp
	${REMOTEACCESS}/remoteaccess.qrc ${SOURCE}/master/src/MapTheme.cpp ${SOURCE}/master/src/AdminCredential.cpp
	${CMAKE_CURRENT_BINARY_DIR}/build-version.cpp)
set_target_properties(remoteaccess PROPERTIES PREFIX "")
target_include_directories(remoteaccess PRIVATE ${CMAKE_CURRENT_BINARY_DIR} ${SOURCE}/master/src ${SOURCE}/core/src ${QCA_INCLUDE_DIR})
target_link_libraries(remoteaccess PRIVATE Qt6::Network Qt6::Widgets ${VEYON_DIR}/veyon-core.dll crypt32)

# плагины с окнами команд: те же исходники, что в их CMakeLists.txt, плюс общий вид окна
set(DIALOG ${SOURCE}/master/src/CommandDialog.cpp ${SOURCE}/master/src/CommandDialog.h ${SOURCE}/master/src/MapTheme.cpp)
foreach(PLUGIN desktopservices textmessage filetransfer powercontrol usersessioncontrol screenlock demo)
	file(GLOB PLUGIN_SOURCES ${SOURCE}/plugins/${PLUGIN}/*.cpp ${SOURCE}/plugins/${PLUGIN}/*.h
		${SOURCE}/plugins/${PLUGIN}/*.qrc)
	add_library(${PLUGIN} MODULE ${PLUGIN_SOURCES} ${CMAKE_CURRENT_BINARY_DIR}/build-version.cpp)
	if(PLUGIN STREQUAL "screenlock" OR PLUGIN STREQUAL "demo")
		# штатные блокировка экрана и «Демонстрация» без поиска имён на главном потоке (master/src/OwnComputers.h)
	elseif(PLUGIN MATCHES "^(powercontrol|usersessioncontrol)$")
		target_sources(${PLUGIN} PRIVATE ${SOURCE}/master/src/MapTheme.cpp)
	else()
		target_sources(${PLUGIN} PRIVATE ${DIALOG})
	endif()
	# «Демонстрация» читает кадры по протоколу VNC
	if(PLUGIN STREQUAL "demo")
		# выбор, что показывать (экран или окно) перед «Показать мой экран»
		target_sources(demo PRIVATE ${SOURCE}/master/src/CastSourcePicker.cpp ${SOURCE}/master/src/CastSourcePicker.h ${SOURCE}/master/src/MapTheme.cpp)
		# rfbproto.h нужен только для описаний типов: настройки сборки LibVNCServer достаточно минимальных
		file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/rfbstub/rfb)
		file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/rfbstub/rfb/rfbconfig.h
			"#define LIBVNCSERVER_HAVE_WIN32THREADS 1\n#define LIBVNCSERVER_HAVE_LIBZ 1\n#define LIBVNCSERVER_VERSION \"0\"\n")
		target_include_directories(demo PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/rfbstub ${SOURCE}/3rdparty/libvncserver/include ${SOURCE}/3rdparty/libvncserver/common)
	endif()
	# список программ компьютеров в окне «Запустить приложение»
	if(PLUGIN STREQUAL "desktopservices")
		target_sources(${PLUGIN} PRIVATE ${SOURCE}/master/src/ProgramPicker.cpp ${SOURCE}/master/src/ProgramPicker.h)
	endif()
	set_target_properties(${PLUGIN} PROPERTIES PREFIX "")
	target_include_directories(${PLUGIN} PRIVATE ${CMAKE_CURRENT_BINARY_DIR} ${SOURCE}/plugins/${PLUGIN}
		${SOURCE}/master/src ${SOURCE}/core/src ${QCA_INCLUDE_DIR})
	target_link_libraries(${PLUGIN} PRIVATE Qt6::Concurrent Qt6::Network Qt6::Widgets ${VEYON_DIR}/veyon-core.dll)
endforeach()
# окно входа пользователя хранит пароль в QCA::SecureArray
target_link_libraries(usersessioncontrol PRIVATE ${VEYON_DIR}/libqca-qt6.dll)
target_link_libraries(demo PRIVATE ${VEYON_DIR}/libqca-qt6.dll)
# штатная сборка Veyon подключает эти заголовки общим precompiled header
target_precompile_headers(filetransfer PRIVATE <QApplication> <QUuid>)

# окно «Файлы ПК» и операции с файлами — прямо из исходников плагина (mapcheck files)
set(BROWSER ${SOURCE}/plugins/filebrowser)
add_executable(mapcheck mapcheck.cpp ${BROWSER}/FileBrowserDialog.cpp ${BROWSER}/FileBrowserDialog.h
	${BROWSER}/FileOps.cpp ${BROWSER}/FileOps.h
	# вкладка Configurator «Android-устройства» из lab.dll (mapcheck androidpage)
	${SOURCE}/lab/plugin/AndroidDevicesPage.cpp ${SOURCE}/lab/plugin/AndroidDevicesPage.h)
target_include_directories(mapcheck PRIVATE ${BROWSER} ${SOURCE}/lab/plugin)
target_link_libraries(mapcheck PRIVATE -Wl,--whole-archive master-ui -Wl,--no-whole-archive)
