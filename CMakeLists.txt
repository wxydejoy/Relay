cmake_minimum_required(VERSION 3.16)

project(Relay VERSION 1.0.0 LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

find_package(Qt6 REQUIRED COMPONENTS Widgets Gui Core Network)

if(WIN32)
    set(WIN_LIBS ole32 uuid propsys ws2_32 advapi32 shell32 iphlpapi wlanapi)
    # windres 在构建目录下执行，需要源目录才能在 app.rc 里找到 relay.ico
    set(CMAKE_RC_FLAGS "${CMAKE_RC_FLAGS} -I\"${CMAKE_CURRENT_SOURCE_DIR}\"")
endif()

set(PROJECT_SOURCES
    main.cpp
    MainWindow.cpp
    MainWindow.h
    AudioManager.cpp
    AudioManager.h
    ProcessMonitor.cpp
    ProcessMonitor.h
    AudioSwitchController.cpp
    AudioSwitchController.h
    NetworkAdapterController.cpp
    NetworkAdapterController.h
    K20Reporter.cpp
    K20Reporter.h
    StatusPage.cpp
    StatusPage.h
    AdminUtils.cpp
    AdminUtils.h
    ProcessSelectorCard.cpp
    ProcessSelectorCard.h
    VirtualMicEngine.cpp
    VirtualMicEngine.h
    VirtualMicPage.cpp
    VirtualMicPage.h
    TrayIcon.cpp
    TrayIcon.h
    ShortcutManager.cpp
    ShortcutManager.h
    SettingsManager.cpp
    SettingsManager.h
    app.rc
    resources.qrc
)

add_executable(Relay WIN32 ${PROJECT_SOURCES})

target_link_libraries(Relay PRIVATE
    Qt6::Widgets Qt6::Gui Qt6::Core Qt6::Network ${WIN_LIBS}
)

add_executable(RelayLauncher WIN32 SingleExeLauncher.cpp launcher.rc)
target_link_libraries(RelayLauncher PRIVATE shell32)
# 单文件版启动器在系统 PATH 环境下运行，解压前拿不到随包的 libstdc++-6.dll。
# 系统里若有旧版运行库会因缺少 std::filesystem 符号报"无法定位程序输入点"，
# 因此静态链接 C++ 运行库，使启动器完全自包含。
target_link_options(RelayLauncher PRIVATE -static)
set_target_properties(RelayLauncher PROPERTIES OUTPUT_NAME "RelayLauncher")

# 开发期自测：不开界面，验证 adb 转发 + WASAPI 渲染链路，不参与发布打包
add_executable(vmic_selftest tests/vmic_selftest.cpp
    VirtualMicEngine.cpp VirtualMicEngine.h
    AudioManager.cpp AudioManager.h)
target_link_libraries(vmic_selftest PRIVATE Qt6::Core Qt6::Gui ${WIN_LIBS})
target_include_directories(vmic_selftest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# 开发期自测：不开界面，用真实 desk.json 验证 K20 上报链路（不参与发布打包）
add_executable(k20_selftest tests/k20_selftest.cpp
    K20Reporter.cpp K20Reporter.h)
target_link_libraries(k20_selftest PRIVATE Qt6::Core Qt6::Network)
target_include_directories(k20_selftest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
