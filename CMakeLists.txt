cmake_minimum_required(VERSION 3.12)
project(fyzenor CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Find Ncurses with wide-character support (ncursesw)
set(CURSES_NEED_NCURSES TRUE)
set(CURSES_NEED_WIDE TRUE)
find_package(Curses REQUIRED)

# Find Lua
find_package(Lua REQUIRED)

# Core library shared between main executable and unit tests
add_library(fyzenor_core STATIC
    src/utils.cpp
    src/file_entry.cpp
    src/undo_history.cpp
    src/frecency.cpp
    src/git_status.cpp
    src/archive_browser.cpp
    src/open_with.cpp
    src/text_viewer.cpp
    src/file_manager.cpp
    src/fm_viewer.cpp
    src/fm_render.cpp
    src/fm_overlays.cpp
    src/fm_workers.cpp
    src/fm_ops.cpp
    src/fm_input.cpp
    src/plugin_manager.cpp
)

target_include_directories(fyzenor_core PUBLIC src ${CURSES_INCLUDE_DIRS} ${LUA_INCLUDE_DIR})
target_link_libraries(fyzenor_core PUBLIC ${CURSES_LIBRARIES} ${LUA_LIBRARIES} pthread)
target_compile_options(fyzenor_core PRIVATE -Wall -Wextra)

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
