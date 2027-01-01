#include "desktop/system_windows.h"

#include <commctrl.h>
#include <shellapi.h>
#include <systemmediatransportcontrolsinterop.h>
#include <windowsx.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.h>
#include <winrt/Windows.Storage.Streams.h>

namespace lazy {
namespace {

namespace media = winrt::Windows::Media;
constexpr UINT kTrayMessage = WM_APP + 17;
constexpr UINT_PTR kTimer = 17;
constexpr const wchar_t* kPortProperty = L"LazyPlayer.Port";
constexpr WPARAM kQuitRequest = 1;
enum Command : UINT { kOpen = 1, kToggle, kNext, kPrevious, kQuit };

UINT showMessage() {
    static const UINT message = RegisterWindowMessageW(L"LazyPlayer.Show");
    return message;
}

void bringForward(HWND window) {
    ShowWindow(window, IsIconic(window) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(window);
}

}  // namespace

namespace {

constexpr UINT_PTR kHiddenId = 2;
thread_local HWND hiddenWindow = nullptr;

// Takes "show" out of every change to the window.
LRESULT CALLBACK refuseToShow(HWND window, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    if (message == WM_WINDOWPOSCHANGING) {
        auto& change = *reinterpret_cast<WINDOWPOS*>(l);
        if (change.flags & SWP_SHOWWINDOW) change.flags = (change.flags & ~SWP_SHOWWINDOW) | SWP_NOACTIVATE | SWP_NOZORDER;
    }
    return DefSubclassProc(window, message, w, l);
}

LRESULT CALLBACK noticeWindows(int code, WPARAM w, LPARAM l) {
    if (code == HCBT_CREATEWND && !hiddenWindow) {
        const auto window = reinterpret_cast<HWND>(w);
        wchar_t name[16] = {};
        if (GetClassNameW(window, name, ARRAYSIZE(name)) && wcscmp(name, L"webview") == 0) {
            hiddenWindow = window;
            SetWindowSubclass(window, refuseToShow, kHiddenId, 0);
        }
    }
    return CallNextHookEx(nullptr, code, w, l);
}

}  // namespace

KeepHidden::KeepHidden() : hook_(SetWindowsHookExW(WH_CBT, noticeWindows, nullptr, GetCurrentThreadId())) {}

KeepHidden::~KeepHidden() {
    if (hook_) UnhookWindowsHookEx(hook_);
    if (hiddenWindow) RemoveWindowSubclass(hiddenWindow, refuseToShow, kHiddenId);
    hiddenWindow = nullptr;
}

struct SystemControls::Impl {
    HWND window;
    WindowControls controls;
    NOTIFYICONDATAW icon{};
    UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    bool quitting = false;
    bool explained = false;  // that the program is still running

    media::SystemMediaTransportControls keys{nullptr};
    winrt::event_token token{};
    NowPlaying shown;
    bool first = true;

    Impl(HWND w, WindowControls c) : window(w), controls(std::move(c)) {
        const auto instance = GetModuleHandleW(nullptr);
        const auto load = [&](int metric) {
            const int size = GetSystemMetrics(metric);
            return static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, size, size, LR_SHARED));
        };
        SendMessageW(window, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(load(SM_CXICON)));
        SendMessageW(window, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(load(SM_CXSMICON)));
        SetPropW(window, kPortProperty, reinterpret_cast<HANDLE>(static_cast<INT_PTR>(controls.port)));

        icon.cbSize = sizeof(icon);
        icon.hWnd = window;
        icon.uID = 1;
        icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
        icon.uCallbackMessage = kTrayMessage;
        icon.hIcon = load(SM_CXSMICON);
        lstrcpynW(icon.szTip, L"Lazy Player", ARRAYSIZE(icon.szTip));
        addIcon();

        SetWindowSubclass(window, procedure, 1, reinterpret_cast<DWORD_PTR>(this));
        connectKeys();
        SetTimer(window, kTimer, 500, nullptr);
    }

