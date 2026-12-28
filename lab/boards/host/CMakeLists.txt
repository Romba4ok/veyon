cmake_minimum_required(VERSION 3.21)
project(caspian-host LANGUAGES CXX)
# Сервер показа экрана на интерактивные доски (замена lab/boards/pc/*.py). Протокол — ../docs/PROTOCOL.md.
# Сборка отдельно от Veyon: см. README.md. Этап 1 — криптография и проверка запросов (HostCrypto).
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 REQUIRED COMPONENTS Core Network)

add_library(mfenc STATIC src/MfEncoders.cpp src/MfEncoders.h src/TsMux.cpp src/TsMux.h src/Capture.cpp src/Capture.h src/AudioCapture.cpp src/AudioCapture.h src/Stream.cpp src/Stream.h)
target_include_directories(mfenc PUBLIC src)
target_link_libraries(mfenc PUBLIC Qt6::Core avrt gdi32 user32 dwmapi d3d11 dxgi mfplat mfuuid mf wmcodecdspuuid strmiids ole32 uuid)

add_library(hostcore STATIC src/HostCrypto.cpp src/HostCrypto.h src/HostCore.cpp src/HostCore.h src/InputCtl.cpp src/InputCtl.h src/AdoptKey.cpp src/AdoptKey.h)
target_include_directories(hostcore PUBLIC src)
target_link_libraries(hostcore PUBLIC Qt6::Core Qt6::Network ncrypt)

add_executable(adopt_test tests/adopt_test.cpp)
target_link_libraries(adopt_test PRIVATE hostcore)

enable_testing()
add_executable(crypto_test tests/crypto_test.cpp)
target_link_libraries(crypto_test PRIVATE hostcore)
target_compile_definitions(crypto_test PRIVATE VECTORS_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../docs/protocol-vectors.json")
add_test(NAME crypto COMMAND crypto_test)

add_executable(ctl_test tests/ctl_test.cpp)
target_link_libraries(ctl_test PRIVATE hostcore)
add_test(NAME ctl COMMAND ctl_test)

add_executable(mux_test tests/mux_test.cpp)
target_link_libraries(mux_test PRIVATE mfenc)

add_executable(caspian-host src/main.cpp src/HostServer.cpp src/HostServer.h src/HttpServer.cpp src/HttpServer.h src/Caster.cpp src/Caster.h)
set_target_properties(caspian-host PROPERTIES WIN32_EXECUTABLE TRUE) # без окна консоли
target_link_libraries(caspian-host PRIVATE hostcore mfenc Qt6::Network ws2_32 wtsapi32 iphlpapi)

add_executable(hw_probe tests/hw_probe.cpp)
target_link_libraries(hw_probe PRIVATE mfplat mfuuid mf ole32 uuid)
