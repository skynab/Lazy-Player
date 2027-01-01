#include "app/awake.h"

#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <IOKit/pwr_mgt/IOPMLib.h>

#include <cstdint>
#endif

namespace lazy {

void KeepAwake::set(bool on) {
    if (on == on_) return;
#ifdef _WIN32
    if (on) {
        REASON_CONTEXT reason{};
        reason.Version = POWER_REQUEST_CONTEXT_VERSION;
        reason.Flags = POWER_REQUEST_CONTEXT_SIMPLE_STRING;
        wchar_t text[] = L"Another device is playing music from this computer";
        reason.Reason.SimpleReasonString = text;
        const HANDLE request = PowerCreateRequest(&reason);
        if (request == INVALID_HANDLE_VALUE) return;
        if (!PowerSetRequest(request, PowerRequestSystemRequired)) {
            CloseHandle(request);
            return;
        }
        request_ = request;
    } else {
        PowerClearRequest(request_, PowerRequestSystemRequired);
        CloseHandle(request_);
        request_ = nullptr;
    }
#elif defined(__APPLE__)
    if (on) {
        IOPMAssertionID id = 0;
        if (IOPMAssertionCreateWithName(kIOPMAssertionTypePreventUserIdleSystemSleep, kIOPMAssertionLevelOn,
                                        CFSTR("Another device is playing music from this computer"), &id) != kIOReturnSuccess)
            return;
        request_ = reinterpret_cast<void*>(static_cast<std::uintptr_t>(id));
    } else {
        IOPMAssertionRelease(static_cast<IOPMAssertionID>(reinterpret_cast<std::uintptr_t>(request_)));
        request_ = nullptr;
    }
#endif
    on_ = on;
}

}  // namespace lazy