    ~Impl() {
        try {
            if (keys) {
                keys.ButtonPressed(token);
                keys.IsEnabled(false);
            }
        } catch (const winrt::hresult_error&) {
        }
        Shell_NotifyIconW(NIM_DELETE, &icon);
        if (!IsWindow(window)) return;
        KillTimer(window, kTimer);
        RemoveWindowSubclass(window, procedure, 1);
        RemovePropW(window, kPortProperty);
    }

    void addIcon() {
        Shell_NotifyIconW(NIM_ADD, &icon);
        icon.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &icon);
    }

    // Without these the player still works, so failure is not reported.
    void connectKeys() {
        try {
            const auto interop = winrt::get_activation_factory<media::SystemMediaTransportControls,
                                                               ISystemMediaTransportControlsInterop>();
            winrt::check_hresult(interop->GetForWindow(
                window, winrt::guid_of<media::SystemMediaTransportControls>(), winrt::put_abi(keys)));
            keys.IsPlayEnabled(true);
            keys.IsPauseEnabled(true);
            keys.IsNextEnabled(true);
            keys.IsPreviousEnabled(true);
            token = keys.ButtonPressed([c = controls](const auto&, const auto& event) {
                using Button = media::SystemMediaTransportControlsButton;
                switch (event.Button()) {
                    case Button::Play: return c.play();
                    case Button::Pause: return c.pause();
                    case Button::Next: return c.next();
                    case Button::Previous: return c.previous();
                    default: return;
                }
            });
        } catch (const winrt::hresult_error&) {
            keys = nullptr;
        }
    }

    void update() {
        auto now = controls.now();
        if (!first && now == shown) return;
        const bool newTrack = first || now.title != shown.title || now.artist != shown.artist ||
                              now.album != shown.album || now.coverUrl != shown.coverUrl;
        first = false;
        shown = std::move(now);
        if (newTrack) {
            const auto tip = shown.loaded ? winrt::to_hstring(shown.title + "\n" + shown.artist) : winrt::hstring(L"Lazy Player");
            lstrcpynW(icon.szTip, tip.c_str(), ARRAYSIZE(icon.szTip));
            icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
            Shell_NotifyIconW(NIM_MODIFY, &icon);
        }
        if (!keys) return;
        try {
            keys.IsEnabled(shown.loaded);
            keys.PlaybackStatus(shown.playing ? media::MediaPlaybackStatus::Playing : media::MediaPlaybackStatus::Paused);
            if (!newTrack) return;
            const auto display = keys.DisplayUpdater();
            display.ClearAll();
            display.Type(media::MediaPlaybackType::Music);
            display.MusicProperties().Title(winrt::to_hstring(shown.title));
            display.MusicProperties().Artist(winrt::to_hstring(shown.artist));
            display.MusicProperties().AlbumTitle(winrt::to_hstring(shown.album));
            if (!shown.coverUrl.empty())
                display.Thumbnail(winrt::Windows::Storage::Streams::RandomAccessStreamReference::CreateFromUri(
                    winrt::Windows::Foundation::Uri(winrt::to_hstring(shown.coverUrl))));
            display.Update();
        } catch (const winrt::hresult_error&) {
        }
    }

    winrt::hstring word(const char* english) const { return winrt::to_hstring(controls.word(english)); }

    void showMenu(int x, int y) {
        const auto now = controls.now();
        const HMENU menu = CreatePopupMenu();
        const UINT state = now.loaded ? MF_STRING : MF_STRING | MF_GRAYED;
        AppendMenuW(menu, MF_STRING, kOpen, word("Open Lazy Player").c_str());
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, state, kToggle, (now.playing ? word("Pause") : word("Play")).c_str());
        AppendMenuW(menu, state, kNext, word("Next track").c_str());
        AppendMenuW(menu, state, kPrevious, word("Previous track").c_str());
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kQuit, word("Quit").c_str());
        SetMenuDefaultItem(menu, kOpen, FALSE);
        SetForegroundWindow(window);  // otherwise the menu stays open when clicking elsewhere
        const auto choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, x, y, 0, window, nullptr);
        DestroyMenu(menu);
        switch (choice) {
            case kOpen: return bringForward(window);
            case kToggle: return now.playing ? controls.pause() : controls.play();
            case kNext: return controls.next();
            case kPrevious: return controls.previous();
            case kQuit:
                quitting = true;
                PostMessageW(window, WM_CLOSE, 0, 0);
                return;
            default: return;
        }
    }

    void hide() {
        ShowWindow(window, SW_HIDE);
        if (explained) return;
        explained = true;
        auto note = icon;
        note.uFlags = NIF_INFO;
        note.dwInfoFlags = NIIF_NONE;
        lstrcpynW(note.szInfoTitle, word("Lazy Player is still running").c_str(), ARRAYSIZE(note.szInfoTitle));
        lstrcpynW(note.szInfo,
                  word("Other devices can keep playing your music. To stop it, right-click this icon and choose Quit.").c_str(),
                  ARRAYSIZE(note.szInfo));
        Shell_NotifyIconW(NIM_MODIFY, &note);
    }

    static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
        auto& self = *reinterpret_cast<Impl*>(data);
        if (message == kTrayMessage) {
            const auto event = LOWORD(l);
            if (event == WM_CONTEXTMENU) self.showMenu(GET_X_LPARAM(w), GET_Y_LPARAM(w));
            else if (event == NIN_SELECT || event == NIN_KEYSELECT) bringForward(window);
            return 0;
        }
        if (message == WM_TIMER && w == kTimer) {
            self.update();
            return 0;
        }
        if (message == WM_CLOSE && !self.quitting && self.controls.keepRunning()) {
            self.hide();
            return 0;
        }
        if (message == showMessage() && w == kQuitRequest) {
            self.quitting = true;
            PostMessageW(window, WM_CLOSE, 0, 0);
            return 0;
        }
        if (message == showMessage()) {
            bringForward(window);
            return 0;
        }
        if (message == self.taskbarCreated) self.addIcon();  // Explorer restarted
        return DefSubclassProc(window, message, w, l);
    }
};

