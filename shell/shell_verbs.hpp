// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <windows.h>

#include <array>

namespace seedarc::shell {

// One right-click command: the CLSID of its drop target and the action seedarc_gui takes.
// The CLSIDs are part of what an installation registers; never reuse one for another action.
struct ShellVerb {
    CLSID clsid;
    const wchar_t *action;
};

#ifdef SEEDARC_SHELL_TEST_CLSIDS
// The tests use CLSIDs of their own: with those of an installed SeedArc, COM may start that one.
inline constexpr unsigned short kClsidVariant = 0x7e57;
#else
inline constexpr unsigned short kClsidVariant = 0;
#endif

inline constexpr std::array kShellVerbs{
    // {8471383D-A646-41F6-A362-90FE9E56E983}
    ShellVerb{{0x8471383d,
               0xa646 ^ kClsidVariant,
               0x41f6,
               {0xa3, 0x62, 0x90, 0xfe, 0x9e, 0x56, 0xe9, 0x83}},
              L"compress-quick"},
    // {0A79AEC1-F1EB-42A7-92A8-100D17DF85B1}
    ShellVerb{{0x0a79aec1,
               0xf1eb ^ kClsidVariant,
               0x42a7,
               {0x92, 0xa8, 0x10, 0x0d, 0x17, 0xdf, 0x85, 0xb1}},
              L"compress-dialog"},
    // {EEA89029-01FF-43FD-9F58-983119AF702F}
    ShellVerb{{0xeea89029,
               0x01ff ^ kClsidVariant,
               0x43fd,
               {0x9f, 0x58, 0x98, 0x31, 0x19, 0xaf, 0x70, 0x2f}},
              L"extract-quick"},
    // {E756423D-B988-4C85-8819-736C41642861}
    ShellVerb{{0xe756423d,
               0xb988 ^ kClsidVariant,
               0x4c85,
               {0x88, 0x19, 0x73, 0x6c, 0x41, 0x64, 0x28, 0x61}},
              L"extract-dialog"},
};

} // namespace seedarc::shell