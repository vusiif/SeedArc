# SPDX-License-Identifier: GPL-3.0-or-later
find_package(Qt6 REQUIRED COMPONENTS Test)

add_executable(seedarc_gui_tests
    gui_controller_tests.cpp
)
set_target_properties(seedarc_gui_tests PROPERTIES AUTOMOC ON)
target_link_libraries(seedarc_gui_tests PRIVATE seedarc_gui_core Qt6::Test)
seedarc_target_defaults(seedarc_gui_tests)
target_compile_definitions(seedarc_gui_tests PRIVATE
    SEEDARC_BAD_SAMPLES_DIR="${PROJECT_SOURCE_DIR}/tests/golden/v1-bad"
)

add_test(NAME gui.controller COMMAND seedarc_gui_tests)
set_tests_properties(gui.controller PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
)
if(WIN32)
    set_property(TEST gui.controller APPEND PROPERTY ENVIRONMENT_MODIFICATION
        "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
    )
endif()
