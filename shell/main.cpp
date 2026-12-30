// SPDX-License-Identifier: GPL-3.0-or-later
//
// Explorer's right-click commands (SHELL-001). A local COM server with one IDropTarget per
// command: Explorer calls Drop once with the whole selection, however many items there are, where
// a command line verb would start one process per item. Each drop writes the paths to a list file
// and starts seedarc_gui, which does everything else. The server never touches the files selected.

#include "shell_verbs.hpp"

#include <windows.h>

#include <ole2.h>
#include <shellapi.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <utility>

namespace {

namespace fs = std::filesystem;
using seedarc::shell::kShellVerbs;

// The limits of seedarc_gui's readShellList (gui/src/shell_request.cpp).
constexpr UINT kMaxPaths = 100'000;
constexpr std::size_t kMaxListBytes = 32U * 1024U * 1024U;

// COM starts the server with -Embedding and asks for an object at once. Without a client it must
// not stay: it would keep an update from replacing the file.
constexpr UINT kIdleMilliseconds = 30'000;
constexpr UINT_PTR kIdleTimerId = 1;
constexpr UINT kErrorMessage = WM_APP + 1; // lParam: std::wstring *, owned by the message
constexpr wchar_t kMessageWindowClass[] = L"SeedArcShellMessageWindow";

DWORD g_mainThread = 0;
HWND g_window = nullptr;
std::deque<std::wstring> g_errors;
bool g_showingError = false;

void addServerReference() { CoAddRefServerProcess(); }

void releaseServerReference() {
    if (CoReleaseServerProcess() == 0) {
        PostThreadMessageW(g_mainThread, WM_QUIT, 0, 0);
    }
}

// Shown after Drop has returned: Explorer waits for Drop. Delivered to a message-only window so
// that a running MessageBoxW modal loop dispatches incoming errors instead of dropping thread
// messages.
void reportLater(std::wstring text) {
    if (g_window == nullptr) {
        return;
    }
    auto *owned = new std::wstring(std::move(text));
    addServerReference();
    if (PostMessageW(g_window, kErrorMessage, 0, reinterpret_cast<LPARAM>(owned)) == 0) {
        delete owned;
        releaseServerReference();
    }
}

LRESULT CALLBACK messageWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == kErrorMessage) {
        const std::unique_ptr<std::wstring> text(reinterpret_cast<std::wstring *>(lParam));
        if (text == nullptr) {
            releaseServerReference();
            return 0;
        }
        try {
            g_errors.push_back(std::move(*text));
        } catch (...) {
            releaseServerReference();
            return 0;
        }
        if (g_showingError) {
            return 0;
        }
        g_showingError = true;
        while (!g_errors.empty()) {
            std::wstring current = std::move(g_errors.front());
            g_errors.pop_front();
            MessageBoxW(nullptr, current.c_str(), L"SeedArc",
                        MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
            releaseServerReference();
        }
        g_showingError = false;
        return 0;
    }
    if (message == WM_TIMER && wParam == kIdleTimerId) {
        // Ends the server unless a client holds an object.
        addServerReference();
        releaseServerReference();
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

std::wstring withSystemError(std::wstring text, DWORD error) {
    return text + L"\n\nWindows 错误 " + std::to_wstring(error);
}

// The selection as UTF-8, one path per line. Empty with `error` set when it cannot be passed on:
// all of it goes or none.
std::string pathList(IDataObject *data, std::wstring &error) {
    FORMATETC format{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM medium{};
    if (data == nullptr || FAILED(data->GetData(&format, &medium))) {
        error = L"选中的项目不是磁盘上的文件或文件夹。";
        return {};
    }
    const struct Release {
        STGMEDIUM &medium;
        ~Release() { ReleaseStgMedium(&medium); }
    } release{medium};

    const auto drop = static_cast<HDROP>(medium.hGlobal);
    const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    if (count == 0 || count > kMaxPaths) {
        error = count == 0 ? L"没有选中任何文件。" : L"选中的项目太多，一次最多 100000 个。";
        return {};
    }
    std::string list;
    std::wstring path;
    for (UINT i = 0; i < count; ++i) {
        const UINT length = DragQueryFileW(drop, i, nullptr, 0);
        path.resize(std::size_t{length} + 1);
        if (length == 0 || DragQueryFileW(drop, i, path.data(), length + 1) != length) {
            error = L"读取选中的路径失败。";
            return {};
        }
        const int wide = static_cast<int>(length);
        const int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path.data(), wide,
                                              nullptr, 0, nullptr, nullptr);
        if (bytes <= 0) {
            error = L"选中的项目里有名字不是有效的 Unicode，无法处理。";
            return {};
        }
        const std::size_t begin = list.size();
        if (begin + static_cast<std::size_t>(bytes) + 1 > kMaxListBytes) {
            error = L"选中的路径加起来太长。";
            return {};
        }
        list.resize(begin + static_cast<std::size_t>(bytes));
        WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path.data(), wide, list.data() + begin,
                            bytes, nullptr, nullptr);
        list.push_back('\n');
    }
    return list;
}

// A new file with a random name in %TEMP%\SeedArc, the only place seedarc_gui reads one from.
// It inherits the access rights of the user's own temporary folder.
fs::path writeList(const std::string &list, std::wstring &error) {
    std::wstring temp(MAX_PATH + 1, L'\0');
    const DWORD length = GetTempPathW(static_cast<DWORD>(temp.size()), temp.data());
    if (length == 0 || length >= temp.size()) {
        error = withSystemError(L"找不到临时文件夹。", GetLastError());
        return {};
    }
    temp.resize(length);
    const fs::path directory = fs::path(temp) / L"SeedArc";
    if (CreateDirectoryW(directory.c_str(), nullptr) == 0 &&
        GetLastError() != ERROR_ALREADY_EXISTS) {
        error = withSystemError(L"不能建立临时文件夹。", GetLastError());
        return {};
    }
    GUID id{};
    wchar_t name[40]{};
    if (FAILED(CoCreateGuid(&id)) || StringFromGUID2(id, name, 40) == 0) {
        error = L"不能生成临时文件名。";
        return {};
    }
    const fs::path file = directory / (std::wstring(name) + L".txt");
    const HANDLE handle = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                      FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        error = withSystemError(L"不能写临时文件。", GetLastError());
        return {};
    }
    DWORD written = 0;
    const bool ok =
        WriteFile(handle, list.data(), static_cast<DWORD>(list.size()), &written, nullptr) != 0 &&
        written == list.size();
    const DWORD code = GetLastError();
    CloseHandle(handle);
    if (!ok) {
        DeleteFileW(file.c_str());
        error = withSystemError(L"不能写临时文件。", code);
        return {};
    }
    return file;
}

