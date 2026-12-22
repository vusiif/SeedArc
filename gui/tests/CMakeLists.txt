# SPDX-License-Identifier: GPL-3.0-or-later
find_package(Qt6 REQUIRED COMPONENTS Test)

function(seedarc_add_gui_test target_name test_name source_file)
    add_executable(${target_name}
        test_support.hpp
        ${source_file}
    )
    set_target_properties(${target_name} PROPERTIES AUTOMOC ON)
    target_link_libraries(${target_name} PRIVATE seedarc_gui_core Qt6::Test)
    seedarc_target_defaults(${target_name})
    target_compile_definitions(${target_name} PRIVATE
        SEEDARC_BAD_SAMPLES_DIR="${PROJECT_SOURCE_DIR}/tests/golden/v1-bad"
        SEEDARC_FOREIGN_FIXTURES_DIR="${PROJECT_SOURCE_DIR}/tests/foreign/fixtures"
    )

    # To a file: CTest gets nothing from the standard output of these programs.
    add_test(NAME ${test_name} COMMAND ${target_name}
        -o "${CMAKE_CURRENT_BINARY_DIR}/${test_name}.txt,txt")
    set_tests_properties(${test_name} PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )
    if(WIN32)
        set_property(TEST ${test_name} APPEND PROPERTY ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
        )
    endif()
endfunction()

seedarc_add_gui_test(seedarc_gui_tests gui.controller gui_controller_tests.cpp)
seedarc_add_gui_test(seedarc_gui_models_tests gui.models gui_models_tests.cpp)
seedarc_add_gui_test(seedarc_gui_widgets_tests gui.widgets gui_widgets_tests.cpp)
target_link_libraries(seedarc_gui_widgets_tests PRIVATE seedarc_gui_widgets)
seedarc_add_gui_test(seedarc_gui_shell_tests gui.shell gui_shell_tests.cpp)
target_link_libraries(seedarc_gui_shell_tests PRIVATE seedarc_gui_widgets)
seedarc_add_gui_test(seedarc_gui_app_window_tests gui.app_window gui_app_window_tests.cpp)
target_link_libraries(seedarc_gui_app_window_tests PRIVATE seedarc_gui_widgets)
seedarc_add_gui_test(seedarc_gui_preview_tests gui.preview gui_preview_tests.cpp)
target_link_libraries(seedarc_gui_preview_tests PRIVATE seedarc_gui_widgets)
if(WIN32) # dragging out and changing in place are there only
    seedarc_add_gui_test(seedarc_gui_archive_change_tests gui.archive_change
        gui_archive_change_tests.cpp)
    target_link_libraries(seedarc_gui_archive_change_tests PRIVATE seedarc_gui_widgets)
    seedarc_add_gui_test(seedarc_gui_drag_out_tests gui.drag_out gui_drag_out_tests.cpp)
    target_link_libraries(seedarc_gui_drag_out_tests PRIVATE seedarc_gui_widgets ole32 shell32)
endif()
