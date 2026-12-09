cmake_minimum_required(VERSION 3.16)

project(OpenRGBMagicHomePlugin
    VERSION 1.0.0
    DESCRIPTION "OpenRGB plugin for Zengge / Magic Home Wi-Fi RGB controllers"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)
find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)

pkg_check_modules(PULSE_SIMPLE REQUIRED IMPORTED_TARGET libpulse-simple)

add_library(OpenRGBMagicHomePlugin MODULE
    src/OpenRGBMagicHomePlugin.cpp
    src/OpenRGBMagicHomePlugin.h
    src/MagicHomeDevice.cpp
    src/MagicHomeDevice.h
    src/AudioAnalyzer.cpp
    src/AudioAnalyzer.h
)

target_include_directories(OpenRGBMagicHomePlugin PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/openrgb
)

target_link_libraries(OpenRGBMagicHomePlugin PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Threads::Threads
    PkgConfig::PULSE_SIMPLE
)

# OpenRGB loads plugins by file name, no "lib" prefix wanted.
set_target_properties(OpenRGBMagicHomePlugin PROPERTIES
    PREFIX ""
    OUTPUT_NAME "OpenRGBMagicHomePlugin"
)
