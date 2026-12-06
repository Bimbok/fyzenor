cmake_minimum_required(VERSION 3.12)
project(fyzenor CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Threads REQUIRED)

if(APPLE)
    # Help CMake & pkg-config locate Homebrew keg-only ncurses and Lua on Apple Silicon & Intel
    list(APPEND CMAKE_PREFIX_PATH
        "/opt/homebrew"
        "/opt/homebrew/opt/ncurses"
        "/opt/homebrew/opt/lua"
        "/usr/local"
        "/usr/local/opt/ncurses"
        "/usr/local/opt/lua"
    )
    set(_brew_pc "/opt/homebrew/opt/ncurses/lib/pkgconfig:/usr/local/opt/ncurses/lib/pkgconfig")
    if(DEFINED ENV{PKG_CONFIG_PATH} AND NOT "$ENV{PKG_CONFIG_PATH}" STREQUAL "")
        set(ENV{PKG_CONFIG_PATH} "${_brew_pc}:$ENV{PKG_CONFIG_PATH}")
    else()
        set(ENV{PKG_CONFIG_PATH} "${_brew_pc}")
    endif()

    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(NCURSESW QUIET ncursesw)
    endif()

    if(NCURSESW_FOUND)
        set(FYZENOR_CURSES_INCLUDES ${NCURSESW_INCLUDE_DIRS})
        if(NCURSESW_LINK_LIBRARIES)
            set(FYZENOR_CURSES_LIBS ${NCURSESW_LINK_LIBRARIES})
        else()
            set(FYZENOR_CURSES_LIBS ${NCURSESW_LIBRARIES})
        endif()
        set(FYZENOR_CURSES_CFLAGS ${NCURSESW_CFLAGS_OTHER})
    else()
        set(CURSES_NEED_NCURSES TRUE)
        find_package(Curses REQUIRED)
        set(FYZENOR_CURSES_INCLUDES ${CURSES_INCLUDE_DIRS})
        set(FYZENOR_CURSES_LIBS ${CURSES_LIBRARIES})
    endif()
else()
    # Find Ncurses with wide-character support (ncursesw)
    set(CURSES_NEED_NCURSES TRUE)
    set(CURSES_NEED_WIDE TRUE)
    find_package(Curses REQUIRED)
    set(FYZENOR_CURSES_INCLUDES ${CURSES_INCLUDE_DIRS})
    set(FYZENOR_CURSES_LIBS ${CURSES_LIBRARIES})
endif()

# Find Lua
find_package(Lua REQUIRED)

# Core library shared between main executable and unit tests
add_library(fyzenor_core STATIC
    src/utils.cpp
    src/file_entry.cpp
    src/file_manager.cpp
    src/fm_render.cpp
    src/fm_overlays.cpp
    src/fm_workers.cpp
    src/fm_ops.cpp
    src/fm_input.cpp
    src/plugin_manager.cpp
)

target_include_directories(fyzenor_core PUBLIC src ${FYZENOR_CURSES_INCLUDES} ${LUA_INCLUDE_DIR})
target_link_libraries(fyzenor_core PUBLIC ${FYZENOR_CURSES_LIBS} ${LUA_LIBRARIES} Threads::Threads)
target_compile_options(fyzenor_core PRIVATE -Wall -Wextra ${FYZENOR_CURSES_CFLAGS})

# Main executable
add_executable(fyzenor src/main.cpp)
target_link_libraries(fyzenor PRIVATE fyzenor_core)
target_compile_options(fyzenor PRIVATE -Wall -Wextra)

# Unit tests
enable_testing()
add_executable(fyzenor_tests tests/unit_tests.cpp)
target_link_libraries(fyzenor_tests PRIVATE fyzenor_core)
target_compile_options(fyzenor_tests PRIVATE -Wall -Wextra)
add_test(NAME fyzenor_unit_tests COMMAND fyzenor_tests)
