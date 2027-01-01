#include "desktop/window.h"

#include <webview/webview.h>

#include <iostream>
#include <memory>
#include <nlohmann/json.hpp>

#ifdef _WIN32
#include <objbase.h>
#include <shobjidl.h>
#include <windows.h>
#include <wrl/client.h>

#include "desktop/system_windows.h"
#endif

namespace lazy {
namespace {

#ifdef _WIN32
std::wstring wide(const std::string& text) {
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

// Asks for a folder. Returns "" if cancelled.
std::string pickFolder(HWND owner) {
    using Microsoft::WRL::ComPtr;
    ComPtr<IFileOpenDialog> dialog;
    ComPtr<IShellItem> item;
    DWORD options = 0;
    PWSTR path = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))) ||
        FAILED(dialog->GetOptions(&options)) ||
        FAILED(dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM)) ||
        FAILED(dialog->Show(owner)) || FAILED(dialog->GetResult(&item)) ||
        FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
        return {};
    const int length = WideCharToMultiByte(CP_UTF8, 0, path, -1, nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, path, -1, out.data(), length, nullptr, nullptr);
    out.pop_back();  // the terminating zero
    CoTaskMemFree(path);
    return out;
}
#endif

}  // namespace

void hideOwnConsole() {
#ifdef _WIN32
    DWORD process = 0;
    if (GetConsoleProcessList(&process, 1) == 1) FreeConsole();
#endif
}

void showError(const std::string& message) {
    std::cerr << message << "\n";
#ifdef _WIN32
    MessageBoxW(nullptr, wide(message).c_str(), L"Lazy Player", MB_OK | MB_ICONERROR);
#endif
}

void prepareWindowThread() {
#ifdef _WIN32
    // Lasts for the life of the process, so it is never uninitialised.
    (void)CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
#endif
}

#ifndef _WIN32
bool showRunningWindow(int) { return false; }
#endif

void runWindow(const std::string& url, [[maybe_unused]] WindowControls controls) {
    webview::webview window(false, nullptr);
    window.set_title("Lazy Player");
    window.set_size(1180, 780, WEBVIEW_HINT_NONE);
#ifdef _WIN32
    // The interface shows a "Browse" button where this exists, and a text box everywhere.
    // The dialog opens after the page's call has returned, because WebView2 must not be
    // kept waiting inside its own event.
    window.bind("pickFolder", [&window](const std::string& id, const std::string&, void*) {
        window.dispatch([&window, id] {
            const auto handle = window.window();
            const auto path = pickFolder(handle.ok() ? static_cast<HWND>(handle.value()) : nullptr);
            window.resolve(id, 0, nlohmann::json(path).dump());
        });
    }, nullptr);
    std::unique_ptr<SystemControls> system;
    if (const auto handle = window.window(); handle.ok())
        system = std::make_unique<SystemControls>(static_cast<HWND>(handle.value()), std::move(controls));
#endif
    window.navigate(url);
    window.run();
}

}  // namespace lazy
