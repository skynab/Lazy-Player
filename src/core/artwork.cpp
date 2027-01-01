#include "core/artwork.h"

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_NO_STDIO
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_ONLY_BMP
#define STBI_ONLY_GIF
#define STB_IMAGE_RESIZE_IMPLEMENTATION
#define STB_IMAGE_RESIZE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#define STBI_WRITE_NO_STDIO
#ifdef _MSC_VER
#pragma warning(push, 0)
#pragma warning(disable : 4505)
#else
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#include <stb_image.h>
#include <stb_image_resize2.h>
#include <stb_image_write.h>
#ifndef _MSC_VER
#pragma GCC diagnostic pop
#endif

#include <algorithm>
#include <array>
#include <fstream>
#include <iterator>
#include <memory>
#include <set>

#include "core/guess.h"
#include "core/tags.h"
#include "core/text.h"

namespace lazy {
namespace {

constexpr int kSize = 600;
constexpr std::uintmax_t kLargestFile = 30 * 1024 * 1024;

std::optional<std::string> readImage(const std::filesystem::path& path) {
    std::error_code error;
    const auto size = std::filesystem::file_size(path, error);
    if (error || size == 0 || size > kLargestFile) return std::nullopt;
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}

// Lower is better; -1 means the name does not look like a cover.
int coverRank(const std::filesystem::path& path) {
    const auto ext = matchKey(toUtf8(path.extension()));
    if (ext != ".jpg" && ext != ".jpeg" && ext != ".png") return -1;
    const auto name = matchKey(toUtf8(path.stem()));
    static constexpr std::array<std::string_view, 4> exact = {"cover", "folder", "front", "album"};
    for (std::size_t i = 0; i < exact.size(); ++i)
        if (name == exact[i]) return static_cast<int>(i);
    if (name.starts_with("albumart")) return name.ends_with("small") ? 7 : 5;  // Windows Media Player
    if (name.find("front") != std::string::npos || name.find("cover") != std::string::npos) return 6;
    return -1;
}

}  // namespace

std::optional<std::string> makeThumbnail(const std::string& image) {
    const auto* data = reinterpret_cast<const stbi_uc*>(image.data());
    if (image.empty() || image.size() > kLargestFile) return std::nullopt;
    const int length = static_cast<int>(image.size());
    int width = 0, height = 0, channels = 0;
    if (!stbi_info_from_memory(data, length, &width, &height, &channels) || width < 1 ||
        height < 1 || width > 10000 || height > 10000)
        return std::nullopt;
    const std::unique_ptr<stbi_uc, void (*)(void*)> pixels(
        stbi_load_from_memory(data, length, &width, &height, &channels, 3), stbi_image_free);
    if (!pixels) return std::nullopt;

    const double scale = std::min(1.0, static_cast<double>(kSize) / std::max(width, height));
    const int w = std::max(1, static_cast<int>(width * scale));
    const int h = std::max(1, static_cast<int>(height * scale));
    std::vector<stbi_uc> small(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 3);
    if (!stbir_resize_uint8_srgb(pixels.get(), width, height, 0, small.data(), w, h, 0, STBIR_RGB))
        return std::nullopt;
    std::string jpeg;
    const auto append = [](void* out, void* bytes, int size) {
        static_cast<std::string*>(out)->append(static_cast<const char*>(bytes),
                                               static_cast<std::size_t>(size));
    };
    if (!stbi_write_jpg_to_func(append, &jpeg, w, h, 3, small.data(), 88)) return std::nullopt;
    return jpeg;
}

std::optional<std::string> findCover(const std::vector<std::filesystem::path>& tracks,
                                     bool lookInsideTracks) {
    if (lookInsideTracks)
        for (std::size_t i = 0; i < std::min<std::size_t>(tracks.size(), 3); ++i)
            if (const auto picture = readPicture(tracks[i]))
                if (auto cover = makeThumbnail(*picture)) return cover;

    std::set<std::filesystem::path> folders;
    for (const auto& track : tracks) {
        const auto folder = track.parent_path();
        folders.insert(folder);
        if (discFolder(toUtf8(folder.filename()))) folders.insert(folder.parent_path());
    }
    std::vector<std::pair<int, std::filesystem::path>> images;
    for (const auto& folder : folders) {
        std::error_code error;
        for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end;
             it.increment(error))
            if (const int rank = coverRank(it->path()); rank >= 0) images.emplace_back(rank, it->path());
    }
    std::ranges::sort(images);
    for (const auto& [rank, path] : images)
        if (const auto image = readImage(path))
            if (auto cover = makeThumbnail(*image)) return cover;
    return std::nullopt;
}

}  // namespace lazy