fs::path ownDirectory() {
    std::wstring path(32'768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    path.resize(length < path.size() ? length : 0);
    return fs::path(path).parent_path();
}

bool startGui(const wchar_t *action, const fs::path &list, std::wstring &error) {
    const fs::path directory = ownDirectory();
    if (directory.empty()) {
        error = withSystemError(L"找不到程序所在的文件夹。", GetLastError());
        return false;
    }
    const fs::path program = directory / L"seedarc_gui.exe";
    // Neither path can contain a quote or end in a backslash.
    std::wstring command = L"\"" + program.wstring() + L"\" --shell " + action + L" --list \"" +
                           list.wstring() + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr,
                       directory.c_str(), &startup, &process) == 0) {
        error = withSystemError(L"不能启动 seedarc_gui.exe。", GetLastError());
        return false;
    }
    // Works only while this process may set the foreground window itself; harmless otherwise.
    AllowSetForegroundWindow(process.dwProcessId);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}

template <typename Interface> class ComObject : public Interface {
  public:
    ComObject() { addServerReference(); }
    ComObject(const ComObject &) = delete;
    ComObject &operator=(const ComObject &) = delete;
    virtual ~ComObject() { releaseServerReference(); }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
        if (out == nullptr) {
            return E_POINTER;
        }
        if (id == IID_IUnknown || id == __uuidof(Interface)) {
            *out = static_cast<Interface *>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = --references_;
        if (left == 0) {
            delete this;
        }
        return left;
    }

  private:
    std::atomic<ULONG> references_{1};
};

class VerbTarget final : public ComObject<IDropTarget> {
  public:
    explicit VerbTarget(const wchar_t *action) : action_(action) {}

    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject *, DWORD, POINTL, DWORD *effect) override {
        return accept(effect);
    }
    HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL, DWORD *effect) override {
        return accept(effect);
    }
    HRESULT STDMETHODCALLTYPE DragLeave() override { return S_OK; }

    HRESULT STDMETHODCALLTYPE Drop(IDataObject *data, DWORD, POINTL, DWORD *effect) override {
        // Never "move": the caller would delete what it handed over.
        if (effect != nullptr) {
            *effect = DROPEFFECT_NONE;
        }
        try {
            std::wstring error;
            const std::string list = pathList(data, error);
            const fs::path file = error.empty() ? writeList(list, error) : fs::path();
            if (error.empty() && !startGui(action_, file, error)) {
                DeleteFileW(file.c_str());
            }
            if (!error.empty()) {
                reportLater(std::move(error));
                return E_FAIL;
            }
            return S_OK;
        } catch (const std::bad_alloc &) {
            return E_OUTOFMEMORY;
        } catch (...) {
            return E_FAIL;
        }
    }

  private:
    static HRESULT accept(DWORD *effect) {
        if (effect != nullptr) {
            *effect &= DROPEFFECT_COPY;
        }
        return S_OK;
    }

    const wchar_t *action_;
};

