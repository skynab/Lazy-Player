#include "desktop/window.h"

#include <webview/webview.h>

#include <iostream>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <stdexcept>

#ifdef _WIN32
#include <objbase.h>
#include <shobjidl.h>
#include <windows.h>
#include <wrl/client.h>

#include "desktop/system_windows.h"
#else
#include "desktop/media_keys.h"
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

// Part of Windows 11, and of most but not all copies of Windows 10.
bool hasWebView2() {
    if (GetEnvironmentVariableW(L"WEBVIEW2_BROWSER_EXECUTABLE_FOLDER", nullptr, 0)) return true;  // a private copy
    constexpr const wchar_t* key = L"Software\\Microsoft\\EdgeUpdate\\Clients\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}";
    for (const HKEY root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER}) {
        wchar_t version[64] = {};
        DWORD size = sizeof(version);
        if (RegGetValueW(root, key, L"pv", RRF_RT_REG_SZ | RRF_SUBKEY_WOW6432KEY, nullptr, version, &size) == ERROR_SUCCESS &&
            version[0] && std::wstring_view(version) != L"0.0.0.0")
            return true;
    }
    return false;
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
bool isRunning(int) { return false; }
bool quitRunningWindow(int) { return true; }
#endif

void runWindow(const std::string& url, WindowControls controls) {
#ifdef _WIN32
    if (!hasWebView2())
        throw std::runtime_error("Microsoft's WebView2 Runtime is missing. Get the \"Evergreen Bootstrapper\" from "
                                 "https://developer.microsoft.com/microsoft-edge/webview2/ and then start Lazy Player again.");
#endif
#ifdef _WIN32
    std::optional<KeepHidden> hidden;
    if (controls.startHidden) hidden.emplace();
#endif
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
    hidden.reset();  // from here on, opening it from the tray shows it
    std::unique_ptr<SystemControls> system;
    if (const auto handle = window.window(); handle.ok())
        system = std::make_unique<SystemControls>(static_cast<HWND>(handle.value()), std::move(controls));
#else
    const MediaKeys keys(std::move(controls), [&] {
#ifdef __linux__
        if (const auto handle = window.window(); handle.ok()) gtk_window_present(GTK_WINDOW(handle.value()));
#endif
    });
#endif
    window.navigate(url);
    window.run();
}

}  // namespace lazy
