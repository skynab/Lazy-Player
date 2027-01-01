#pragma once
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace lazy {

// Notices new, changed and removed music, and calls "changed" once things are quiet again:
// three seconds after the last change, or every minute while a long copy goes on.
// Network drives do not always report changes; those need "Scan again".
class FolderWatcher {
public:
    explicit FolderWatcher(std::function<void()> changed);
    ~FolderWatcher();
    FolderWatcher(const FolderWatcher&) = delete;
    FolderWatcher& operator=(const FolderWatcher&) = delete;

    // Replaces the list. Folders that are not there now are left out.
    void watch(const std::vector<std::string>& folders);
    void stop();  // after this, "changed" is not called again

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace lazy
