#pragma once

#include "assets/dxt1_decoder.hpp"

#include <cstddef>
#include <cstdint>

namespace tod::assets {

struct TextureAssetInfo {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t format = 0;
};

// Finds the payload corresponding to a texture descriptor.
// Payload matching follows the sequential size-matching scheme
// observed in the original MAIN resource archive.
bool resolveTexturePayload(
    const MainResources& resources,
    const MainAssetInfo& asset,
    std::size_t& nextPayloadIndex,
    std::size_t& payloadIndex,
    TextureAssetInfo& texture,
    ArchiveIssue& issue);

bool decodeTexturePayload(
    const MainResources& resources,
    std::size_t payloadIndex,
    const TextureAssetInfo& texture,
    RgbaImage& output,
    ArchiveIssue& issue);

} // namespace tod::assets
