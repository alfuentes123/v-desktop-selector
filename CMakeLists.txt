cmake_minimum_required(VERSION 3.20)
project(v-desktop-selector LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(v-desktop-selector WIN32
    src/main.cpp
    src/virtual_desktop.h
    src/virtual_desktop.cpp
    src/taskbar_bar.h
    src/taskbar_bar.cpp
    src/app.manifest
)

target_compile_definitions(v-desktop-selector PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)

if(MSVC)
    target_compile_options(v-desktop-selector PRIVATE /W4 /permissive-)
else()
    target_compile_options(v-desktop-selector PRIVATE -Wall -Wextra)
endif()

target_link_libraries(v-desktop-selector PRIVATE
    user32
    gdi32
    shell32
    ole32
    dwmapi
    advapi32
)
