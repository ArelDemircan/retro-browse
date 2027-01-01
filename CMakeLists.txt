cmake_minimum_required(VERSION 3.16)
project(RetroBrowseModern LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 REQUIRED COMPONENTS Widgets Network WebEngineWidgets)

add_executable(retro-browse-modern WIN32 MACOSX_BUNDLE modern_main.cpp)
target_link_libraries(retro-browse-modern PRIVATE Qt6::Widgets Qt6::Network Qt6::WebEngineWidgets)

if(MSVC)
    target_compile_options(retro-browse-modern PRIVATE /utf-8)
    target_link_options(retro-browse-modern PRIVATE "/ENTRY:mainCRTStartup")
endif()

if(APPLE)
    set_target_properties(retro-browse-modern PROPERTIES
        OUTPUT_NAME "RetroBrowseModern"
        MACOSX_BUNDLE_BUNDLE_NAME "Retro Browse Modern"
        MACOSX_BUNDLE_GUI_IDENTIFIER "com.retrobrowse.modern"
        MACOSX_BUNDLE_BUNDLE_VERSION "0.7.0"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "0.7.0"
    )
endif()
