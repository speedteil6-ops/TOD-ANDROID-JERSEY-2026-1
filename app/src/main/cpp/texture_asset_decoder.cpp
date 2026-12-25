#include "assets/texture_asset_decoder.hpp"
#include "assets/dxt1_decoder.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <vector>

namespace tod::assets {
namespace {

bool read32(const ByteSource& source, std::uint64_t offset,
            std::uint32_t& value) noexcept {
    std::array<std::uint8_t, 4> bytes{};
    if (!source.readAt(offset, bytes.data(), bytes.size())) return false;

    value = std::uint32_t{bytes[0]}
          | (std::uint32_t{bytes[1]} << 8)
          | (std::uint32_t{bytes[2]} << 16)
          | (std::uint32_t{bytes[3]} << 24);
    return true;
}

bool levelSize(std::uint32_t width, std::uint32_t height,
               std::uint32_t format, std::uint64_t& size) noexcept {
    const std::uint64_t w = width;
    const std::uint64_t h = height;

    if (format == 7 || (format >= 8 && format <= 11)) {
        const std::uint64_t blocksX = (w + 3) / 4;
        const std::uint64_t blocksY = (h + 3) / 4;
        const std::uint64_t blockBytes = format == 7 ? 8 : 16;

        if (blocksX > std::numeric_limits<std::uint64_t>::max() / blocksY)
            return false;
        const auto blocks = blocksX * blocksY;
        if (blocks > std::numeric_limits<std::uint64_t>::max() / blockBytes)
            return false;

        size = blocks * blockBytes;
        return true;
    }

    std::uint32_t bytesPerPixel = 4;
    switch (format) {
        case 0: bytesPerPixel = 3; break;
        case 1: bytesPerPixel = 4; break;
        case 2:
        case 3:
        case 4: bytesPerPixel = 2; break;
        case 5: bytesPerPixel = 1; break;
        default: break;
    }

    if (w > std::numeric_limits<std::uint64_t>::max() / h)
        return false;
    const auto pixels = w * h;
    if (pixels > std::numeric_limits<std::uint64_t>::max() / bytesPerPixel)
        return false;

    size = pixels * bytesPerPixel;
    return true;
}

bool payloadSizes(std::uint32_t width, std::uint32_t height,
                  std::uint32_t format, std::uint64_t& top,
                  std::uint64_t& full) noexcept {
    top = 0;
    full = 0;

    auto w = width;
    auto h = height;

    for (;;) {
        std::uint64_t level = 0;
        if (!levelSize(w, h, format, level)
            || full > std::numeric_limits<std::uint64_t>::max() - level)
            return false;

        if (w == width && h == height) top = level;
        full += level;

        if (w == 1 && h == 1) break;
        w = std::max(1U, w >> 1);
        h = std::max(1U, h >> 1);
    }

    return true;
}

} // namespace

bool resolveTexturePayload(
    const MainResources& resources,
    const MainAssetInfo& asset,
    std::size_t& nextPayloadIndex,
    std::size_t& payloadIndex,
    TextureAssetInfo& texture,
    ArchiveIssue& issue) {

    issue = {};
    texture = {};

    if (asset.type != MainAssetType::texture) {
        issue = {"Asset is not a texture", asset.infoOffset};
        return false;
    }

    auto info = resources.openInfo();
    if (!info || asset.infoOffset > info->size()
        || info->size() - asset.infoOffset < 0x2C) {
        issue = {"Texture metadata is outside MAIN info region", asset.infoOffset};
        return false;
    }

    std::uint32_t relative = 0;
    if (!read32(*info, asset.infoOffset + 0x28, relative)) {
        issue = {"Could not read GfxTexture pointer", asset.infoOffset + 0x28};
        return false;
    }

    const std::uint64_t gfxOffset =
        asset.infoOffset + 0x28 + static_cast<std::uint64_t>(relative);

    if (gfxOffset < asset.infoOffset || gfxOffset > info->size()
        || info->size() - gfxOffset < 0x20) {
        issue = {"GfxTexture pointer is outside MAIN info region", asset.infoOffset + 0x28};
        return false;
    }

    if (!read32(*info, gfxOffset + 0x14, texture.width)
        || !read32(*info, gfxOffset + 0x18, texture.height)
        || !read32(*info, gfxOffset + 0x1C, texture.format)) {
        issue = {"Could not read texture dimensions or format", gfxOffset};
        return false;
    }

    if (!texture.width || !texture.height
        || texture.width > 8192 || texture.height > 8192
        || texture.format > 11) {
        issue = {"Unsupported texture dimensions or format", gfxOffset};
        return false;
    }

    std::uint64_t topSize = 0;
    std::uint64_t fullSize = 0;
    if (!payloadSizes(texture.width, texture.height, texture.format,
                      topSize, fullSize)) {
        issue = {"Invalid texture payload size", gfxOffset};
        return false;
    }

    const auto* header = resources.header();
    if (!header) {
        issue = {"MAIN header is unavailable", 0};
        return false;
    }

    for (std::size_t i = nextPayloadIndex; i < header->fileCount; ++i) {
        const auto range = resources.payload(i);
        if (!range) {
            issue = {"Could not inspect MAIN payload", i};
            return false;
        }

        if (range->size == topSize || range->size == fullSize) {
            payloadIndex = i;
            nextPayloadIndex = i + 1;
            return true;
        }
    }

    issue = {"Matching texture payload was not found", asset.infoOffset};
    return false;
}

bool decodeTexturePayload(
    const MainResources& resources,
    std::size_t payloadIndex,
    const TextureAssetInfo& texture,
    RgbaImage& output,
    ArchiveIssue& issue) {

    issue = {};
    output = {};

    auto source = resources.openPayload(payloadIndex);
    if (!source) {
        issue = {"Could not open texture payload", payloadIndex};
        return false;
    }

    if (texture.format == 7) {
        return decodeDxt1(*source, texture.width, texture.height, output, issue);
    }

    if (texture.format != 1) {
        issue = {"Texture format is not supported by the RGBA decoder", texture.format};
        return false;
    }

    const std::uint64_t pixels =
        std::uint64_t{texture.width} * texture.height;
    if (pixels > std::numeric_limits<std::size_t>::max() / 4
        || source->size() < pixels * 4) {
        issue = {"A8R8G8B8 payload is too small", payloadIndex};
        return false;
    }

    try {
        output.width = texture.width;
        output.height = texture.height;
        output.pixels.resize(static_cast<std::size_t>(pixels * 4));
    } catch (...) {
        output = {};
        issue = {"Not enough memory for RGBA texture", payloadIndex};
        return false;
    }

    std::vector<std::uint8_t> bgra;
    try {
        bgra.resize(output.pixels.size());
    } catch (...) {
        output = {};
        issue = {"Not enough memory for texture conversion", payloadIndex};
        return false;
    }

    if (!source->readAt(0, bgra.data(), bgra.size())) {
        output = {};
        issue = {"Could not read A8R8G8B8 texture", payloadIndex};
        return false;
    }

    for (std::size_t i = 0; i < bgra.size(); i += 4) {
        output.pixels[i]     = bgra[i + 2];
        output.pixels[i + 1] = bgra[i + 1];
        output.pixels[i + 2] = bgra[i];
        output.pixels[i + 3] = bgra[i + 3];
    }

    return true;
}

} // namespace tod::assets
