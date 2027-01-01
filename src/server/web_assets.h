#pragma once
#include <cstddef>
#include <span>

namespace lazy {

struct WebAsset {
    const char* path;
    const unsigned char* data;
    std::size_t size;
};

// Files of the web interface, embedded at build time.
std::span<const WebAsset> webAssets();

}  // namespace lazy
