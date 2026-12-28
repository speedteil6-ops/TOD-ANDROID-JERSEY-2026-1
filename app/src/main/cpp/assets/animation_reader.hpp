#pragma once

#include "assets/game_data.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace tod::assets {

struct AnimationVec3 {
    float x = 0.0F;
    float y = 0.0F;
    float z = 0.0F;
};

struct AnimationQuat {
    float x = 0.0F;
    float y = 0.0F;
    float z = 0.0F;
    float w = 1.0F;
};

struct AnimationPositionKey {
    std::uint32_t frame = 0;
    AnimationVec3 value;
};

struct AnimationRotationKey {
    std::uint32_t frame = 0;
    AnimationQuat value;
};

struct AnimationTrack {
    std::string boneName;
    std::uint32_t flags = 0;
    std::vector<AnimationPositionKey> positions;
    std::vector<AnimationRotationKey> rotations;
};

struct AnimationResource {
    std::string name;
    float frameRate = 0.0F;
    std::uint32_t frameCount = 0;
    std::uint16_t positionTrackCount = 0;
    std::uint16_t rotationTrackCount = 0;
    std::vector<AnimationTrack> tracks;
};

class AnimationReader final {
public:
    // Read an AnimationAsset located at assetOffset inside a MAIN info buffer.
    bool read(
        const ByteSource& source,
        std::uint64_t assetOffset,
        std::string_view resourceName,
        AnimationResource& output,
        ArchiveIssue& issue
    ) const noexcept;

    // Convenience overload for a standalone AnimationAsset at offset zero.
    bool read(
        const ByteSource& source,
        std::string_view resourceName,
        AnimationResource& output,
        ArchiveIssue& issue
    ) const noexcept;
};

} // namespace tod::assets
