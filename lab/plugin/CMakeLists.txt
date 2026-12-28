# Собирает только наш плагин против официального Veyon: -DVEYON_DIR=<папка с veyon-core.dll>
cmake_minimum_required(VERSION 3.16)
project(veyon-lab CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 6.10 REQUIRED COMPONENTS Widgets Network)

# только заголовки: их включает FeatureWorkerManager.h из Veyon
if(NOT EXISTS ${QCA_INCLUDE_DIR}/QtCrypto)
	message(FATAL_ERROR "Укажите -DQCA_INCLUDE_DIR=<qca>/include/QtCrypto (см. lab/README.md)")
endif()

# версия должна совпадать с тегом исходников и установленным Veyon, иначе он не загрузит плагин
set(VERSION_MAJOR 4)
set(VERSION_MINOR 11)
set(VERSION_PATCH 6)
set(VERSION_STRING "${VERSION_MAJOR}.${VERSION_MINOR}.${VERSION_PATCH}")
set(VEYON_PLUGIN_BUILD_VERSION ${VERSION_STRING})
set(VEYON_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/../..)

configure_file(${VEYON_SOURCE}/core/src/veyonconfig.h.in veyonconfig.h)
configure_file(${VEYON_SOURCE}/cmake/modules/VeyonPluginBuildVersion.cpp.in build-version.cpp @ONLY)

# окно «Запустить экзамен» — в общем виде с остальными командами
set(DIALOG ${VEYON_SOURCE}/master/src)
set(CAST_HOST ${CMAKE_CURRENT_SOURCE_DIR}/../boards/host/src) # захват экрана и кодер H.264 caspian-host
add_library(lab MODULE LabPlugin.cpp LabPlugin.h ScreenCastView.cpp ScreenCastView.h ScreenCastSource.cpp ScreenCastSource.h ${CAST_HOST}/Capture.cpp ${CAST_HOST}/MfEncoders.cpp AndroidDevicesPage.cpp AndroidDevicesPage.h ${VEYON_SOURCE}/master/src/AndroidDevices.h ManagementAccess.cpp ManagementAccess.h TaskWindows.cpp TaskWindows.h ExamGuard.cpp ExamGuard.h BlockDialog.cpp BlockDialog.h LessonBlock.cpp LessonBlock.h
	${DIALOG}/ProgramPicker.cpp ${DIALOG}/ProgramPicker.h Recorder.h lab.qrc ${CMAKE_CURRENT_BINARY_DIR}/build-version.cpp
	${DIALOG}/CommandDialog.cpp ${DIALOG}/CommandDialog.h ${DIALOG}/MapTheme.cpp
	# тема Configurator и шрифты для неё
	ConfiguratorTheme.cpp ConfiguratorTheme.h ${VEYON_SOURCE}/master/resources/fonts.qrc
	${VEYON_SOURCE}/lab/brand/brand.qrc)
set_target_properties(lab PROPERTIES PREFIX "")
target_include_directories(lab PRIVATE ${CMAKE_CURRENT_BINARY_DIR} ${DIALOG} ${CAST_HOST} ${VEYON_SOURCE}/core/src ${QCA_INCLUDE_DIR})
target_link_libraries(lab PRIVATE Qt6::Widgets Qt6::Network ${VEYON_DIR}/veyon-core.dll userenv mfplat mfuuid mf wmcodecdspuuid strmiids ole32 uuid d3d11 dxgi gdi32 user32 dwmapi winmm)

# проверка проигрывателя трансляции на ПК без Veyon (caspian-host /pcstream)
add_executable(castview_test castview_test.cpp ScreenCastView.cpp ScreenCastView.h CastAudio.h)
target_link_libraries(castview_test PRIVATE Qt6::Widgets Qt6::Network mfplat mfuuid wmcodecdspuuid strmiids ole32 winmm)
# источник «Показать экран ученика» без Veyon: castsource_test <адрес> <порт> <ключ источника> [секунд]
add_executable(castsource_test castsource_test.cpp ScreenCastSource.cpp ScreenCastSource.h ${CAST_HOST}/Capture.cpp ${CAST_HOST}/MfEncoders.cpp)
target_include_directories(castsource_test PRIVATE ${CAST_HOST})
target_link_libraries(castsource_test PRIVATE Qt6::Network mfplat mfuuid mf wmcodecdspuuid strmiids ole32 uuid d3d11 dxgi gdi32 user32 dwmapi)

# «Панель управления»: тот же DLL на ПК преподавателя и учеников
set(PANEL ${VEYON_SOURCE}/plugins/remotesettings)
add_library(remotesettings MODULE ${PANEL}/RemoteSettingsPlugin.cpp ${PANEL}/RemoteSettingsPlugin.h
	${PANEL}/RemoteSettingsManager.cpp ${PANEL}/RemoteSettingsManager.h
	${PANEL}/RemoteSettingsDialog.cpp ${PANEL}/RemoteSettingsDialog.h ${PANEL}/remotesettings.qrc
	${PANEL}/CleanupDialog.cpp ${PANEL}/CleanupDialog.h ${PANEL}/ShareHost.cpp ${PANEL}/ShareHost.h ${PANEL}/PowerSchemes.h ${DIALOG}/CommandDialog.cpp ${DIALOG}/CommandDialog.h
	${CMAKE_CURRENT_BINARY_DIR}/build-version.cpp ${DIALOG}/MapTheme.cpp ${DIALOG}/AdminCredential.cpp)
set_target_properties(remotesettings PROPERTIES PREFIX "")
target_include_directories(remotesettings PRIVATE ${CMAKE_CURRENT_BINARY_DIR} ${PANEL} ${DIALOG} ${VEYON_SOURCE}/core/src ${QCA_INCLUDE_DIR})
target_link_libraries(remotesettings PRIVATE Qt6::Widgets Qt6::Network ${VEYON_DIR}/veyon-core.dll crypt32 powrprof)

# «Файлы ПК»: тот же DLL на ПК преподавателя и учеников
set(BROWSER ${VEYON_SOURCE}/plugins/filebrowser)
add_library(filebrowser MODULE ${BROWSER}/FileBrowserPlugin.cpp ${BROWSER}/FileBrowserPlugin.h
	${BROWSER}/FileBrowserDialog.cpp ${BROWSER}/FileBrowserDialog.h ${BROWSER}/FileOps.cpp ${BROWSER}/FileOps.h
	${CMAKE_CURRENT_BINARY_DIR}/build-version.cpp ${DIALOG}/MapTheme.cpp)
set_target_properties(filebrowser PROPERTIES PREFIX "")
target_include_directories(filebrowser PRIVATE ${CMAKE_CURRENT_BINARY_DIR} ${BROWSER} ${DIALOG} ${VEYON_SOURCE}/core/src ${QCA_INCLUDE_DIR})
target_link_libraries(filebrowser PRIVATE Qt6::Widgets Qt6::Network ${VEYON_DIR}/veyon-core.dll)

add_executable(selftest selftest.cpp ExamGuard.cpp ExamGuard.h LessonBlock.cpp LessonBlock.h Recorder.h)
target_link_libraries(selftest PRIVATE Qt6::Widgets userenv)
