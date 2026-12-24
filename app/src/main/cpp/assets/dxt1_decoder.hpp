#pragma once

#include "assets/game_data.hpp"

#include <cstdint>
#include <vector>

namespace tod::assets {

struct RgbaImage {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> pixels;
};

// Decodes a raw DXT1 block stream into top-to-bottom RGBA8 pixels.
bool decodeDxt1(const ByteSource& source, std::uint32_t width, std::uint32_t height,
                RgbaImage& output, ArchiveIssue& issue) noexcept;

} // namespace tod::assets
