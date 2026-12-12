# SPDX-License-Identifier: GPL-3.0-or-later
find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)

# Controller, formatting utilities, and item model layer (UI-independent, shared by the
# GUI executable and Qt Test suite).
add_library(seedarc_gui_core STATIC
    src/path_utils.hpp
    src/path_utils.cpp
    src/operation_runner.hpp
    src/operation_runner.cpp
    src/archive_table_model.hpp
    src/archive_table_model.cpp
)
set_target_properties(seedarc_gui_core PROPERTIES AUTOMOC ON)
target_include_directories(seedarc_gui_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(seedarc_gui_core PUBLIC SeedArc::core Qt6::Core)
seedarc_target_defaults(seedarc_gui_core)

add_executable(seedarc_gui WIN32
    src/main_window.hpp
    src/main_window.cpp
    src/main.cpp
)
set_target_properties(seedarc_gui PROPERTIES AUTOMOC ON)
target_link_libraries(seedarc_gui PRIVATE seedarc_gui_core Qt6::Gui Qt6::Widgets)
seedarc_target_defaults(seedarc_gui)

if(BUILD_TESTING AND NOT SEEDARC_BUILD_FUZZERS)
    add_subdirectory(tests)
endif()
