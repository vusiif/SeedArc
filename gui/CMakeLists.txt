# SPDX-License-Identifier: GPL-3.0-or-later
find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)

# Controller, formatting utilities, and item model layer (UI-independent, shared by the
# GUI executable and Qt Test suite).
add_library(seedarc_gui_core STATIC
    src/path_utils.hpp
    src/path_utils.cpp
    src/settings_store.hpp
    src/settings_store.cpp
    src/pack_queue_model.hpp
    src/pack_queue_model.cpp
    src/operation_runner.hpp
    src/operation_runner.cpp
    src/archive_browser_model.hpp
    src/archive_browser_model.cpp
    src/shell_request.hpp
    src/shell_request.cpp
    src/foreign_listing.hpp
    src/foreign_listing.cpp
    src/space_map_layout.hpp
    src/space_map_layout.cpp
    src/item_fetcher.hpp
    src/item_fetcher.cpp
    src/take_out.hpp
    src/take_out.cpp
    src/archive_change.hpp
    src/archive_change.cpp
)
set_target_properties(seedarc_gui_core PROPERTIES AUTOMOC ON)
target_include_directories(seedarc_gui_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(seedarc_gui_core PUBLIC SeedArc::core Qt6::Core)
if(WIN32)
    target_link_libraries(seedarc_gui_core PUBLIC advapi32 ole32 shell32)
endif()
seedarc_target_defaults(seedarc_gui_core)

# Pages, dialogs and theme (Qt Widgets). A library so the widget tests can link it; the
# executable adds only main.cpp and the Windows resource file.
add_library(seedarc_gui_widgets STATIC
    src/theme.hpp
    src/theme_palettes.cpp
    src/theme_icons.cpp
    src/theme_qss.cpp
    src/ui_helpers.hpp
    src/ui_helpers.cpp
    src/motion.hpp
    src/motion.cpp
    src/extract_target_dialog.hpp
    src/extract_target_dialog.cpp
    src/split_archive_dialog.hpp
    src/split_archive_dialog.cpp
    src/remove_archive_dialog.hpp
    src/remove_archive_dialog.cpp
    src/footer_bar.hpp
    src/footer_bar.cpp
    src/compression_strategy_widget.hpp
    src/compression_strategy_widget.cpp
    src/pack_page.hpp
    src/pack_page.cpp
    src/append_page.hpp
    src/append_page.cpp
    src/consolidate_page.hpp
    src/consolidate_page.cpp
    src/splice_page.hpp
    src/splice_page.cpp
    src/browse_page.hpp
    src/browse_page.cpp
    src/settings_page.hpp
    src/settings_page.cpp
    src/main_window.hpp
    src/main_window.cpp
    src/quick_window.hpp
    src/quick_window.cpp
    src/window_frame.hpp
    src/window_frame.cpp
    src/task_banner.hpp
    src/task_banner.cpp
    src/home_view.hpp
    src/home_view.cpp
    src/preview_pane.hpp
    src/preview_pane.cpp
    src/drag_out.hpp
    src/drag_out.cpp
    src/file_table.hpp
    src/step_cells.hpp
    src/step_cells.cpp
    src/history_strip.hpp
    src/history_strip.cpp
    src/space_map.hpp
    src/space_map.cpp
    src/tile_view.hpp
    src/tile_view.cpp
    src/thumbnail_loader.hpp
    src/thumbnail_loader.cpp
    src/archive_view.hpp
    src/archive_view.cpp
    src/archive_info_dialog.hpp
    src/archive_info_dialog.cpp
    src/form_fields.hpp
    src/form_fields.cpp
    src/compress_dialog.hpp
    src/compress_dialog.cpp
    src/settings_dialog.hpp
    src/settings_dialog.cpp
    src/tool_window.hpp
    src/tool_window.cpp
    src/merge_window.hpp
    src/merge_window.cpp
    src/split_window.hpp
    src/split_window.cpp
    src/recompress_dialog.hpp
    src/recompress_dialog.cpp
    src/app_window.hpp
    src/app_window.cpp
    src/app_window_change.cpp
    src/app_window_inner.cpp
    src/app_window_items.cpp
    src/app_window_problems.cpp
)
set_target_properties(seedarc_gui_widgets PROPERTIES AUTOMOC ON)
target_link_libraries(seedarc_gui_widgets PUBLIC seedarc_gui_core Qt6::Gui Qt6::Widgets)
if(WIN32)
    target_link_libraries(seedarc_gui_widgets PUBLIC dwmapi shlwapi)
endif()
seedarc_target_defaults(seedarc_gui_widgets)

add_executable(seedarc_gui WIN32
    src/main.cpp
)
if(WIN32)
    target_sources(seedarc_gui PRIVATE resources/seedarc.rc)
endif()
target_link_libraries(seedarc_gui PRIVATE seedarc_gui_widgets)
seedarc_target_defaults(seedarc_gui)

if(BUILD_TESTING AND NOT SEEDARC_BUILD_FUZZERS)
    add_subdirectory(tests)
endif()
