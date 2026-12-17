cmake_minimum_required(VERSION 3.16)
project(RetroIDE_C LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

if(NOT PDCURSES_ROOT AND DEFINED ENV{PDCURSES_ROOT})
    set(PDCURSES_ROOT "$ENV{PDCURSES_ROOT}")
endif()

find_path(PDCURSES_INCLUDE_DIR
    NAMES curses.h
    HINTS "${PDCURSES_ROOT}"
    PATH_SUFFIXES include include/pdcurses)
find_library(PDCURSES_LIBRARY
    NAMES pdcurses pdcursesw
    HINTS "${PDCURSES_ROOT}"
    PATH_SUFFIXES lib wincon)

if(NOT PDCURSES_INCLUDE_DIR OR NOT PDCURSES_LIBRARY)
    message(FATAL_ERROR
        "PDCurses fehlt. PDCURSES_ROOT auf die PDCurses-Installation setzen.")
endif()

add_executable(RetroIDE-C main.c)
target_include_directories(RetroIDE-C PRIVATE "${PDCURSES_INCLUDE_DIR}")
if(PDCURSES_ROOT)
    target_include_directories(RetroIDE-C PRIVATE "${PDCURSES_ROOT}/include")
endif()
target_link_libraries(RetroIDE-C PRIVATE "${PDCURSES_LIBRARY}" user32 advapi32)
if(PDCURSES_INCLUDE_DIR MATCHES "pdcurses$")
    target_compile_definitions(RetroIDE-C PRIVATE PDC_WIDE PDC_FORCE_UTF8)
endif()
if(PDCURSES_LIBRARY MATCHES "\\.dll\\.a$")
    target_compile_definitions(RetroIDE-C PRIVATE PDC_DLL_BUILD)
endif()

if(WIN32)
    find_file(PDCURSES_RUNTIME_LIBRARY
        NAMES libpdcurses.dll pdcurses.dll
        HINTS "${PDCURSES_ROOT}/bin")
    if(PDCURSES_RUNTIME_LIBRARY)
        add_custom_command(TARGET RetroIDE-C POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${PDCURSES_RUNTIME_LIBRARY}"
                "$<TARGET_FILE_DIR:RetroIDE-C>")
    endif()
endif()

if(MSVC)
    target_compile_options(RetroIDE-C PRIVATE /W4)
else()
    target_compile_options(RetroIDE-C PRIVATE -Wall -Wextra -Wpedantic)
endif()
