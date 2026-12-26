// SPDX-License-Identifier: GPL-3.0-or-later
// Ctrl+Break while --password-stdin waits for an empty pipe: the CLI ends with exit code 4.
// Arguments: the CLI, an archive whose names are encrypted.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdio>
#include <string>

int wmain(int argc, wchar_t **argv) {
    if (argc != 3) {
        return 2;
    }
    if (GetConsoleWindow() == nullptr) {
        AllocConsole(); // fails when there is one without a window, which will do
    }
    SECURITY_ATTRIBUTES inherited{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    // Until the CLI has installed its handler the event just ends it; then it is tried again.
    for (DWORD wait = 1000; wait <= 16'000; wait *= 2) {
        HANDLE read = nullptr;
        HANDLE write = nullptr;
        if (!CreatePipe(&read, &write, &inherited, 0)) {
            return 1;
        }
        SetHandleInformation(write, HANDLE_FLAG_INHERIT, 0);
        STARTUPINFOW start{};
        start.cb = sizeof(start);
        start.dwFlags = STARTF_USESTDHANDLES;
        start.hStdInput = read;
        start.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
        start.hStdError = GetStdHandle(STD_ERROR_HANDLE);
        std::wstring command =
            L"\"" + std::wstring(argv[1]) + L"\" list \"" + argv[2] + L"\" --password-stdin";
        PROCESS_INFORMATION child{};
        const BOOL started =
            CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE,
                           CREATE_NEW_PROCESS_GROUP, nullptr, nullptr, &start, &child);
        CloseHandle(read);
        if (!started) {
            std::printf("cannot start the CLI: %lu\n", GetLastError());
            return 1;
        }
        DWORD code = STILL_ACTIVE;
        const bool waits = WaitForSingleObject(child.hProcess, wait) == WAIT_TIMEOUT;
        const BOOL sent = GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, child.dwProcessId);
        const bool ended = WaitForSingleObject(child.hProcess, 60'000) == WAIT_OBJECT_0;
        if (!ended) {
            TerminateProcess(child.hProcess, 99);
            WaitForSingleObject(child.hProcess, INFINITE);
        }
        GetExitCodeProcess(child.hProcess, &code);
        CloseHandle(child.hThread);
        CloseHandle(child.hProcess);
        CloseHandle(write);
        std::printf("waited %d, sent %d, ended %d, exit code %lu\n", waits, sent, ended, code);
        if (code != STATUS_CONTROL_C_EXIT) {
            return waits && sent && ended && code == 4 ? 0 : 1;
        }
    }
    return 1;
}
