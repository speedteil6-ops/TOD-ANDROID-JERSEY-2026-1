#include "assets/dxt1_decoder.hpp"

#include <array>
#include <limits>
#include <vector>

namespace tod::assets {
namespace {

std::uint16_t read16(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>(
        p[0] | (std::uint16_t{p[1]} << 8));
}

std::uint32_t read32(const std::uint8_t* p) noexcept {
    return std::uint32_t{p[0]}
         | (std::uint32_t{p[1]} << 8)
         | (std::uint32_t{p[2]} << 16)
         | (std::uint32_t{p[3]} << 24);
}

std::array<std::uint8_t, 4> color565(
    std::uint16_t value) noexcept {
    const auto r = static_cast<std::uint8_t>((value >> 11) & 31U);
    const auto g = static_cast<std::uint8_t>((value >> 5) & 63U);
    const auto b = static_cast<std::uint8_t>(value & 31U);

    return {
        static_cast<std::uint8_t>((r << 3) | (r >> 2)),
        static_cast<std::uint8_t>((g << 2) | (g >> 4)),
        static_cast<std::uint8_t>((b << 3) | (b >> 2)),
        255
    };
}

} // namespace

bool decodeDxt1(
    const ByteSource& source,
    std::uint32_t width,
    std::uint32_t height,
    RgbaImage& output,
    ArchiveIssue& issue) noexcept {

    issue = {};
    output = {};

    if (!width || !height || width > 16384 || height > 16384) {
        issue = {"Invalid DXT1 dimensions", 0};
        return false;
    }

    const std::uint64_t blocksX = (std::uint64_t{width} + 3) / 4;
    const std::uint64_t blocksY = (std::uint64_t{height} + 3) / 4;

    const std::uint64_t blocks = blocksX * blocksY;
    const std::uint64_t expected = blocks * 8;
    const std::uint64_t pixelBytes =
        std::uint64_t{width} * height * 4;

    if (expected > std::numeric_limits<std::size_t>::max()
        || pixelBytes > std::numeric_limits<std::size_t>::max()
        || source.size() < expected) {
        issue = {"DXT1 payload is too small or dimensions overflow", 0};
        return false;
    }

    std::vector<std::uint8_t> compressed;

    try {
        compressed.resize(static_cast<std::size_t>(expected));
        output.width = width;
        output.height = height;
        output.pixels.resize(static_cast<std::size_t>(pixelBytes));
    } catch (...) {
        output = {};
        issue = {"Not enough memory for decoded DXT1 image", 0};
        return false;
    }

    if (!source.readAt(0, compressed.data(), compressed.size())) {
        output = {};
        issue = {"Could not read DXT1 payload", 0};
        return false;
    }

    std::size_t cursor = 0;

    for (std::uint32_t by = 0; by < height; by += 4) {
        for (std::uint32_t bx = 0; bx < width; bx += 4) {
            const auto* block = compressed.data() + cursor;
            cursor += 8;

            const auto c0 = read16(block);
            const auto c1 = read16(block + 2);
            const auto indices = read32(block + 4);

            std::array<std::array<std::uint8_t, 4>, 4> palette{};

            palette[0] = color565(c0);
            palette[1] = color565(c1);

            for (std::size_t channel = 0; channel < 3; ++channel) {
                if (c0 > c1) {
                    palette[2][channel] = static_cast<std::uint8_t>(
                        (2U * palette[0][channel]
                         + palette[1][channel]) / 3U);

                    palette[3][channel] = static_cast<std::uint8_t>(
                        (palette[0][channel]
                         + 2U * palette[1][channel]) / 3U);
                } else {
                    palette[2][channel] = static_cast<std::uint8_t>(
                        (palette[0][channel]
                         + palette[1][channel]) / 2U);

                    palette[3][channel] = 0;
                }
            }

            palette[2][3] = 255;
            palette[3][3] = c0 > c1 ? 255 : 0;

            for (std::uint32_t py = 0; py < 4; ++py) {
                for (std::uint32_t px = 0; px < 4; ++px) {
                    const std::uint32_t x = bx + px;
                    const std::uint32_t y = by + py;

                    if (x >= width || y >= height) {
                        continue;
                    }

                    const auto selector =
                        (indices >> (2U * (py * 4U + px))) & 3U;

                    const std::size_t destination =
                        (std::size_t{y} * width + x) * 4;

                    for (std::size_t channel = 0; channel < 4; ++channel) {
                        output.pixels[destination + channel] =
                            palette[selector][channel];
                    }
                }
            }
        }
    }

    return true;
}

} // namespace tod::assets
