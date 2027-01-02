#include "core/files.h"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <vector>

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

bool sameContents(const fs::path& a, const fs::path& b, bool quick) {
    std::error_code error;
    const auto size = fs::file_size(a, error);
    if (error || fs::file_size(b, error) != size || error) return false;
    std::ifstream one(a, std::ios::binary), two(b, std::ios::binary);
    constexpr std::size_t kPart = 256 * 1024;
    std::vector<char> x(kPart), y(kPart);
    const auto samePart = [&] {
        one.read(x.data(), static_cast<std::streamsize>(kPart));
        two.read(y.data(), static_cast<std::streamsize>(kPart));
        return one.gcount() == two.gcount() && std::equal(x.begin(), x.begin() + one.gcount(), y.begin());
    };
    if (!one || !two) return false;
    if (quick && size > 3 * kPart) {
        for (const auto at : {std::uintmax_t{0}, size / 2, size - kPart}) {
            one.seekg(static_cast<std::streamoff>(at));
            two.seekg(static_cast<std::streamoff>(at));
            if (!samePart() || !one || !two) return false;
        }
        return true;
    }
    std::uintmax_t compared = 0;
    while (compared < size) {
        if (!samePart() || one.gcount() == 0) return false;
        compared += static_cast<std::uintmax_t>(one.gcount());
    }
    return true;
}

std::string numbered(const std::string& stem, int n) { return n < 2 ? stem : stem + " (" + std::to_string(n) + ")"; }

}  // namespace lazy
