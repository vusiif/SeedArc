// SPDX-License-Identifier: GPL-3.0-or-later
//
// Drives seedarc_shell.exe over COM the way Explorer does. Nothing is registered: a running local
// server can be reached by its CLSID without the registry. A copy of this program stands in for
// seedarc_gui.exe and records the list file it is given.

#include "shell_verbs.hpp"

#include <windows.h>

#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

int g_failures = 0;

void check(bool ok, const char *what) {
    if (!ok) {
        ++g_failures;
        std::printf("FAILED: %s (error %lu)\n", what, GetLastError());
    }
}

std::string utf8(const std::wstring &text) {
    const int wide = static_cast<int>(text.size());
    std::string out(static_cast<std::size_t>(WideCharToMultiByte(CP_UTF8, 0, text.data(), wide,
                                                                 nullptr, 0, nullptr, nullptr)),
                    '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), wide, out.data(), static_cast<int>(out.size()),
                        nullptr, nullptr);
    return out;
}

std::string readAll(const fs::path &file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

// The stand-in for seedarc_gui.exe: "--shell <action> --list <file>".
int recordCall(int argc, wchar_t **argv) {
    if (argc != 5 || std::wstring(argv[3]) != L"--list") {
        return 1;
    }
    const fs::path directory = fs::path(argv[0]).parent_path();
    const fs::path list(argv[4]);
    const fs::path part = directory / (L"call-" + list.stem().wstring() + L".part");
    {
        std::ofstream out(part, std::ios::binary);
        out << utf8(argv[2]) << '\n' << utf8(list.parent_path().filename()) << '\n';
        out << readAll(list);
    }
    fs::remove(list);
    fs::rename(part, fs::path(part).replace_extension(L".txt"));
    return 0;
}

class DropData final : public IDataObject {
  public:
    explicit DropData(const std::vector<std::wstring> &paths) {
        for (const std::wstring &path : paths) {
            names_.append(path).push_back(L'\0');
        }
        names_.push_back(L'\0');
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
        const bool known = id == IID_IUnknown || id == IID_IDataObject;
        *out = known ? static_cast<IDataObject *>(this) : nullptr;
        return known ? S_OK : E_NOINTERFACE;
    }
    // On the stack of the test, which outlives every reference.
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE GetData(FORMATETC *format, STGMEDIUM *medium) override {
        if (QueryGetData(format) != S_OK) {
            return DV_E_FORMATETC;
        }
        const std::size_t bytes = names_.size() * sizeof(wchar_t);
        const HGLOBAL memory = GlobalAlloc(GHND, sizeof(DROPFILES) + bytes);
        if (memory == nullptr) {
            return E_OUTOFMEMORY;
        }
        auto *header = static_cast<DROPFILES *>(GlobalLock(memory));
        header->pFiles = sizeof(DROPFILES);
        header->fWide = TRUE;
        std::memcpy(header + 1, names_.data(), bytes);
        GlobalUnlock(memory);
        *medium = {};
        medium->tymed = TYMED_HGLOBAL;
        medium->hGlobal = memory;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC *, STGMEDIUM *) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC *format) override {
        return format->cfFormat == CF_HDROP && (format->tymed & TYMED_HGLOBAL) != 0
                   ? S_OK
                   : DV_E_FORMATETC;
    }
    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC *, FORMATETC *) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE SetData(FORMATETC *, STGMEDIUM *, BOOL) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD, IEnumFORMATETC **) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC *, DWORD, IAdviseSink *, DWORD *) override {
        return OLE_E_ADVISENOTSUPPORTED;
    }
    HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA **) override {
        return OLE_E_ADVISENOTSUPPORTED;
    }

  private:
    std::wstring names_;
};

HANDLE startServer(const fs::path &program) {
    std::wstring command = L"\"" + program.wstring() + L"\" -Embedding";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr,
                       nullptr, &startup, &process) == 0) {
        return nullptr;
    }
    CloseHandle(process.hThread);
    return process.hProcess;
}

