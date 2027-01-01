#include <doctest/doctest.h>

#include "desktop/startup.h"

using namespace lazy;

#ifdef _WIN32
#include <windows.h>

// For throwaway computers only: this changes real settings of the person who runs it.
TEST_CASE("start with Windows can be turned on and off") {
    if (!GetEnvironmentVariableW(L"LAZY_TEST_STARTUP", nullptr, 0)) {
        MESSAGE("skipped; LAZY_TEST_STARTUP is not set");
        return;
    }
    REQUIRE(canStartWithSystem());
    REQUIRE_FALSE(startsWithSystem());
    REQUIRE(setStartWithSystem(true));
    CHECK(startsWithSystem());

    // Task Manager switches it off by writing this.
    const auto approved = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";
    const BYTE off[12] = {3};
    REQUIRE(RegSetKeyValueW(HKEY_CURRENT_USER, approved, L"Lazy Player", REG_BINARY, off, sizeof(off)) == ERROR_SUCCESS);
    CHECK_FALSE(startsWithSystem());
    CHECK(setStartWithSystem(true));
    CHECK(startsWithSystem());

    CHECK(setStartWithSystem(false));
    CHECK_FALSE(startsWithSystem());
    CHECK(setStartWithSystem(false));  // already off

    // An entry for another copy is not ours.
    const auto run = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    const wchar_t other[] = L"\"C:\\Other\\Lazy Player.exe\" --tray";
    REQUIRE(RegSetKeyValueW(HKEY_CURRENT_USER, run, L"Lazy Player", REG_SZ, other, sizeof(other)) == ERROR_SUCCESS);
    CHECK_FALSE(startsWithSystem());
    CHECK(setStartWithSystem(false));
}
#else
TEST_CASE("start with the system is only for Windows") {
    CHECK_FALSE(canStartWithSystem());
    CHECK_FALSE(setStartWithSystem(true));
}
#endif