SystemControls::SystemControls(HWND window, WindowControls controls)
    : impl_(std::make_unique<Impl>(window, std::move(controls))) {}
SystemControls::~SystemControls() = default;

static HWND findWindow(int port) {
    struct Search {
        int port;
        HWND found = nullptr;
    } search{port};
    EnumWindows([](HWND window, LPARAM data) -> BOOL {
        auto& s = *reinterpret_cast<Search*>(data);
        if (GetPropW(window, kPortProperty) != reinterpret_cast<HANDLE>(static_cast<INT_PTR>(s.port))) return TRUE;
        s.found = window;
        return FALSE;
    }, reinterpret_cast<LPARAM>(&search));
    return search.found;
}

bool isRunning(int port) { return findWindow(port) != nullptr; }

bool showRunningWindow(int port) {
    const HWND window = findWindow(port);
    if (!window) return false;
    DWORD process = 0;
    GetWindowThreadProcessId(window, &process);
    AllowSetForegroundWindow(process);
    return PostMessageW(window, showMessage(), 0, 0) != 0;
}

bool quitRunningWindow(int port) {
    const HWND window = findWindow(port);
    if (!window) return true;
    DWORD id = 0;
    GetWindowThreadProcessId(window, &id);
    const HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, id);
    PostMessageW(window, showMessage(), kQuitRequest, 0);
    const bool ended = process && WaitForSingleObject(process, 10000) == WAIT_OBJECT_0;
    if (process) CloseHandle(process);
    return ended;
}

}  // namespace lazy
