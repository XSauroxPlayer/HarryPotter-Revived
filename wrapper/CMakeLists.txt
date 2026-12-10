cmake_minimum_required(VERSION 3.24)
project(hp_revived C)
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
  message(FATAL_ERROR "The game is 32-bit: configure with -A Win32")
endif()
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# The port's Window.dll, in the game's System folder: the game's Window.dll (renamed WindowHP.dll) forwarded, our
# DirectDraw 7 / Direct3D 7 on Direct3D 9, the engine's settings, the window and mouse, the test runs.
add_library(window SHARED src/main.c src/config.c src/game.c src/widescreen.c src/test.c src/dd7_ddraw.c src/dd7_device.c src/gpu9.c
            src/log.c src/window.def)
set_target_properties(window PROPERTIES OUTPUT_NAME Window RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/out
                      ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/out)
target_compile_definitions(window PRIVATE WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
target_compile_options(window PRIVATE /W3 /utf-8)
target_link_libraries(window PRIVATE d3d9 dxguid ole32 user32 gdi32 psapi shlwapi)
