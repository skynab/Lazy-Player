#include "desktop/window.h"

#include <webview/webview.h>

#ifdef _WIN32
#include <objbase.h>
#endif

namespace lazy {

void prepareWindowThread() {
#ifdef _WIN32
    // Lasts for the life of the process, so it is never uninitialised.
    (void)CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
#endif
}

void runWindow(const std::string& url) {
    webview::webview window(false, nullptr);
    window.set_title("Lazy Player");
    window.set_size(960, 680, WEBVIEW_HINT_NONE);
    window.navigate(url);
    window.run();
}

}  // namespace lazy
