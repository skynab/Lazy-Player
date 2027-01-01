#include "core/files.h"

#include <fstream>
#include <iterator>

namespace lazy {
namespace fs = std::filesystem;

std::string readFile(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

void writeFile(const fs::path& file, const std::string& text) {
    auto temporary = file;
    temporary += ".tmp";
    std::error_code ignored;
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        fs::permissions(temporary, fs::perms::owner_read | fs::perms::owner_write, ignored);
        if (!(out << text) || !out.flush()) return;
    }
    fs::rename(temporary, file, ignored);
}

}  // namespace lazy