// Lives as long as main: not counted, or the server would never see its last client go.
class VerbFactory final : public IClassFactory {
  public:
    explicit VerbFactory(const wchar_t *action) : action_(action) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
        if (out == nullptr) {
            return E_POINTER;
        }
        if (id == IID_IUnknown || id == IID_IClassFactory) {
            *out = static_cast<IClassFactory *>(this);
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }

    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown *outer, REFIID id, void **out) override {
        if (out == nullptr) {
            return E_POINTER;
        }
        *out = nullptr;
        if (outer != nullptr) {
            return CLASS_E_NOAGGREGATION;
        }
        auto *target = new (std::nothrow) VerbTarget(action_);
        if (target == nullptr) {
            return E_OUTOFMEMORY;
        }
        const HRESULT result = target->QueryInterface(id, out);
        target->Release();
        return result;
    }
    HRESULT STDMETHODCALLTYPE LockServer(BOOL lock) override {
        if (lock != FALSE) {
            addServerReference();
        } else {
            releaseServerReference();
        }
        return S_OK;
    }

  private:
    const wchar_t *action_;
};

int serve() {
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSW windowClass{};
    windowClass.lpfnWndProc = messageWindowProc;
    windowClass.hInstance = instance;
    windowClass.lpszClassName = kMessageWindowClass;
    if (RegisterClassW(&windowClass) == 0) {
        return 1;
    }
    g_window = CreateWindowExW(0, kMessageWindowClass, nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE,
                               nullptr, instance, nullptr);
    if (g_window == nullptr) {
        UnregisterClassW(kMessageWindowClass, instance);
        return 1;
    }

    std::array<VerbFactory, kShellVerbs.size()> factories{
        VerbFactory(kShellVerbs[0].action), VerbFactory(kShellVerbs[1].action),
        VerbFactory(kShellVerbs[2].action), VerbFactory(kShellVerbs[3].action)};
    std::array<DWORD, kShellVerbs.size()> cookies{};
    HRESULT result = S_OK;
    for (std::size_t i = 0; i < factories.size() && SUCCEEDED(result); ++i) {
        result = CoRegisterClassObject(kShellVerbs[i].clsid, &factories[i], CLSCTX_LOCAL_SERVER,
                                       REGCLS_MULTIPLEUSE | REGCLS_SUSPENDED, &cookies[i]);
    }
    if (SUCCEEDED(result)) {
        result = CoResumeClassObjects();
    }

    if (SUCCEEDED(result)) {
        SetTimer(g_window, kIdleTimerId, kIdleMilliseconds, nullptr);
        MSG message{};
        while (GetMessageW(&message, nullptr, 0, 0) > 0) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        KillTimer(g_window, kIdleTimerId);
    }
    MSG leftover{};
    while (PeekMessageW(&leftover, g_window, kErrorMessage, kErrorMessage, PM_REMOVE) != 0) {
        delete reinterpret_cast<std::wstring *>(leftover.lParam);
        releaseServerReference();
    }
    g_errors.clear();
    DestroyWindow(g_window);
    g_window = nullptr;
    UnregisterClassW(kMessageWindowClass, instance);
    for (const DWORD cookie : cookies) {
        if (cookie != 0) {
            CoRevokeClassObject(cookie);
        }
    }
    return SUCCEEDED(result) ? 0 : 1;
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR arguments, int) {
    // COM passes -Embedding. Started by hand there is nothing to do.
    const std::wstring_view given(arguments);
    if (given != L"-Embedding" && given != L"/Embedding") {
        MessageBoxW(nullptr, L"这个程序由资源管理器的右键菜单调用，不需要单独运行。", L"SeedArc",
                    MB_OK | MB_ICONINFORMATION);
        return 2;
    }
    g_mainThread = GetCurrentThreadId();
    if (FAILED(OleInitialize(nullptr))) {
        return 1;
    }
    const int code = serve();
    OleUninitialize();
    return code;
}