# SPDX-License-Identifier: GPL-3.0-or-later
# The local COM server behind Explorer's right-click commands (SHELL-001): Win32 only, no Qt, and
# the C++ runtime linked in, so that it starts quickly and has no DLL to miss.
add_executable(seedarc_shell WIN32
    main.cpp
    shell_verbs.hpp
)
seedarc_target_defaults(seedarc_shell)
target_compile_definitions(seedarc_shell PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(seedarc_shell PRIVATE ole32 shell32 user32)
set_target_properties(seedarc_shell PROPERTIES
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
)

if(BUILD_TESTING AND NOT SEEDARC_BUILD_FUZZERS)
    add_executable(seedarc_shell_tests tests/shell_server_tests.cpp)
    seedarc_target_defaults(seedarc_shell_tests)
    target_compile_definitions(seedarc_shell_tests PRIVATE
        UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_include_directories(seedarc_shell_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(seedarc_shell_tests PRIVATE ole32 shell32)
    add_test(NAME shell.server
        COMMAND seedarc_shell_tests "$<TARGET_FILE:seedarc_shell>")
endif()