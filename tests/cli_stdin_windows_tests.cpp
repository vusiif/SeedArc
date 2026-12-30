// SPDX-License-Identifier: GPL-3.0-or-later
// Ctrl+Break while --password-stdin waits for an empty pipe: the CLI ends with exit code 4
// across list, extract, and encrypted compress without leaving output behind.
// Arguments: the CLI, an archive whose names are encrypted.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

namespace {
bool cancel_on_empty_stdin(const std::wstring &command, const char *label) {
    SECURITY_ATTRIBUTES inherited{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    // Until the CLI has installed its handler the event just ends it; then it is tried again.
    for (DWORD wait = 1000; wait <= 16'000; wait *= 2) {
        HANDLE read = nullptr;
        HANDLE write = nullptr;
        if (!CreatePipe(&read, &write, &inherited, 0)) {
            return false;
        }
        SetHandleInformation(write, HANDLE_FLAG_INHERIT, 0);
        STARTUPINFOW start{};
        start.cb = sizeof(start);
        start.dwFlags = STARTF_USESTDHANDLES;
        start.hStdInput = read;
        start.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
        start.hStdError = GetStdHandle(STD_ERROR_HANDLE);
        std::wstring mutable_command = command;
        PROCESS_INFORMATION child{};
        const BOOL started =
            CreateProcessW(nullptr, mutable_command.data(), nullptr, nullptr, TRUE,
                           CREATE_NEW_PROCESS_GROUP, nullptr, nullptr, &start, &child);
        CloseHandle(read);
        if (!started) {
            CloseHandle(write);
            std::printf("%s: cannot start the CLI: %lu\n", label, GetLastError());
            return false;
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
        std::printf("%s: waited %d, sent %d, ended %d, exit code %lu\n", label, waits, sent, ended,
                    code);
        if (code != STATUS_CONTROL_C_EXIT) {
            return waits && sent && ended && code == 4;
        }
    }
    return false;
}
} // namespace

int wmain(int argc, wchar_t **argv) {
    if (argc != 3) {
        return 2;
    }
    if (GetConsoleWindow() == nullptr) {
        AllocConsole(); // fails when there is one without a window, which will do
    }
    namespace fs = std::filesystem;
    const std::wstring cli(argv[1]);
    const std::wstring archive(argv[2]);
    std::error_code ec;
    const fs::path work = fs::temp_directory_path(ec) /
                          (L"seedarc-stdin-test-" + std::to_wstring(GetCurrentProcessId()));
    if (ec) {
        return 1;
    }
    fs::remove_all(work, ec);
    fs::create_directories(work, ec);
    if (ec) {
        return 1;
    }
    const fs::path input = work / L"in.txt";
    {
        std::ofstream out(input, std::ios::binary);
        out << "hello\n";
        if (!out) {
            fs::remove_all(work, ec);
            return 1;
        }
    }
    const fs::path extract_out = work / L"out";
    const fs::path compress_out = work / L"out.zip";

    bool ok = cancel_on_empty_stdin(L"\"" + cli + L"\" list \"" + archive + L"\" --password-stdin",
                                    "list");
    ok = ok && cancel_on_empty_stdin(L"\"" + cli + L"\" extract \"" + archive + L"\" -o \"" +
                                         extract_out.wstring() + L"\" --password-stdin",
                                     "extract");
    ok = ok && !fs::exists(extract_out, ec) && !ec;
    ok = ok &&
         cancel_on_empty_stdin(L"\"" + cli + L"\" compress \"" + input.wstring() + L"\" -o \"" +
                                   compress_out.wstring() + L"\" --encrypt --password-stdin",
                               "compress");
    ok = ok && !fs::exists(compress_out, ec) && !ec;

    fs::remove_all(work, ec);
    return ok ? 0 : 1;
}