IDropTarget *connect(const CLSID &clsid) {
    IDropTarget *target = nullptr;
    for (int i = 0; i < 100 && target == nullptr; ++i) {
        if (FAILED(CoCreateInstance(clsid, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&target)))) {
            Sleep(100);
        }
    }
    return target;
}

// Takes the recorded calls away once `count` are there. Waits up to a minute: on a busy computer
// the stand-in took more than ten seconds to start, and its call was then taken for the next one's.
std::vector<std::string> takeCalls(const fs::path &directory, std::size_t count) {
    std::vector<fs::path> files;
    for (int i = 0; i < 1200; ++i) {
        files.clear();
        for (const auto &entry : fs::directory_iterator(directory)) {
            if (entry.path().extension() == L".txt") {
                files.push_back(entry.path());
            }
        }
        if (files.size() >= count) {
            break;
        }
        Sleep(50);
    }
    std::vector<std::string> calls;
    for (const fs::path &file : files) {
        calls.push_back(readAll(file));
        fs::remove(file);
    }
    return calls;
}

void drops(const fs::path &directory) {
    const HANDLE server = startServer(directory / L"seedarc_shell.exe");
    check(server != nullptr, "start the server");
    if (server == nullptr) {
        return;
    }
    IDropTarget *keep = connect(seedarc::shell::kShellVerbs[0].clsid);
    check(keep != nullptr, "reach the server");
    if (keep != nullptr) {
        for (const auto &verb : seedarc::shell::kShellVerbs) {
            for (const std::size_t count : {1U, 15U, 16U, 1000U}) {
                std::vector<std::wstring> paths;
                std::string expected = utf8(verb.action) + "\nSeedArc\n";
                for (std::size_t i = 0; i < count; ++i) {
                    // Longer than MAX_PATH for one of them.
                    paths.push_back(L"C:\\资料 夹\\" + std::wstring(i == 7 ? 300 : 3, L'长') +
                                    std::to_wstring(i) + L" 😀.txt");
                    expected += utf8(paths.back()) + '\n';
                }
                DropData data(paths);
                IDropTarget *target = connect(verb.clsid);
                check(target != nullptr, "create the drop target");
                if (target == nullptr) {
                    continue;
                }
                DWORD effect = DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK;
                check(target->DragEnter(&data, 0, {}, &effect) == S_OK && effect == DROPEFFECT_COPY,
                      "DragEnter offers a copy only");
                check(target->Drop(&data, 0, {}, &effect) == S_OK, "Drop");
                check(effect == DROPEFFECT_NONE, "Drop never reports a move");
                target->Release();
                const std::vector<std::string> calls = takeCalls(directory, 1);
                check(calls.size() == 1 && calls.front() == expected,
                      "one call with every path in order");
            }
        }
        keep->Release();
    }
    // The last client is gone, so the file can be replaced.
    const bool ended = WaitForSingleObject(server, 10'000) == WAIT_OBJECT_0;
    check(ended, "the server ends with its last client");
    if (!ended) {
        TerminateProcess(server, 1);
    }
    CloseHandle(server);
}

} // namespace

int wmain(int argc, wchar_t **argv) {
    if (argc > 1 && std::wstring(argv[1]) == L"--shell") {
        return recordCall(argc, argv);
    }
    if (argc != 2 || FAILED(OleInitialize(nullptr))) {
        return 2;
    }
    const fs::path directory = fs::temp_directory_path() /
                               (L"seedarc_shell_tests " + std::to_wstring(GetCurrentProcessId()));
    fs::create_directories(directory);
    fs::copy_file(argv[1], directory / L"seedarc_shell.exe");
    fs::copy_file(argv[0], directory / L"seedarc_gui.exe");
    drops(directory);
    std::error_code ignored;
    for (int i = 0; i < 50 && fs::exists(directory, ignored); ++i) {
        fs::remove_all(directory, ignored); // a stand-in may still be ending
        Sleep(50);
    }
    OleUninitialize();
    std::printf("%d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}