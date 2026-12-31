cmake_minimum_required(VERSION 3.16)

project(Relay VERSION 1.0.0 LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

find_package(Qt6 REQUIRED COMPONENTS Widgets Gui Core Network)

set(SRC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src)
set(RES_DIR ${SRC_DIR}/resources)

if(WIN32)
    set(WIN_LIBS ole32 uuid propsys ws2_32 advapi32 shell32 iphlpapi wlanapi)
    # windres 在构建目录下执行，需要资源目录才能在 .rc 里找到 relay.ico
    set(CMAKE_RC_FLAGS "${CMAKE_RC_FLAGS} -I\"${RES_DIR}\"")
endif()

set(PROJECT_SOURCES
    ${SRC_DIR}/main.cpp

    ${SRC_DIR}/app/MainWindow.cpp
    ${SRC_DIR}/app/MainWindow.h
    ${SRC_DIR}/app/ProcessSelectorCard.cpp
    ${SRC_DIR}/app/ProcessSelectorCard.h
    ${SRC_DIR}/app/StatusPage.cpp
    ${SRC_DIR}/app/StatusPage.h
    ${SRC_DIR}/app/TrayIcon.cpp
    ${SRC_DIR}/app/TrayIcon.h

    ${SRC_DIR}/audio/AudioManager.cpp
    ${SRC_DIR}/audio/AudioManager.h
    ${SRC_DIR}/audio/AudioSwitchController.cpp
    ${SRC_DIR}/audio/AudioSwitchController.h

    ${SRC_DIR}/core/ProcessMonitor.cpp
    ${SRC_DIR}/core/ProcessMonitor.h
    ${SRC_DIR}/core/SettingsManager.cpp
    ${SRC_DIR}/core/SettingsManager.h
    ${SRC_DIR}/core/ShortcutManager.cpp
    ${SRC_DIR}/core/ShortcutManager.h

    ${SRC_DIR}/k20/K20Reporter.cpp
    ${SRC_DIR}/k20/K20Reporter.h

    ${SRC_DIR}/mic/VirtualMicEngine.cpp
    ${SRC_DIR}/mic/VirtualMicEngine.h
    ${SRC_DIR}/mic/VirtualMicPage.cpp
    ${SRC_DIR}/mic/VirtualMicPage.h

    ${SRC_DIR}/network/AdminUtils.cpp
    ${SRC_DIR}/network/AdminUtils.h
    ${SRC_DIR}/network/NetworkAdapterController.cpp
    ${SRC_DIR}/network/NetworkAdapterController.h

    ${RES_DIR}/app.rc
    ${RES_DIR}/resources.qrc
)

add_executable(Relay WIN32 ${PROJECT_SOURCES})

target_include_directories(Relay PRIVATE ${SRC_DIR})

target_link_libraries(Relay PRIVATE
    Qt6::Widgets Qt6::Gui Qt6::Core Qt6::Network ${WIN_LIBS}
)

add_executable(RelayLauncher WIN32
    ${SRC_DIR}/launcher/SingleExeLauncher.cpp
    ${RES_DIR}/launcher.rc)
target_link_libraries(RelayLauncher PRIVATE shell32)
# 单文件版启动器在系统 PATH 环境下运行，解压前拿不到随包的 libstdc++-6.dll。
# 系统里若有旧版运行库会因缺少 std::filesystem 符号报"无法定位程序输入点"，
# 因此静态链接 C++ 运行库，使启动器完全自包含。
target_link_options(RelayLauncher PRIVATE -static)
set_target_properties(RelayLauncher PROPERTIES OUTPUT_NAME "RelayLauncher")

# 开发期自测：不开界面，验证 adb 转发 + WASAPI 渲染链路，不参与发布打包
add_executable(vmic_selftest tests/vmic_selftest.cpp
    ${SRC_DIR}/mic/VirtualMicEngine.cpp
    ${SRC_DIR}/mic/VirtualMicEngine.h
    ${SRC_DIR}/audio/AudioManager.cpp
    ${SRC_DIR}/audio/AudioManager.h)
target_link_libraries(vmic_selftest PRIVATE Qt6::Core Qt6::Gui ${WIN_LIBS})
target_include_directories(vmic_selftest PRIVATE ${SRC_DIR})

# 开发期自测：不开界面，用真实 desk.json 验证 K20 上报链路（不参与发布打包）
add_executable(k20_selftest tests/k20_selftest.cpp
    ${SRC_DIR}/k20/K20Reporter.cpp
    ${SRC_DIR}/k20/K20Reporter.h)
target_link_libraries(k20_selftest PRIVATE Qt6::Core Qt6::Network)
target_include_directories(k20_selftest PRIVATE ${SRC_DIR})
