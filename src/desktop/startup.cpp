#include "desktop/startup.h"

#ifdef _WIN32
#include <windows.h>

#include <filesystem>
#include <string>
#endif

namespace lazy {

#ifdef _WIN32
namespace {

// The uninstaller and the installer know these names too; see packaging/windows/installer.nsi.
constexpr const wchar_t* kRun = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr const wchar_t* kName = L"Lazy Player";
// Where Task Manager and Settings note that an entry is switched off.
constexpr const wchar_t* kApproved = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";

// The program beside this one that opens no console window.
std::wstring command() {
    std::wstring path(32768, L'\0');
    path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
    if (path.empty()) return {};
    const auto program = std::filesystem::path(path).parent_path() / L"Lazy Player.exe";
    std::error_code error;
    if (!std::filesystem::is_regular_file(program, error)) return {};
    return L"\"" + program.wstring() + L"\" --tray";
}

}  // namespace

bool canStartWithSystem() { return !command().empty(); }

bool startsWithSystem() {
    std::wstring value(32768, L'\0');
    auto size = static_cast<DWORD>(value.size() * sizeof(wchar_t));
    if (RegGetValueW(HKEY_CURRENT_USER, kRun, kName, RRF_RT_REG_SZ, nullptr, value.data(), &size) != ERROR_SUCCESS)
        return false;
    // Another copy of the program may have asked for itself to be started.
    if (_wcsicmp(value.c_str(), command().c_str()) != 0) return false;
    BYTE approved[12] = {};
    size = sizeof(approved);
    return RegGetValueW(HKEY_CURRENT_USER, kApproved, kName, RRF_RT_REG_BINARY, nullptr, approved, &size) !=
               ERROR_SUCCESS ||
           (approved[0] & 1) == 0;  // odd numbers mean "off"
}

bool setStartWithSystem(bool on) {
    if (!on) {
        const auto result = RegDeleteKeyValueW(HKEY_CURRENT_USER, kRun, kName);
        RegDeleteKeyValueW(HKEY_CURRENT_USER, kApproved, kName);
        return result == ERROR_SUCCESS || result == ERROR_FILE_NOT_FOUND;
    }
    const auto value = command();
    if (value.empty()) return false;
    RegDeleteKeyValueW(HKEY_CURRENT_USER, kApproved, kName);  // forget an earlier "off"
    return RegSetKeyValueW(HKEY_CURRENT_USER, kRun, kName, REG_SZ, value.c_str(),
                           static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

#else
bool canStartWithSystem() { return false; }
bool startsWithSystem() { return false; }
bool setStartWithSystem(bool) { return false; }
#endif

}  // namespace lazy
