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
    bool read(
        const ByteSource& source,
        std::string_view resourceName,
        AnimationResource& output,
        ArchiveIssue& issue
    ) const noexcept;
};

} // namespace tod::assets#include "assets/animation_reader.hpp"
#include "assets/resource_pipeline.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <utility>

namespace tod::assets {
namespace {

constexpr std::uint64_t kHeaderMinimum = 0x64;
constexpr std::uint32_t kMaxFrames = 100000;
constexpr std::uint32_t kMaxTracks = 4096;
constexpr std::size_t kMaxBoneName = 256;

constexpr std::uint32_t kStaticBoneName = 0x4000;
constexpr std::uint32_t kStaticPosition = 0x1000;
constexpr std::uint32_t kStaticRotation = 0x2000;

constexpr const char* kBoneNames[] = {
    "GamePivot", "Bip", "Pelvis", "Spine", "Spine1",
    "Spine2", "Spine3", "Neck", "Head", "Chin",
    "ChinR", "ChinL", "Eyelid", "EyeBR", "EyeBL",
    "EyeR", "EyeL", "L Clavicle", "L UpperArm",
    "L Forearm", "L Hand", "L Finger0", "L Finger01",
    "L Finger1", "L Finger11", "L Finger2", "L Finger21",
    "L ForeTwist", "L ForeTwist1", "R Clavicle",
    "R UpperArm", "R Forearm", "R Hand", "R Finger0",
    "R Finger01", "R Finger1", "R Finger11", "R Finger2",
    "R Finger21", "R ForeTwist", "R ForeTwist1",
    "L Thigh", "L Calf", "L Foot", "L Toe0",
    "R Thigh", "R Calf", "R Foot", "R Toe0"
};

constexpr std::size_t kBoneNameCount =
    sizeof(kBoneNames) / sizeof(kBoneNames[0]);

bool fits(
    std::uint64_t size,
    std::uint64_t offset,
    std::uint64_t count
) noexcept {
    return offset <= size && count <= size - offset;
}

bool readI32(
    const BinaryReader& reader,
    std::uint64_t offset,
    std::int32_t& value
) noexcept {
    std::uint32_t bits = 0;

    if (!reader.readU32LE(offset, bits)) {
        return false;
    }

    std::memcpy(&value, &bits, sizeof(value));
    return true;
}

bool resolveRelative(
    const BinaryReader& reader,
    std::uint64_t field,
    std::uint64_t& target
) noexcept {
    std::int32_t relative = 0;

    if (!readI32(reader, field, relative)) {
        return false;
    }

    if ((relative & ~std::int32_t{3}) == 0) {
        target = 0;
        return true;
    }

    std::uint64_t absolute = 0;

    if (relative < 0) {
        const auto distance =
            static_cast<std::uint64_t>(
                -static_cast<std::int64_t>(relative)
            );

        if (distance > field) {
            return false;
        }

        absolute = field - distance;
    } else {
        const auto distance =
            static_cast<std::uint64_t>(relative);

        if (distance >
            std::numeric_limits<std::uint64_t>::max() - field) {
            return false;
        }

        absolute = field + distance;
    }

    target = absolute & ~std::uint64_t{3};

    return target < reader.size();
}

bool readTrackName(
    const BinaryReader& reader,
    std::uint64_t trackStart,
    std::uint64_t trackSize,
    std::uint32_t flags,
    std::string& name
) {
    const std::uint32_t nameIndex = flags & 0x0FFFU;

    if ((flags & kStaticBoneName) != 0) {
        if (nameIndex >= kBoneNameCount) {
            return false;
        }

        name = kBoneNames[nameIndex];
        return true;
    }

    if (nameIndex >= trackSize) {
        return false;
    }

    const std::uint64_t available =
        trackSize - nameIndex;

    const std::size_t maximum =
        static_cast<std::size_t>(
            std::min<std::uint64_t>(
                available,
                kMaxBoneName
            )
        );

    if (maximum == 0) {
        return false;
    }

    return reader.readCString(
        trackStart + nameIndex,
        maximum,
        name
    ) && !name.empty();
}

bool readPositionKey(
    const BinaryReader& reader,
    std::uint64_t trackStart,
    std::uint64_t trackSize,
    std::uint64_t wordOffset,
    AnimationVec3& value
) noexcept {
    if (wordOffset >
        std::numeric_limits<std::uint64_t>::max() / 4) {
        return false;
    }

    const std::uint64_t byteOffset = wordOffset * 4;

    if (!fits(trackSize, byteOffset, 12)) {
        return false;
    }

    const std::uint64_t absolute =
        trackStart + byteOffset;

    return reader.readF32LE(absolute, value.x)
        && reader.readF32LE(absolute + 4, value.y)
        && reader.readF32LE(absolute + 8, value.z)
        && std::isfinite(value.x)
        && std::isfinite(value.y)
        && std::isfinite(value.z);
}

bool readRotationKey(
    const BinaryReader& reader,
    std::uint64_t trackStart,
    std::uint64_t trackSize,
    std::uint64_t wordOffset,
    AnimationQuat& value
) noexcept {
    if (wordOffset >
        std::numeric_limits<std::uint64_t>::max() / 4) {
        return false;
    }

    const std::uint64_t byteOffset = wordOffset * 4;

    if (!fits(trackSize, byteOffset, 8)) {
        return false;
    }

    std::uint16_t raw[4]{};

    const std::uint64_t absolute =
        trackStart + byteOffset;

    for (std::size_t i = 0; i < 4; ++i) {
        if (!reader.readU16LE(
                absolute + i * 2,
                raw[i])) {
            return false;
        }
    }

    std::int16_t q[4]{};

    for (std::size_t i = 0; i < 4; ++i) {
        std::memcpy(&q[i], &raw[i], sizeof(q[i]));
    }

    // Kapow stores quaternion as W, X, Y, Z.
    // Axis correction follows the verified Noesis importer.
    value.x = -static_cast<float>(q[1]) / 32767.0F;
    value.y =  static_cast<float>(q[2]) / 32767.0F;
    value.z =  static_cast<float>(q[3]) / 32767.0F;
    value.w = -static_cast<float>(q[0]) / 32767.0F;

    const float lengthSquared =
        value.x * value.x +
        value.y * value.y +
        value.z * value.z +
        value.w * value.w;

    if (!std::isfinite(lengthSquared) ||
        lengthSquared < 1.0e-12F) {
        return false;
    }

    const float inverseLength =
        1.0F / std::sqrt(lengthSquared);

    value.x *= inverseLength;
    value.y *= inverseLength;
    value.z *= inverseLength;
    value.w *= inverseLength;

    return true;
}

} // namespace

bool AnimationReader::read(
    const ByteSource& source,
    std::string_view resourceName,
    AnimationResource& output,
    ArchiveIssue& issue
) const noexcept {
    issue = {};

    try {
        BinaryReader reader(source);

        if (reader.size() < kHeaderMinimum) {
            issue = {
                "Animation file is smaller than its header",
                0
            };
            return false;
        }

        std::uint32_t signature = 0;

        if (!reader.readU32LE(0, signature) ||
            signature != 9) {
            issue = {
                "Invalid Kapow animation signature",
                0
            };
            return false;
        }

        AnimationResource result;
        result.name.assign(
            resourceName.data(),
            resourceName.size()
        );

        if (!reader.readF32LE(0x20, result.frameRate) ||
            !std::isfinite(result.frameRate) ||
            result.frameRate <= 0.0F) {
            issue = {
                "Invalid animation frame rate",
                0x20
            };
            return false;
        }

        if (!reader.readU32LE(0x28, result.frameCount) ||
            result.frameCount == 0 ||
            result.frameCount > kMaxFrames) {
            issue = {
                "Invalid animation frame count",
                0x28
            };
            return false;
        }

        // Relative pointer field is at 0x5C.
        std::uint64_t trackStart = 0;

        if (!resolveRelative(reader, 0x5C, trackStart) ||
            trackStart == 0) {
            issue = {
                "Invalid animation track-data pointer",
                0x5C
            };
            return false;
        }

        std::uint32_t trackSizeWords = 0;

        if (!reader.readU32LE(
                0x60,
                trackSizeWords) ||
            !reader.readU16LE(
                0x64,
                result.positionTrackCount) ||
            !reader.readU16LE(
                0x66,
                result.rotationTrackCount)) {
            issue = {
                "Could not read animation track header",
                0x60
            };
            return false;
        }

        if (trackSizeWords == 0 ||
            trackSizeWords >
                std::numeric_limits<std::uint64_t>::max() / 4) {
            issue = {
                "Invalid animation track-data size",
                0x60
            };
            return false;
        }

        const std::uint64_t trackSize =
            static_cast<std::uint64_t>(
                trackSizeWords
            ) * 4;

        if (!fits(
                reader.size(),
                trackStart,
                trackSize)) {
            issue = {
                "Animation track data exceeds file bounds",
                trackStart
            };
            return false;
        }

        std::uint32_t trackCount = 0;

        if (!reader.readU32LE(
                trackStart,
                trackCount) ||
            trackCount > kMaxTracks) {
            issue = {
                "Invalid animation track count",
                trackStart
            };
            return false;
        }

        // Noesis layout:
        // position offset: trackStart + i*12 + 4
        // rotation offset: trackStart + i*12 + 8
        // flags:           trackStart + (i+1)*12
        //
        // Therefore the complete table needs 4 + 12*count bytes.
        const std::uint64_t descriptorBytes =
            4ULL + static_cast<std::uint64_t>(
                trackCount
            ) * 12ULL;

        if (!fits(
                trackSize,
                0,
                descriptorBytes)) {
            issue = {
                "Animation descriptor table exceeds track data",
                trackStart
            };
            return false;
        }

        result.tracks.reserve(trackCount);

        for (std::uint32_t i = 0;
             i < trackCount;
             ++i) {

            const std::uint64_t positionField =
                trackStart + 4ULL +
                static_cast<std::uint64_t>(i) * 12ULL;

            const std::uint64_t rotationField =
                positionField + 4ULL;

            const std::uint64_t flagsField =
                trackStart + 12ULL +
                static_cast<std::uint64_t>(i) * 12ULL;

            std::uint32_t positionOffset = 0;
            std::uint32_t rotationOffset = 0;
            std::uint32_t flags = 0;

            if (!reader.readU32LE(
                    positionField,
                    positionOffset) ||
                !reader.readU32LE(
                    rotationField,
                    rotationOffset) ||
                !reader.readU32LE(
                    flagsField,
                    flags)) {
                issue = {
                    "Could not read animation track descriptor",
                    positionField
                };
                return false;
            }

            positionOffset &= 0x00FFFFFFU;
            rotationOffset &= 0x00FFFFFFU;

            AnimationTrack track;
            track.flags = flags;

            if (!readTrackName(
                    reader,
                    trackStart,
                    trackSize,
                    flags,
                    track.boneName)) {
                issue = {
                    "Invalid animation bone name",
                    flagsField
                };
                return false;
            }

            if (positionOffset != 0) {
                track.positions.reserve(
                    result.frameCount
                );

                for (std::uint32_t frame = 0;
                     frame < result.frameCount;
                     ++frame) {

                    std::uint64_t wordOffset =
                        positionOffset;

                    if ((flags & kStaticPosition) == 0) {
                        const std::uint64_t advance =
                            static_cast<std::uint64_t>(
                                frame
                            ) *
                            result.positionTrackCount *
                            3ULL;

                        if (advance >
                            std::numeric_limits<std::uint64_t>::max()
                                - wordOffset) {
                            issue = {
                                "Animation position offset overflow",
                                positionField
                            };
                            return false;
                        }

                        wordOffset += advance;
                    }

                    AnimationPositionKey key;
                    key.frame = frame;

                    if (!readPositionKey(
                            reader,
                            trackStart,
                            trackSize,
                            wordOffset,
                            key.value)) {
                        issue = {
                            "Invalid animation position key",
                            trackStart + wordOffset * 4
                        };
                        return false;
                    }

                    // Kapow X-axis correction.
                    key.value.x = -key.value.x;

                    track.positions.push_back(key);
                }
            }

            if (rotationOffset != 0) {
                track.rotations.reserve(
                    result.frameCount
                );

                for (std::uint32_t frame = 0;
                     frame < result.frameCount;
                     ++frame) {

                    std::uint64_t wordOffset =
                        rotationOffset;

                    if ((flags & kStaticRotation) == 0) {
                        const std::uint64_t advance =
                            static_cast<std::uint64_t>(
                                frame
                            ) *
                            result.rotationTrackCount *
                            2ULL;

                        if (advance >
                            std::numeric_limits<std::uint64_t>::max()
                                - wordOffset) {
                            issue = {
                                "Animation rotation offset overflow",
                                rotationField
                            };
                            return false;
                        }

                        wordOffset += advance;
                    }

                    AnimationRotationKey key;
                    key.frame = frame;

                    if (!readRotationKey(
                            reader,
                            trackStart,
                            trackSize,
                            wordOffset,
                            key.value)) {
                        issue = {
                            "Invalid animation rotation key",
                            trackStart + wordOffset * 4
                        };
                        return false;
                    }

                    track.rotations.push_back(key);
                }
            }

            if (!track.positions.empty() ||
                !track.rotations.empty()) {
                result.tracks.push_back(
                    std::move(track)
                );
            }
        }

        output = std::move(result);
        return true;

    } catch (const std::bad_alloc&) {
        issue = {
            "Not enough memory to read animation",
            0
        };
        return false;
    } catch (...) {
        issue = {
            "Unexpected error while reading animation",
            0
        };
        return false;
    }
}

} // namespace tod::assets
