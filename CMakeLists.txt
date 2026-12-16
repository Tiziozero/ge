cmake_minimum_required(VERSION 3.20)
project(ge LANGUAGES C)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
find_package(SDL3 CONFIG REQUIRED)
find_package(SDL3_ttf CONFIG REQUIRED)
add_library(engine STATIC engine/editor.c engine/modal.c)
file(GLOB VTERM_SOURCES CONFIGURE_DEPENDS vendor/vterm/src/*.c)
add_executable(ge WIN32 MACOSX_BUNDLE frontend/main.c frontend/view.c frontend/shell.c frontend/search.c frontend/explorer.c frontend/terminal.c frontend/pty_backend.c ${VTERM_SOURCES})
target_include_directories(ge PRIVATE vendor/vterm/include)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_libraries(ge PRIVATE util)
endif()
target_link_libraries(ge PRIVATE engine SDL3::SDL3 SDL3_ttf::SDL3_ttf)
add_custom_command(TARGET ge POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
    "${CMAKE_CURRENT_SOURCE_DIR}/config" "$<TARGET_FILE_DIR:ge>/config"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
    "${CMAKE_CURRENT_SOURCE_DIR}/CascadiaMono.ttf" "$<TARGET_FILE_DIR:ge>/CascadiaMono.ttf")
