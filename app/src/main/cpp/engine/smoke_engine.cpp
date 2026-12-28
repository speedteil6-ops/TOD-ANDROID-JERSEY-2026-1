#include "engine/engine.hpp"
#include "assets/model_reader.hpp"
#include "assets/animation_reader.hpp"
#include "assets/texture_asset_decoder.hpp"
#include "engine/gles_mesh_buffer.hpp"
#include "engine/bink_video_engine.hpp"

#include <GLES3/gl3.h>
#include <android/log.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

namespace tod {
#define graphicsError_ graphicsStatus_

namespace {

constexpr char kTag[] = "TodModelPreview";

void clearPendingGlErrors() noexcept {
    // GL_CONTEXT_LOST may be reported repeatedly until the context is restored.
    // Bound the drain so a lost context can never trap the render thread here.
    for (unsigned int i = 0; i < 16; ++i) {
        if (glGetError() == GL_NO_ERROR) break;
    }
}

struct Vec3 {
    float x = 0.0F;
    float y = 0.0F;
    float z = 0.0F;
};

Vec3 add(Vec3 a, Vec3 b) noexcept {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

Vec3 sub(Vec3 a, Vec3 b) noexcept {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

Vec3 mul(Vec3 a, float s) noexcept {
    return {a.x * s, a.y * s, a.z * s};
}

float dot(Vec3 a, Vec3 b) noexcept {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

Vec3 cross(Vec3 a, Vec3 b) noexcept {
    return {
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x
    };
}

Vec3 normalize(Vec3 v) noexcept {
    const float length = std::sqrt(dot(v, v));
    if (!std::isfinite(length) || length < 0.000001F) {
        return {0.0F, 0.0F, 1.0F};
    }
    return mul(v, 1.0F / length);
}

struct Quat {
    float x = 0.0F;
    float y = 0.0F;
    float z = 0.0F;
    float w = 1.0F;
};

Quat normalize(Quat q) noexcept {
    const float length = std::sqrt(
        q.x * q.x + q.y * q.y +
        q.z * q.z + q.w * q.w);

    if (!std::isfinite(length) || length < 0.000001F) {
        return {};
    }

    const float inv = 1.0F / length;
    return {
        q.x * inv, q.y * inv, q.z * inv, q.w * inv
    };
}

Quat multiply(Quat a, Quat b) noexcept {
    return normalize({
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z
    });
}

Vec3 rotate(Quat q, Vec3 v) noexcept {
    q = normalize(q);
    const Vec3 u{q.x, q.y, q.z};
    const Vec3 t = mul(cross(u, v), 2.0F);
    return add(v, add(mul(t, q.w), cross(u, t)));
}

Quat conjugate(Quat q) noexcept {
    return {-q.x, -q.y, -q.z, q.w};
}

std::string lowerText(std::string value);

Quat axisAngle(Vec3 axis, float radians) noexcept {
    axis = normalize(axis);
    const float half = radians * 0.5F;
    const float sine = std::sin(half);
    return normalize({axis.x * sine, axis.y * sine,
                      axis.z * sine, std::cos(half)});
}

enum class ProceduralJoint { none, arm, forearm, hand, leg, head, torso };

ProceduralJoint proceduralJointForName(const std::string& rawName) {
    const std::string name = lowerText(rawName);
    if (name.find("forearm") != std::string::npos) return ProceduralJoint::forearm;
    if (name.find("upperarm") != std::string::npos ||
        name.find("clavicle") != std::string::npos ||
        name.find("shoulder") != std::string::npos ||
        name.find("arm") != std::string::npos) return ProceduralJoint::arm;
    if (name.find("hand") != std::string::npos ||
        name.find("wrist") != std::string::npos ||
        name.find("finger") != std::string::npos) return ProceduralJoint::hand;
    if (name.find("thigh") != std::string::npos ||
        name.find("calf") != std::string::npos ||
        name.find("shin") != std::string::npos ||
        name.find("leg") != std::string::npos ||
        name.find("foot") != std::string::npos ||
        name.find("toe") != std::string::npos) return ProceduralJoint::leg;
    if (name.find("head") != std::string::npos ||
        name.find("neck") != std::string::npos) return ProceduralJoint::head;
    if (name.find("spine") != std::string::npos ||
        name.find("torso") != std::string::npos ||
        name.find("chest") != std::string::npos ||
        name.find("pelvis") != std::string::npos) return ProceduralJoint::torso;
    return ProceduralJoint::none;
}

struct Transform {
    Quat rotation;
    Vec3 position;
};

Transform combine(
    const Transform& parent,
    const Transform& local) noexcept {
    return {
        multiply(parent.rotation, local.rotation),
        add(parent.position, rotate(parent.rotation, local.position))
    };
}

Vec3 transformPoint(const Transform& transform, Vec3 point) noexcept {
    return add(rotate(transform.rotation, point), transform.position);
}

Transform inverseTransform(const Transform& transform) noexcept {
    const Quat inverseRotation = conjugate(normalize(transform.rotation));
    return {
        inverseRotation,
        rotate(inverseRotation, mul(transform.position, -1.0F))
    };
}

struct CpuVertex {
    Vec3 position;
    Vec3 normal;
    float uv[2]{};
};

struct CpuMesh {
    std::vector<CpuVertex> vertices;
    std::vector<std::uint16_t> indices;
    std::vector<assets::ModelSkinWeights> skin;
    assets::ModelPrimitive primitive =
        assets::ModelPrimitive::triangleList;
    std::uint32_t pivotIndex = 0;
    std::int32_t textureIndex = -1;
    bool skinned = false;
};

struct GpuVertex {
    float position[3];
    float normal[3];
    float uv[2];
};

struct GpuMesh {
    GlesMeshBuffer geometry;
    GLuint texture = 0;
    std::int32_t textureIndex = -1;
    std::vector<GpuVertex> dynamicVertices;
};

std::string textureKey(std::string value) {
    std::replace(value.begin(), value.end(), '\\', '/');

    const auto slash = value.find_last_of('/');
    if (slash != std::string::npos) {
        value.erase(0, slash + 1);
    }

    for (char& c : value) {
        c = static_cast<char>(
            std::tolower(static_cast<unsigned char>(c)));
    }

    const auto dot = value.find_last_of('.');
    if (dot != std::string::npos) {
        value.erase(dot);
    }

    return value;
}

std::string lowerText(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
        [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return value;
}

class ByteSourceSlice final : public assets::ByteSource {
public:
    ByteSourceSlice(const assets::ByteSource& source, std::uint64_t base) noexcept
        : source_(source), base_(base),
          size_(base <= source.size() ? source.size() - base : 0) {}

    std::uint64_t size() const noexcept override { return size_; }

    bool readAt(std::uint64_t offset, void* destination,
                std::size_t count) const noexcept override {
        if (offset > size_ || count > size_ - offset
            || (count != 0 && destination == nullptr)) {
            return false;
        }
        return count == 0 || source_.readAt(base_ + offset, destination, count);
    }

private:
    const assets::ByteSource& source_;
    std::uint64_t base_ = 0;
    std::uint64_t size_ = 0;
};

std::size_t animationBoneCoverage(
    const std::vector<assets::ModelPivot>& pivots,
    const assets::AnimationResource& animation) {

    std::unordered_set<std::string> trackNames;
    trackNames.reserve(animation.tracks.size());
    for (const auto& track : animation.tracks) {
        if (!track.boneName.empty()) {
            trackNames.insert(lowerText(track.boneName));
        }
    }

    std::size_t matched = 0;
    for (const auto& pivot : pivots) {
        if (!pivot.name.empty() && trackNames.count(lowerText(pivot.name)) != 0) {
            ++matched;
        }
    }
    return matched;
}

// Count tracks whose sampled keys actually change. A clip with duplicated
// keys (such as a two-frame static "idle pose") is not a playable animation.
std::size_t animationMovingTrackCount(
    const assets::AnimationResource& animation) noexcept {
    std::size_t movingTracks = 0;
    for (const auto& track : animation.tracks) {
        bool moving = false;
        for (std::size_t i = 1; i < track.positions.size() && !moving; ++i) {
            const auto& a = track.positions[i - 1].value;
            const auto& b = track.positions[i].value;
            const float dx = b.x - a.x;
            const float dy = b.y - a.y;
            const float dz = b.z - a.z;
            moving = dx * dx + dy * dy + dz * dz > 1.0e-8F;
        }
        for (std::size_t i = 1; i < track.rotations.size() && !moving; ++i) {
            const auto& a = track.rotations[i - 1].value;
            const auto& b = track.rotations[i].value;
            const float dot = std::fabs(
                a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w);
            moving = 1.0F - std::min(1.0F, dot) > 1.0e-5F;
        }
        if (moving) ++movingTracks;
    }
    return movingTracks;
}

int animationNamePreference(std::string_view rawName) {
    const std::string name = lowerText(std::string(rawName));
    int score = 0;
    if (name.find("idle") != std::string::npos) score += 100;
    if (name.find("relax") != std::string::npos) score += 25;
    if (name.find("stand") != std::string::npos) score += 20;
    if (name.find("breath") != std::string::npos) score += 15;
    if (name.find("crouch") != std::string::npos) score -= 100;
    if (name.find("duck") != std::string::npos) score -= 80;
    if (name.find("kneel") != std::string::npos) score -= 80;
    if (name.find("sit") != std::string::npos) score -= 70;
    if (name.find("walk") != std::string::npos) score -= 20;
    if (name.find("run") != std::string::npos) score -= 20;
    if (name.find("jump") != std::string::npos) score -= 20;
    if (name.find("attack") != std::string::npos) score -= 30;
    return score;
}

bool loadSharedAnimation(
    const assets::GameData& data,
    const assets::NazArchive& archive,
    const std::vector<assets::ModelPivot>& pivots,
    assets::AnimationResource& output,
    std::string& diagnostics,
    const std::function<void(const char*)>& progress,
    const std::atomic<bool>* stopRequested) noexcept {

    diagnostics.clear();
    output = {};
    try {
        assets::AnimationReader reader;
        assets::AnimationResource best;
        std::string bestName;
        std::size_t bestCoverage = 0;
        std::size_t bestMovingTracks = 0;
        int bestNamePreference = std::numeric_limits<int>::min();
        std::size_t staticOnlyCandidates = 0;
        std::string candidateInventory;
        std::size_t inventoriedCandidates = 0;
        std::size_t mainFiles = 0;
        std::size_t animationDescriptors = 0;
        std::size_t decodedAnimations = 0;
        std::size_t parseFailures = 0;
        std::string firstFailure;
        std::string firstFailureAsset;
        std::uint64_t firstFailureOffset = 0;
        std::string bestTrackNames;
        const std::size_t namedPivotCount = static_cast<std::size_t>(
            std::count_if(pivots.begin(), pivots.end(),
                [](const assets::ModelPivot& pivot) {
                    return !pivot.name.empty();
                }));

        // AnimationAsset records live in the MAIN info buffer itself.
        // Their keyframe block is addressed by the record's +0x5C self-relative
        // pointer; it is not a standalone payload in the MAIN data table.
        std::size_t scannedMains = 0;
        for (const auto& entry : archive.entries()) {
            if (stopRequested && stopRequested->load(std::memory_order_relaxed)) {
                diagnostics = "Animation scan cancelled";
                return false;
            }
            const std::string path = lowerText(entry.path);
            if (path.size() < 5
                || path.compare(path.size() - 5, 5, ".main") != 0) {
                continue;
            }
            ++mainFiles;
            ++scannedMains;
            if (progress && (scannedMains == 1 || scannedMains % 16 == 0)) {
                progress("ANIMATION_SCAN_MAIN");
            }
            if (progress) progress("ANIMATION_MAIN_DECODE_BEGIN");
            auto main = data.loadMain(archive, entry.path);
            if (progress) progress(main.value ? "ANIMATION_MAIN_DECODE_OK" : "ANIMATION_MAIN_DECODE_FAILED");
            if (!main.value) continue;
            assets::ArchiveIssue indexIssue{};
            if (progress) progress("ANIMATION_DESCRIPTOR_INDEX_BEGIN");
            auto descriptors = main.value->indexPcDescriptors(indexIssue);
            if (progress) progress(descriptors ? "ANIMATION_DESCRIPTOR_INDEX_OK" : "ANIMATION_DESCRIPTOR_INDEX_FAILED");
            if (!descriptors) continue;
            if (progress) progress("ANIMATION_INFO_OPEN_BEGIN");
            auto info = main.value->openInfo();
            if (progress) progress(info ? "ANIMATION_INFO_OPEN_OK" : "ANIMATION_INFO_OPEN_FAILED");
            if (!info) continue;

            std::size_t scannedAnimationAssets = 0;
            for (const auto& asset : *descriptors) {
                if (stopRequested && stopRequested->load(std::memory_order_relaxed)) {
                    diagnostics = "Animation scan cancelled";
                    return false;
                }
                if (asset.type != assets::MainAssetType::animation) continue;
                ++animationDescriptors;
                ++scannedAnimationAssets;
                if (progress && (scannedAnimationAssets == 1 || scannedAnimationAssets % 8 == 0)) {
                    progress("ANIMATION_RESOURCE_DECODE_BEGIN");
                }
                assets::AnimationResource candidate;
                assets::ArchiveIssue readIssue{};
                if (!reader.read(*info, asset.infoOffset,
                                 asset.name, candidate, readIssue)) {
                    if (progress) progress("ANIMATION_RESOURCE_DECODE_REJECTED");
                    ++parseFailures;
                    if (firstFailure.empty()) {
                        firstFailure = readIssue.message
                            ? readIssue.message : "unknown animation parse error";
                        firstFailureAsset = asset.name;
                        firstFailureOffset = readIssue.offset;
                    }
                    continue;
                }

                ++decodedAnimations;
                if (progress && (decodedAnimations == 1 || decodedAnimations % 8 == 0)) {
                    progress("ANIMATION_RESOURCE_DECODE_OK");
                }
                const std::size_t coverage =
                    animationBoneCoverage(pivots, candidate);
                const std::size_t movingTracks =
                    animationMovingTrackCount(candidate);
                const int namePreference =
                    animationNamePreference(asset.name);
                if (inventoriedCandidates < 16) {
                    if (!candidateInventory.empty()) candidateInventory += " | ";
                    candidateInventory += asset.name;
                    candidateInventory += " [bones=";
                    candidateInventory += std::to_string(coverage);
                    candidateInventory += "/";
                    candidateInventory += std::to_string(namedPivotCount);
                    candidateInventory += ", movingTracks=";
                    candidateInventory += std::to_string(movingTracks);
                    candidateInventory += ", frames=";
                    candidateInventory += std::to_string(candidate.frameCount);
                    candidateInventory += ", nameScore=";
                    candidateInventory += std::to_string(namePreference);
                    candidateInventory += "]";
                    ++inventoriedCandidates;
                }

                // A filename preference must never make a static pose playable.
                if (movingTracks == 0) {
                    ++staticOnlyCandidates;
                    continue;
                }

                if (coverage > bestCoverage
                    || (coverage == bestCoverage
                        && namePreference > bestNamePreference)
                    || (coverage == bestCoverage
                        && namePreference == bestNamePreference
                        && movingTracks > bestMovingTracks)
                    || (coverage == bestCoverage
                        && namePreference == bestNamePreference
                        && movingTracks == bestMovingTracks
                        && candidate.frameCount > best.frameCount)) {
                    bestCoverage = coverage;
                    bestMovingTracks = movingTracks;
                    bestNamePreference = namePreference;
                    bestName = asset.name;
                    bestTrackNames.clear();
                    for (std::size_t i = 0;
                         i < candidate.tracks.size() && i < 24; ++i) {
                        if (!bestTrackNames.empty()) bestTrackNames += ", ";
                        bestTrackNames += candidate.tracks[i].boneName;
                    }
                    best = std::move(candidate);
                }
                if (namedPivotCount > 0 && coverage == namedPivotCount
                    && progress) {
                    progress("ANIMATION_SCAN_FULL_BONE_MATCH");
                }
                if (decodedAnimations % 8 == 0) std::this_thread::yield();
            }
        }

        if (progress) progress("ANIMATION_SCAN_COMPLETE");
        std::ostringstream report;
        report << "Animation records: " << animationDescriptors
               << "\nDecoded: " << decodedAnimations
               << "\nRejected: " << parseFailures;
        report << "\nStatic-only clips rejected: " << staticOnlyCandidates;
        if (best.frameCount == 0 || bestCoverage < 4) {
            report << "\nNo sufficiently mapped original moving animation clip."
                   << "\nBest match: "
                   << (bestName.empty() ? "none" : bestName)
                   << "\nBest frames: " << best.frameCount
                   << "\nBest matched bones: " << bestCoverage
                   << "\nBest moving tracks: " << bestMovingTracks
                   << "\nBest channel names: "
                   << (bestTrackNames.empty() ? "none" : bestTrackNames);
            if (!firstFailure.empty()) {
                report << "\nFirst parse error: " << firstFailure
                       << " | " << firstFailureAsset
                       << " | info offset 0x" << std::hex
                       << firstFailureOffset << std::dec;
            }
            report << "\nModel bone names:";
            for (std::size_t i = 0; i < pivots.size(); ++i) {
                report << (i == 0 ? " " : " | ") << pivots[i].name;
            }
            report << "\nMAIN files: " << mainFiles;
            diagnostics = report.str();
            return false;
        }

        output = std::move(best);
        report << "\nSelected moving tracks: " << bestMovingTracks
               << "\nClip: " << bestName
               << "\nFrame rate: " << output.frameRate
               << "\nFrames: " << output.frameCount
               << "\nChannels: " << output.tracks.size()
               << "\nMapped bones: " << bestCoverage
               << "/" << namedPivotCount
               << "\nChannel names: " << bestTrackNames
               << "\nName preference: " << bestNamePreference
               << "\nFirst-frame key samples:";
        for (std::size_t i = 0; i < output.tracks.size() && i < 8; ++i) {
            const auto& track = output.tracks[i];
            report << "\n  " << track.boneName;
            if (!track.positions.empty()) {
                const auto& p = track.positions.front().value;
                report << " pos=(" << p.x << "," << p.y << "," << p.z << ")";
            }
            if (!track.rotations.empty()) {
                const auto& q = track.rotations.front().value;
                report << " rot=(" << q.x << "," << q.y << "," << q.z << "," << q.w << ")";
            }
        }
        report << "\nKeyframe motion samples (frame 0 / midpoint / last):";
        for (std::size_t i = 0; i < output.tracks.size() && i < 12; ++i) {
            const auto& track = output.tracks[i];
            report << "\n  " << track.boneName
                   << " posKeys=" << track.positions.size()
                   << " rotKeys=" << track.rotations.size();
            for (std::size_t sample = 0; sample < 3; ++sample) {
                const std::size_t frame = sample == 0 ? 0
                    : (sample == 1
                        ? static_cast<std::size_t>(output.frameCount / 2U)
                        : static_cast<std::size_t>(output.frameCount - 1U));
                report << " | f" << frame;
                if (!track.positions.empty()) {
                    const auto& p = track.positions[
                        std::min(frame, track.positions.size() - 1U)].value;
                    report << " p=(" << p.x << "," << p.y << "," << p.z << ")";
                }
                if (!track.rotations.empty()) {
                    const auto& q = track.rotations[
                        std::min(frame, track.rotations.size() - 1U)].value;
                    report << " q=(" << q.x << "," << q.y << "," << q.z
                           << "," << q.w << ")";
                }
            }
        }
        report << "\nMAIN files: " << mainFiles
               << "\nCandidates (first 16 decoded): "
               << (candidateInventory.empty() ? "none" : candidateInventory);
        diagnostics = report.str();
        return true;
    } catch (...) {
        diagnostics = "Unexpected error while scanning MAIN animation info records";
        return false;
    }
}

bool buildWorldTransforms(
    const std::vector<assets::ModelPivot>& pivots,
    const std::vector<Transform>& local,
    std::vector<Transform>& world) {

    const std::size_t count = pivots.size();
    if (local.size() != count) return false;
    world.resize(count);
    std::vector<std::uint8_t> state(count, 0);

    std::function<bool(std::size_t)> visit =
        [&](std::size_t index) -> bool {
            if (index >= count) return false;
            if (state[index] == 2) return true;
            if (state[index] == 1) return false;

            state[index] = 1;
            const auto parentIndex = pivots[index].parentIndex;
            if (parentIndex >= 0) {
                const auto parent = static_cast<std::size_t>(parentIndex);
                if (parent >= count || !visit(parent)) return false;
                world[index] = combine(world[parent], local[index]);
            } else {
                world[index] = local[index];
            }
            state[index] = 2;
            return true;
        };

    for (std::size_t i = 0; i < count; ++i) {
        if (!visit(i)) return false;
    }
    return true;
}

bool buildBindPose(
    const std::vector<assets::ModelPivot>& pivots,
    std::vector<Transform>& local,
    std::vector<Transform>& world) {

    local.resize(pivots.size());
    for (std::size_t i = 0; i < pivots.size(); ++i) {
        const auto& pivot = pivots[i];
        local[i].position = {
            pivot.position[0], pivot.position[1], pivot.position[2]
        };
        // Kapow's stored bone rotations use the transposed convention.
        local[i].rotation = normalize(conjugate({
            pivot.rotation[0], pivot.rotation[1],
            pivot.rotation[2], pivot.rotation[3]
        }));
    }
    return buildWorldTransforms(pivots, local, world);
}

bool prepareGeometry(
    const assets::ModelResource& model,
    std::vector<CpuMesh>& output,
    Vec3& modelCenter,
    Vec3& modelExtent,
    std::vector<Vec3>& meshExtents,
    float& modelScale) {

    if (model.pivots.empty() || model.meshes.empty()) return false;

    std::vector<Transform> bindLocal;
    std::vector<Transform> bindWorld;
    if (!buildBindPose(model.pivots, bindLocal, bindWorld)) return false;

    bool hasLodZero = false;
    for (const auto& source : model.meshes) {
        if (!source.vertices.empty() && source.lodLevel == 0) {
            hasLodZero = true;
            break;
        }
    }

    Vec3 minimum{
        std::numeric_limits<float>::max(),
        std::numeric_limits<float>::max(),
        std::numeric_limits<float>::max()
    };
    Vec3 maximum{
        -std::numeric_limits<float>::max(),
        -std::numeric_limits<float>::max(),
        -std::numeric_limits<float>::max()
    };

    output.clear();
    meshExtents.clear();
    for (const auto& source : model.meshes) {
        if (source.vertices.empty()) continue;
        if (hasLodZero && source.lodLevel != 0) continue;
        if (source.pivotIndex >= bindWorld.size()) return false;

        CpuMesh mesh;
        mesh.primitive = source.primitive;
        mesh.indices = source.indices;
        mesh.textureIndex = source.textureIndex;
        mesh.pivotIndex = source.pivotIndex;
        mesh.skinned = source.skinned
            && source.skin.size() == source.vertices.size();
        if (mesh.skinned) mesh.skin = source.skin;
        mesh.vertices.reserve(source.vertices.size());

        const Transform& bindPivot = bindWorld[source.pivotIndex];
        Vec3 meshMinimum{
            std::numeric_limits<float>::max(),
            std::numeric_limits<float>::max(),
            std::numeric_limits<float>::max()
        };
        Vec3 meshMaximum{
            -std::numeric_limits<float>::max(),
            -std::numeric_limits<float>::max(),
            -std::numeric_limits<float>::max()
        };
        for (const auto& vertex : source.vertices) {
            const Vec3 bindPosition{
                vertex.position[0], vertex.position[1], vertex.position[2]
            };
            const Vec3 bindNormal{
                vertex.normal[0], vertex.normal[1], vertex.normal[2]
            };

            // Humanoid skinned vertices are already in model space.
            // Rigid meshes are still local to their owning pivot.
            const Vec3 boundsPosition = mesh.skinned
                ? bindPosition : transformPoint(bindPivot, bindPosition);

            if (!std::isfinite(boundsPosition.x)
                || !std::isfinite(boundsPosition.y)
                || !std::isfinite(boundsPosition.z)) {
                return false;
            }

            minimum.x = std::min(minimum.x, boundsPosition.x);
            minimum.y = std::min(minimum.y, boundsPosition.y);
            minimum.z = std::min(minimum.z, boundsPosition.z);
            maximum.x = std::max(maximum.x, boundsPosition.x);
            maximum.y = std::max(maximum.y, boundsPosition.y);
            maximum.z = std::max(maximum.z, boundsPosition.z);
            meshMinimum.x = std::min(meshMinimum.x, boundsPosition.x);
            meshMinimum.y = std::min(meshMinimum.y, boundsPosition.y);
            meshMinimum.z = std::min(meshMinimum.z, boundsPosition.z);
            meshMaximum.x = std::max(meshMaximum.x, boundsPosition.x);
            meshMaximum.y = std::max(meshMaximum.y, boundsPosition.y);
            meshMaximum.z = std::max(meshMaximum.z, boundsPosition.z);

            // Keep rigid vertices in pivot-local space. buildGpuVertices
            // applies the animated pivot exactly once for each rendered frame.
            mesh.vertices.push_back({
                bindPosition, normalize(bindNormal),
                {vertex.uv0[0], vertex.uv0[1]}
            });
        }
        if (!mesh.vertices.empty()) {
            meshExtents.push_back(sub(meshMaximum, meshMinimum));
            output.push_back(std::move(mesh));
        }
    }

    if (output.empty()) return false;

    modelCenter = mul(add(minimum, maximum), 0.5F);
    const Vec3 extent = sub(maximum, minimum);
    modelExtent = extent;
    const float largest = std::max({extent.x, extent.y, extent.z});
    if (!std::isfinite(largest) || largest < 0.000001F) return false;

    modelScale = 1.6F / largest;
    return std::isfinite(modelScale) && modelScale > 0.0F;
}

bool loadModelTextures(
    const assets::MainResources& main,
    const std::vector<assets::MainAssetInfo>& descriptors,
    const assets::ModelResource& model,
    std::vector<assets::RgbaImage>& output) {

    output.clear();
    output.resize(model.textures.size());

    std::vector<std::string> modelKeys;
    modelKeys.reserve(model.textures.size());

    for (const auto& name : model.textures) {
        modelKeys.push_back(textureKey(name));
    }

    std::size_t nextPayloadIndex = 0;
    std::size_t matched = 0;
    std::size_t decoded = 0;
    std::size_t failed = 0;

    for (const auto& asset : descriptors) {
        if (asset.type != assets::MainAssetType::texture) {
            continue;
        }

        assets::TextureAssetInfo textureInfo;
        assets::ArchiveIssue issue;
        std::size_t payloadIndex = 0;

        if (!assets::resolveTexturePayload(
                main,
                asset,
                nextPayloadIndex,
                payloadIndex,
                textureInfo,
                issue)) {
            ++failed;
            __android_log_print(
                ANDROID_LOG_WARN,
                kTag,
                "Texture payload resolve failed: %s",
                issue.message ? issue.message : "unknown");
            continue;
        }

        const std::string key = textureKey(asset.name);
        if (key.empty()) continue;

        for (std::size_t i = 0; i < modelKeys.size(); ++i) {
            if (modelKeys[i] != key || !output[i].pixels.empty()) {
                continue;
            }

            ++matched;

            if (!assets::decodeTexturePayload(
                    main,
                    payloadIndex,
                    textureInfo,
                    output[i],
                    issue)) {
                ++failed;
                __android_log_print(
                    ANDROID_LOG_WARN,
                    kTag,
                    "Texture decode failed for %s: %s",
                    asset.name.c_str(),
                    issue.message ? issue.message : "unknown");
                break;
            }

            ++decoded;
            break;
        }
    }

    __android_log_print(
        ANDROID_LOG_INFO, kTag,
        "MODEL TEXTURES: model=%zu matched=%zu decoded=%zu failed=%zu",
        model.textures.size(), matched, decoded, failed);

    return true;
}

void bindMeshTexturesByAssetReference(
    assets::ModelResource& model,
    const std::vector<assets::MainAssetInfo>& descriptors) {

    std::size_t bound = 0;
    std::size_t ambiguous = 0;

    for (auto& mesh : model.meshes) {
        if (mesh.textureReferences.size() != 1) {
            if (mesh.textureReferences.size() > 1) ++ambiguous;
            continue;
        }

        const auto& reference = mesh.textureReferences.front();

        if (reference.textureAssetOffset == 0 ||
            reference.name.empty()) {
            continue;
        }

        const assets::MainAssetInfo* matchedAsset = nullptr;
        bool duplicateOffset = false;

        for (const auto& descriptor : descriptors) {
            if (descriptor.type != assets::MainAssetType::texture ||
                descriptor.infoOffset != reference.textureAssetOffset) {
                continue;
            }

            if (matchedAsset) {
                duplicateOffset = true;
                break;
            }

            matchedAsset = &descriptor;
        }

        if (!matchedAsset || duplicateOffset) continue;

        const std::string referenceKey = textureKey(reference.name);
        const std::string assetKey = textureKey(matchedAsset->name);

        if (referenceKey.empty() || referenceKey != assetKey) continue;

        std::int32_t candidateIndex = -1;
        bool duplicateName = false;

        for (std::size_t i = 0; i < model.textures.size(); ++i) {
            if (textureKey(model.textures[i]) != referenceKey) continue;

            if (candidateIndex >= 0) {
                duplicateName = true;
                break;
            }

            candidateIndex = static_cast<std::int32_t>(i);
        }

        if (candidateIndex < 0 || duplicateName) continue;

        bool selectorsValid = true;

        for (const auto selector : mesh.textureSetIndices) {
            if (selector != 0) {
                selectorsValid = false;
                break;
            }
        }

        if (!selectorsValid) continue;

        mesh.textureIndex = candidateIndex;
        ++bound;
    }

    __android_log_print(
        ANDROID_LOG_INFO, kTag,
        "MESH MATERIALS: bound=%zu total=%zu multi-reference=%zu",
        bound, model.meshes.size(), ambiguous);
}

bool loadFirstModel(
    const assets::GameData& data,
    assets::ModelResource& output,
    std::vector<assets::RgbaImage>& textures,
    std::unique_ptr<assets::NazArchive>& archiveOutput,
    const std::function<void(const char*)>& progress) noexcept {

    try {
        if (progress) progress("NAZ_OPEN_BEGIN");
        auto archive = data.loadNaz("blocks.naz");
        if (progress) progress(archive.value ? "NAZ_OPEN_OK" : "NAZ_OPEN_FAILED");

        if (!archive.value) {
            __android_log_print(
                ANDROID_LOG_ERROR, kTag, "Could not open blocks.naz");
            return false;
        }

        assets::ModelReader reader;
        std::size_t scannedMains = 0;
        if (progress) progress("MODEL_SCAN_BEGIN");

        for (const auto& entry : archive.value->entries()) {
            std::string path = entry.path;

            std::transform(
                path.begin(), path.end(), path.begin(),
                [](unsigned char c) {
                    return static_cast<char>(std::tolower(c));
                });

            if (path.size() < 5 ||
                path.compare(path.size() - 5, 5, ".main") != 0) {
                continue;
            }

            ++scannedMains;
            if (progress && (scannedMains == 1 || scannedMains % 16 == 0)) {
                progress("MODEL_SCAN_MAIN");
            }
            auto main = data.loadMain(*archive.value, entry.path);
            if (!main.value) continue;

            assets::ArchiveIssue issue;
            auto descriptors = main.value->indexPcDescriptors(issue);
            if (!descriptors) continue;

            for (const auto& asset : *descriptors) {
                if (asset.type != assets::MainAssetType::model) {
                    continue;
                }

                std::string assetName = asset.name;
                std::replace(
                    assetName.begin(), assetName.end(), '\\', '/');

                std::transform(
                    assetName.begin(), assetName.end(), assetName.begin(),
                    [](unsigned char c) {
                        return static_cast<char>(std::tolower(c));
                    });

                if (assetName.find("characters/ram/ram.model") ==
                    std::string::npos) {
                    continue;
                }

                if (progress) progress("RAM_MODEL_DECODE_BEGIN");
                assets::ModelResource candidate;

                if (!reader.read(
                        *main.value, asset, candidate, issue)) {
                    continue;
                }

                bool hasVertices = false;

                for (const auto& mesh : candidate.meshes) {
                    if (!mesh.vertices.empty()) {
                        hasVertices = true;
                        break;
                    }
                }

                if (!hasVertices) continue;

                if (progress) progress("RAM_MODEL_DECODE_OK");
                if (progress) progress("RAM_TEXTURE_DECODE_BEGIN");
                loadModelTextures(
                    *main.value, *descriptors, candidate, textures);
                if (progress) progress("RAM_TEXTURE_DECODE_OK");

                bindMeshTexturesByAssetReference(candidate, *descriptors);

                output = std::move(candidate);
                archiveOutput = std::move(archive.value);
                if (progress) progress("ANIMATION_SCAN_DEFERRED_TO_BACKGROUND");
                __android_log_print(
                    ANDROID_LOG_INFO, kTag,
                    "Loaded model %s: pivots=%zu meshes=%zu textures=%zu",
                    output.name.c_str(),
                    output.pivots.size(),
                    output.meshes.size(),
                    output.textures.size());

                return true;
            }
        }

        __android_log_print(
            ANDROID_LOG_ERROR, kTag, "Ram model not found");

    } catch (const std::exception& error) {
        __android_log_print(
            ANDROID_LOG_ERROR, kTag, "Model loading exception: %s", error.what());
        if (progress) progress("MODEL_LOADING_STD_EXCEPTION");
    } catch (...) {
        __android_log_print(
            ANDROID_LOG_ERROR, kTag, "Model loading exception: unknown");
        if (progress) progress("MODEL_LOADING_UNKNOWN_EXCEPTION");
    }

    return false;
}

constexpr char kVertexShader[] = R"(#version 300 es
precision highp float;

layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUv;

uniform float uAngle;
uniform float uAspect;

out vec3 vNormal;
out vec2 vUv;

void main() {
    float cy = cos(uAngle);
    float sy = sin(uAngle);

    vec3 p = vec3(
        cy * aPosition.x + sy * aPosition.z,
        aPosition.y,
        -sy * aPosition.x + cy * aPosition.z
    );

    vec3 n = vec3(
        cy * aNormal.x + sy * aNormal.z,
        aNormal.y,
        -sy * aNormal.x + cy * aNormal.z
    );

    float cx = cos(0.30);
    float sx = sin(0.30);

    p = vec3(
        p.x,
        cx * p.y - sx * p.z,
        sx * p.y + cx * p.z
    );

    n = vec3(
        n.x,
        cx * n.y - sx * n.z,
        sx * n.y + cx * n.z
    );

    float aspect = max(uAspect, 0.1);

    // Сохраняем пропорции модели и расширяем горизонтальный обзор.
    vec2 fit = vec2(
        min(1.0, 1.0 / aspect),
        min(1.0, aspect)
    );

    gl_Position = vec4(
        p.x * 0.78 * fit.x,
        p.y * 0.78 * fit.y,
        p.z * 0.20,
        1.0
    );

    vNormal = n;
    vUv = aUv;
}
)";

constexpr char kFragmentShader[] = R"(#version 300 es
precision mediump float;

in vec3 vNormal;
in vec2 vUv;

uniform sampler2D uTexture;
uniform int uHasTexture;

out vec4 outColor;

void main() {
    vec3 normal = normalize(vNormal);
    vec3 light = normalize(vec3(-0.4, 0.6, 1.0));

    float diffuse = max(dot(normal, light), 0.0);
    float brightness = 0.25 + diffuse * 0.75;

    vec4 baseColor = vec4(0.68, 0.76, 0.88, 1.0);

    if (uHasTexture != 0) {
        baseColor = texture(uTexture, vUv);
    }

    outColor = vec4(baseColor.rgb * brightness, baseColor.a);
}
)";

GLuint compileShader(
    GLenum type,
    const char* source,
    char* errorOutput,
    std::size_t errorCapacity) noexcept {

    GLuint shader = glCreateShader(type);

    if (!shader) {
        if (errorOutput && errorCapacity > 0) {
            std::snprintf(
                errorOutput, errorCapacity,
                "%s", "glCreateShader returned 0");
        }
        return 0;
    }

    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);

    GLint status = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &status);

    if (status == GL_TRUE) return shader;

    char log[1024]{};
    glGetShaderInfoLog(shader, sizeof(log), nullptr, log);

    const char* shaderName =
        type == GL_VERTEX_SHADER
            ? "VERTEX_SHADER_COMPILE_FAILED"
            : "FRAGMENT_SHADER_COMPILE_FAILED";

    if (errorOutput && errorCapacity > 0) {
        std::snprintf(
            errorOutput, errorCapacity,
            "%s: %.900s",
            shaderName,
            log[0] ? log : "No compiler log returned");
    }

    __android_log_print(
        ANDROID_LOG_ERROR, kTag, "%s: %s",
        shaderName, log[0] ? log : "No compiler log returned");

    glDeleteShader(shader);
    return 0;
}

class ModelPreviewEngine final : public Engine {
public:
    ModelPreviewEngine(
        std::vector<CpuMesh> meshes,
        std::vector<Vec3> meshExtents,
        std::vector<assets::RgbaImage> textures,
        std::vector<std::string> textureNames,
        std::vector<assets::ModelPivot> pivots,
        assets::AnimationResource animation,
        Vec3 modelCenter,
        Vec3 modelExtent,
        float modelScale,
        std::string animationDiagnostics,
        const assets::GameData& data,
        std::unique_ptr<assets::NazArchive> animationArchive,
        std::function<void(const char*)> progress)
        : meshes_(std::move(meshes)),
          meshExtents_(std::move(meshExtents)),
          textures_(std::move(textures)),
          textureNames_(std::move(textureNames)),
          pivots_(std::move(pivots)),
          animation_(std::move(animation)),
          modelCenter_(modelCenter),
          modelExtent_(modelExtent),
          modelScale_(modelScale),
          animationDiagnostics_(std::move(animationDiagnostics)),
          animationGameData_(&data),
          animationArchive_(std::move(animationArchive)),
          animationProgress_(std::move(progress)) {
        for (const auto& pivot : pivots_) {
            if (proceduralJointForName(pivot.name) != ProceduralJoint::none)
                ++proceduralBoneCount_;
        }
        if (!buildBindPose(pivots_, bindLocal_, bindWorld_)) {
            bindPoseValid_ = false;
        }
        rebuildBoneTracks();
    }

    ~ModelPreviewEngine() override {
        stopAnimationScan_.store(true, std::memory_order_relaxed);
        if (animationWorker_.joinable()) animationWorker_.join();
    }

    void setProceduralAnimation(bool enabled) noexcept override {
        if (proceduralAnimationEnabled_ == enabled) return;
        proceduralAnimationEnabled_ = enabled;
        try {
            const std::string marker = "\nProcedural animation: ";
            const auto existing = diagnostics_.find(marker);
            if (existing != std::string::npos) {
                const auto valueStart = existing + marker.size();
                const auto valueEnd = diagnostics_.find('\n', valueStart);
                const auto valueLength = valueEnd == std::string::npos
                    ? diagnostics_.size() - valueStart
                    : valueEnd - valueStart;
                diagnostics_.replace(
                    valueStart, valueLength, enabled ? "ON" : "OFF");
            } else if (!diagnostics_.empty()) {
                diagnostics_ += marker;
                diagnostics_ += enabled ? "ON" : "OFF";
            }
        } catch (...) {
            // Diagnostics must never interrupt the render thread.
        }
    }

    void setOriginalAnimationEnabled(bool enabled) noexcept override {
        if (originalAnimationEnabled_ == enabled) return;
        originalAnimationEnabled_ = enabled;
        // Every enable starts the selected original clip at frame zero.
        // The render clock is global to the engine, so it must not be used
        // directly as the animation's playback timeline.
        animationPlaybackClockStarted_ = false;
        if (!enabled || animationScanStarted_) return;

        animationScanStarted_ = true;
        if (animationGameData_ && animationArchive_) {
            startAnimationScan(
                *animationGameData_,
                std::move(animationArchive_),
                std::move(animationProgress_));
        } else {
            animationDiagnostics_ =
                "Original animation scan unavailable: model archive was not retained";
        }
    }

    const char* graphicsError() const noexcept override {
        if (shaderError_[0] != '\0') return shaderError_;
        return graphicsError_;
    }

    const char* diagnostics() const noexcept override {
        return diagnostics_.empty() ? nullptr : diagnostics_.c_str();
    }

    bool createGraphics() noexcept override {
        graphicsError_ = "GRAPHICS_CREATE_FAILED";
        shaderError_[0] = '\0';

        const GLuint vs = compileShader(
            GL_VERTEX_SHADER, kVertexShader,
            shaderError_, sizeof(shaderError_));

        if (!vs) return false;

        const GLuint fs = compileShader(
            GL_FRAGMENT_SHADER, kFragmentShader,
            shaderError_, sizeof(shaderError_));

        if (!fs) {
            graphicsError_ = "FRAGMENT_SHADER_COMPILE_FAILED";
            glDeleteShader(vs);
            return false;
        }

        program_ = glCreateProgram();

        if (!program_) {
            graphicsError_ = "PROGRAM_CREATE_FAILED";
            glDeleteShader(vs);
            glDeleteShader(fs);
            return false;
        }

        glAttachShader(program_, vs);
        glAttachShader(program_, fs);
        glLinkProgram(program_);

        glDeleteShader(vs);
        glDeleteShader(fs);

        GLint linked = GL_FALSE;
        glGetProgramiv(program_, GL_LINK_STATUS, &linked);

        if (linked != GL_TRUE) {
            char log[1024]{};
            glGetProgramInfoLog(
                program_, sizeof(log), nullptr, log);

            __android_log_print(
                ANDROID_LOG_ERROR, kTag,
                "Program link error: %s", log);

            graphicsError_ = "PROGRAM_LINK_FAILED";
            releaseGraphics();
            return false;
        }

        angleLocation_ =
            glGetUniformLocation(program_, "uAngle");

        aspectLocation_ =
            glGetUniformLocation(program_, "uAspect");

        textureLocation_ =
            glGetUniformLocation(program_, "uTexture");

        hasTextureLocation_ =
            glGetUniformLocation(program_, "uHasTexture");

        if (angleLocation_ < 0 || aspectLocation_ < 0 ||
            textureLocation_ < 0 || hasTextureLocation_ < 0) {
            graphicsError_ = "UNIFORM_NOT_FOUND";
            releaseGraphics();
            return false;
        }

        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);

        clearPendingGlErrors();

        gpuTextures_.assign(textures_.size(), 0);
        std::size_t uploadedTextures = 0;

        for (std::size_t i = 0; i < textures_.size(); ++i) {
            const auto& image = textures_[i];

            if (image.width == 0 || image.height == 0 ||
                image.width > static_cast<std::uint32_t>(
                    std::numeric_limits<GLsizei>::max()) ||
                image.height > static_cast<std::uint32_t>(
                    std::numeric_limits<GLsizei>::max()) ||
                image.pixels.size() !=
                    static_cast<std::size_t>(image.width) *
                    static_cast<std::size_t>(image.height) * 4) {
                continue;
            }

            GLuint texture = 0;
            glGenTextures(1, &texture);

            if (!texture) continue;

            glBindTexture(GL_TEXTURE_2D, texture);

            glTexParameteri(
                GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);

            glTexParameteri(
                GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

            glTexParameteri(
                GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);

            glTexParameteri(
                GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);

            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

            glTexImage2D(
                GL_TEXTURE_2D,
                0,
                GL_RGBA,
                static_cast<GLsizei>(image.width),
                static_cast<GLsizei>(image.height),
                0,
                GL_RGBA,
                GL_UNSIGNED_BYTE,
                image.pixels.data());

            const GLenum error = glGetError();

            if (error != GL_NO_ERROR) {
                __android_log_print(
                    ANDROID_LOG_WARN, kTag,
                    "Texture upload failed index=%zu error=0x%04x",
                    i, error);

                glDeleteTextures(1, &texture);
                continue;
            }

            gpuTextures_[i] = texture;
            ++uploadedTextures;
        }

        glActiveTexture(GL_TEXTURE0);
        glUseProgram(program_);
        glUniform1i(textureLocation_, 0);

        if (!bindPoseValid_ || !buildPose(0.0)) {
            graphicsError_ = "BIND_POSE_BUILD_FAILED";
            releaseGraphics();
            return false;
        }

        for (const auto& source : meshes_) {
            if (source.vertices.empty()) continue;

            if (source.vertices.size() >
                static_cast<std::size_t>(
                    std::numeric_limits<GLsizei>::max()) ||
                source.indices.size() >
                static_cast<std::size_t>(
                    std::numeric_limits<GLsizei>::max())) {
                graphicsError_ = "MESH_COUNT_INVALID";
                releaseGraphics();
                return false;
            }

            GpuMesh gpu;
            gpu.dynamicVertices.resize(source.vertices.size());
            buildGpuVertices(source, gpu.dynamicVertices);
            gpu.textureIndex = source.textureIndex;
            if (source.textureIndex >= 0 &&
                static_cast<std::size_t>(source.textureIndex) <
                    gpuTextures_.size()) {
                gpu.texture =
                    gpuTextures_[static_cast<std::size_t>(
                        source.textureIndex)];
            }

            if (!gpu.geometry.uploadDynamic(
                    gpu.dynamicVertices.data(),
                    gpu.dynamicVertices.size(),
                    source.indices.empty() ? nullptr : source.indices.data(),
                    source.indices.size(),
                    source.primitive)) {
                graphicsError_ = "GPU_UPLOAD_FAILED";
                releaseGraphics();
                return false;
            }

            gpuMeshes_.push_back(std::move(gpu));
        }

        glBindVertexArray(0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glBindTexture(GL_TEXTURE_2D, 0);

        if (gpuMeshes_.empty()) {
            graphicsError_ = "EMPTY_GPU_MESHES";
            releaseGraphics();
            return false;
        }

        std::size_t decodedTextures = 0;

        for (const auto& image : textures_) {
            if (!image.pixels.empty()) {
                ++decodedTextures;
            }
        }

        std::size_t texturedMeshes = 0;

        for (const auto& mesh : gpuMeshes_) {
            if (mesh.texture != 0) {
                ++texturedMeshes;
            }
        }

        std::ostringstream report;

        const float largestExtent = std::max({
            modelExtent_.x, modelExtent_.y, modelExtent_.z});
        report << "RENDERING"
               << "\nMODEL BOUNDS"
               << "\nRaw size XYZ: " << modelExtent_.x << ", "
               << modelExtent_.y << ", " << modelExtent_.z
               << "\nNormalized size XYZ: "
               << (largestExtent > 0.0F ? modelExtent_.x / largestExtent : 0.0F)
               << ", "
               << (largestExtent > 0.0F ? modelExtent_.y / largestExtent : 0.0F)
               << ", "
               << (largestExtent > 0.0F ? modelExtent_.z / largestExtent : 0.0F)
               << "\nMESH BOUNDS";
        for (std::size_t i = 0;
             i < meshExtents_.size() && i < meshes_.size(); ++i) {
            const auto& extent = meshExtents_[i];
            const auto& mesh = meshes_[i];
            std::vector<bool> referenced(mesh.vertices.size(), mesh.indices.empty());
            if (!mesh.indices.empty()) {
                for (const auto index : mesh.indices) {
                    if (index < referenced.size()) referenced[index] = true;
                }
            }
            Vec3 usedMinimum{
                std::numeric_limits<float>::max(),
                std::numeric_limits<float>::max(),
                std::numeric_limits<float>::max()
            };
            Vec3 usedMaximum{
                -std::numeric_limits<float>::max(),
                -std::numeric_limits<float>::max(),
                -std::numeric_limits<float>::max()
            };
            std::size_t referencedCount = 0;
            std::size_t weightedVertices = 0;
            std::size_t usedJointCount = 0;
            std::vector<bool> usedJoints(pivots_.size(), false);
            for (std::size_t vertexIndex = 0;
                 vertexIndex < mesh.vertices.size(); ++vertexIndex) {
                if (!referenced[vertexIndex]) continue;
                ++referencedCount;
                const auto& position = mesh.vertices[vertexIndex].position;
                usedMinimum.x = std::min(usedMinimum.x, position.x);
                usedMinimum.y = std::min(usedMinimum.y, position.y);
                usedMinimum.z = std::min(usedMinimum.z, position.z);
                usedMaximum.x = std::max(usedMaximum.x, position.x);
                usedMaximum.y = std::max(usedMaximum.y, position.y);
                usedMaximum.z = std::max(usedMaximum.z, position.z);
                if (mesh.skinned && vertexIndex < mesh.skin.size()) {
                    const auto& weights = mesh.skin[vertexIndex];
                    bool hasWeight = false;
                    for (std::size_t influence = 0;
                         influence < std::min<std::size_t>(
                             weights.influenceCount, 4); ++influence) {
                        if (weights.weights[influence] <= 1.0e-6F) continue;
                        hasWeight = true;
                        const auto joint = weights.joints[influence];
                        if (joint < usedJoints.size()) usedJoints[joint] = true;
                    }
                    if (hasWeight) ++weightedVertices;
                }
            }
            for (const bool used : usedJoints) {
                if (used) ++usedJointCount;
            }
            const Vec3 referencedExtent = referencedCount > 0
                ? sub(usedMaximum, usedMinimum) : Vec3{};
            const auto pivotIndex = static_cast<std::size_t>(mesh.pivotIndex);
            const std::string pivotName = pivotIndex < pivots_.size()
                ? pivots_[pivotIndex].name : std::string("INVALID");
            report << "\nM" << i << " size XYZ: "
                   << extent.x << ", " << extent.y << ", " << extent.z
                   << " | normalized: "
                   << (largestExtent > 0.0F ? extent.x / largestExtent : 0.0F)
                   << ", "
                   << (largestExtent > 0.0F ? extent.y / largestExtent : 0.0F)
                   << ", "
                   << (largestExtent > 0.0F ? extent.z / largestExtent : 0.0F)
                   << " | vertices: " << mesh.vertices.size()
                   << " | referenced: " << referencedCount
                   << " | referenced size XYZ: "
                   << referencedExtent.x << ", "
                   << referencedExtent.y << ", " << referencedExtent.z
                   << " | pivot: P" << mesh.pivotIndex << " "
                   << (pivotName.empty() ? "<unnamed>" : pivotName)
                   << " | texture: " << mesh.textureIndex
                   << " | weighted vertices: " << weightedVertices
                   << " | joints used: " << usedJointCount
                   << " | joint names: ";
            bool firstJoint = true;
            for (std::size_t jointIndex = 0;
                 jointIndex < usedJoints.size(); ++jointIndex) {
                if (!usedJoints[jointIndex]) continue;
                if (!firstJoint) report << ", ";
                firstJoint = false;
                const std::string& jointName = pivots_[jointIndex].name;
                report << "P" << jointIndex << ":"
                       << (jointName.empty() ? "<unnamed>" : jointName);
            }
            report << " | " << (mesh.skinned ? "SKINNED" : "RIGID");
        }
        appendPosedBoundsDiagnostics(report);

        report << "\nMODEL TEXTURES"
               << "\nNames: " << textureNames_.size()
               << "\nDecoded: " << decodedTextures
               << "\nUploaded GLES: " << uploadedTextures
               << "\nMeshes: " << gpuMeshes_.size()
               << "\nTextured meshes: " << texturedMeshes
               << "\nSKELETAL ANIMATION"
               << "\nAnimation frames: " << animation_.frameCount
               << "\nMapped bones: " << mappedBoneCount_ << "/"
               << std::count_if(pivots_.begin(), pivots_.end(),
                    [](const assets::ModelPivot& pivot) {
                        return !pivot.name.empty();
                    })
               << "\nSkinned meshes: " << std::count_if(
                    meshes_.begin(), meshes_.end(),
                    [](const CpuMesh& mesh) { return mesh.skinned; })
               << "\nProcedural animation targets: " << proceduralBoneCount_
               << "\nProcedural animation: "
               << (proceduralAnimationEnabled_ ? "ON" : "OFF")
               << "\n" << (animationDiagnostics_.empty()
                    ? "No compatible animation clip loaded"
                    : animationDiagnostics_);

        report << "\nUnmapped named pivots:";
        std::size_t unmappedCount = 0;
        std::size_t unnamedCount = 0;
        for (std::size_t i = 0; i < pivots_.size(); ++i) {
            if (pivots_[i].name.empty()) {
                ++unnamedCount;
                continue;
            }
            if (i < boneTracks_.size() && boneTracks_[i] != nullptr) continue;
            ++unmappedCount;
            report << "\nP" << i << ": " << pivots_[i].name;
        }
        if (unmappedCount == 0) report << " none";
        report << "\nUnnamed pivots (not animation bones): " << unnamedCount;
        for (std::size_t i = 0; i < pivots_.size(); ++i) {
            if (pivots_[i].name.empty()) report << " P" << i;
        }

        for (std::size_t i = 0; i < pivots_.size(); ++i) {
            if (proceduralJointForName(pivots_[i].name) != ProceduralJoint::none) {
                report << "\nProcedural target P" << i << ": "
                       << pivots_[i].name;
            }
        }

        for (std::size_t i = 0;
             i < textureNames_.size() && i < 12; ++i) {
            report << "\nT" << i << ": " << textureNames_[i]
                   << (i < textures_.size() &&
                       !textures_[i].pixels.empty()
                           ? " [DECODED]" : " [MISSING]");
        }

        for (std::size_t i = 0;
             i < gpuMeshes_.size() && i < 20; ++i) {
            report << "\nM" << i
                   << " textureIndex=" << gpuMeshes_[i].textureIndex
                   << (gpuMeshes_[i].texture
                           ? " [BOUND]" : " [NO TEXTURE]");
        }

        diagnostics_ = report.str();

        __android_log_print(
            ANDROID_LOG_INFO, kTag,
            "%s", diagnostics_.c_str());

        graphicsError_ = "OK";
        return true;
    }

    void resize(int width, int height) noexcept override {
        glViewport(0, 0, width, height);
        aspect_ = height > 0
            ? static_cast<float>(width) /
              static_cast<float>(height)
            : 1.0F;
    }

    void render(FrameTime time) noexcept override {
        installPendingAnimation();
        glClearColor(0.035F, 0.045F, 0.065F, 1.0F);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

        if (!program_) return;

        // Keep the preview camera/model orientation stable. Character
        // motion must come from the original Kapow skeleton animation,
        // not from rotating the entire model around the vertical axis.
        constexpr float angle = 0.0F;

        updateDynamicBuffers(time.elapsedSeconds);
        glUseProgram(program_);
        glUniform1f(angleLocation_, angle);
        glUniform1f(aspectLocation_, aspect_);
        glActiveTexture(GL_TEXTURE0);

        for (const auto& mesh : gpuMeshes_) {
            if (mesh.texture) {
                glBindTexture(GL_TEXTURE_2D, mesh.texture);
                glUniform1i(hasTextureLocation_, 1);
            } else {
                glBindTexture(GL_TEXTURE_2D, 0);
                glUniform1i(hasTextureLocation_, 0);
            }

            mesh.geometry.draw();
        }

        glBindVertexArray(0);
        glBindTexture(GL_TEXTURE_2D, 0);
    }

    void abandonGraphics() noexcept override {
        for (auto& mesh : gpuMeshes_) {
            mesh.geometry.abandon();
        }
        gpuMeshes_.clear();
        gpuTextures_.clear();

        program_ = 0;
        angleLocation_ = -1;
        aspectLocation_ = -1;
        textureLocation_ = -1;
        hasTextureLocation_ = -1;
    }

private:
    void rebuildBoneTracks() {
        boneTracks_.assign(pivots_.size(), nullptr);
        mappedBoneCount_ = 0;
        for (const auto& track : animation_.tracks) {
            if (track.positions.empty() && track.rotations.empty()) continue;
            const auto trackName = lowerText(track.boneName);
            for (std::size_t i = 0; i < pivots_.size(); ++i) {
                if (!pivots_[i].name.empty()
                    && lowerText(pivots_[i].name) == trackName
                    && boneTracks_[i] == nullptr) {
                    boneTracks_[i] = &track;
                    ++mappedBoneCount_;
                    break;
                }
            }
        }
    }

    void startAnimationScan(
        const assets::GameData& data,
        std::unique_ptr<assets::NazArchive> archive,
        std::function<void(const char*)> progress) noexcept {
        if (!archive) {
            animationDiagnostics_ = "Background animation scan skipped: NAZ archive unavailable";
            return;
        }

        try {
            animationWorker_ = std::thread(
                [this, dataPtr = &data, archive = std::move(archive),
                 progress = std::move(progress)]() mutable {
                    try {
                        if (progress) progress("ANIMATION_SCAN_BACKGROUND_BEGIN");
                        assets::AnimationResource scannedAnimation;
                        std::string scanDiagnostics;
                        const bool found = loadSharedAnimation(
                            *dataPtr, *archive, pivots_, scannedAnimation,
                            scanDiagnostics, progress, &stopAnimationScan_);
                        if (stopAnimationScan_.load(std::memory_order_relaxed)) return;
                        if (progress) {
                            progress(found ? "ANIMATION_SCAN_BACKGROUND_MATCH"
                                           : "ANIMATION_SCAN_BACKGROUND_NO_MATCH");
                        }

                        std::lock_guard<std::mutex> lock(animationResultMutex_);
                        pendingAnimation_ = std::move(scannedAnimation);
                        pendingAnimationDiagnostics_ = std::move(scanDiagnostics);
                        pendingAnimationReady_ = true;
                    } catch (...) {
                        try {
                            std::lock_guard<std::mutex> lock(animationResultMutex_);
                            pendingAnimationDiagnostics_ =
                                "Background animation scan failed unexpectedly";
                            pendingAnimationReady_ = true;
                        } catch (...) {
                        }
                    }
                });
            if (progress) progress("ANIMATION_SCAN_WORKER_STARTED");
        } catch (...) {
            animationDiagnostics_ =
                "Background animation scan could not start; bind pose remains available";
            if (progress) progress("ANIMATION_SCAN_WORKER_START_FAILED");
        }
    }

    void installPendingAnimation() noexcept {
        assets::AnimationResource completedAnimation;
        std::string completedDiagnostics;
        {
            std::lock_guard<std::mutex> lock(animationResultMutex_);
            if (!pendingAnimationReady_) return;
            completedAnimation = std::move(pendingAnimation_);
            completedDiagnostics = std::move(pendingAnimationDiagnostics_);
            pendingAnimationReady_ = false;
        }

        try {
            animation_ = std::move(completedAnimation);
            animationDiagnostics_ = std::move(completedDiagnostics);
            rebuildBoneTracks();
            if (!diagnostics_.empty() && !animationDiagnostics_.empty()) {
                diagnostics_ += "\n\nBACKGROUND ANIMATION RESULT\n";
                diagnostics_ += animationDiagnostics_;
            }
            __android_log_print(
                animation_.frameCount > 0 ? ANDROID_LOG_INFO : ANDROID_LOG_WARN,
                kTag, "Background animation result: %s",
                animationDiagnostics_.c_str());
        } catch (...) {
            __android_log_print(
                ANDROID_LOG_WARN, kTag,
                "Could not install background animation result");
        }
    }

    static Quat slerp(Quat a, Quat b, float t) noexcept {
        a = normalize(a);
        b = normalize(b);
        float cosine = a.x * b.x + a.y * b.y
            + a.z * b.z + a.w * b.w;
        if (cosine < 0.0F) {
            b = {-b.x, -b.y, -b.z, -b.w};
            cosine = -cosine;
        }
        cosine = std::clamp(cosine, -1.0F, 1.0F);
        if (cosine > 0.9995F) {
            return normalize({
                a.x + (b.x - a.x) * t,
                a.y + (b.y - a.y) * t,
                a.z + (b.z - a.z) * t,
                a.w + (b.w - a.w) * t
            });
        }
        const float angle = std::acos(cosine);
        const float sine = std::sin(angle);
        if (std::fabs(sine) < 1.0e-6F) return a;
        const float wa = std::sin((1.0F - t) * angle) / sine;
        const float wb = std::sin(t * angle) / sine;
        return normalize({
            a.x * wa + b.x * wb,
            a.y * wa + b.y * wb,
            a.z * wa + b.z * wb,
            a.w * wa + b.w * wb
        });
    }

    static Vec3 samplePosition(
        const std::vector<assets::AnimationPositionKey>& keys,
        std::size_t frame0, std::size_t frame1, float alpha,
        Vec3 fallback) noexcept {
        if (keys.empty()) return fallback;
        const auto& a = keys[std::min(frame0, keys.size() - 1)].value;
        const auto& b = keys[std::min(frame1, keys.size() - 1)].value;
        return {
            a.x + (b.x - a.x) * alpha,
            a.y + (b.y - a.y) * alpha,
            a.z + (b.z - a.z) * alpha
        };
    }

    static Quat sampleRotation(
        const std::vector<assets::AnimationRotationKey>& keys,
        std::size_t frame0, std::size_t frame1, float alpha,
        Quat fallback) noexcept {
        if (keys.empty()) return fallback;
        const auto& a = keys[std::min(frame0, keys.size() - 1)].value;
        const auto& b = keys[std::min(frame1, keys.size() - 1)].value;
        return slerp({a.x, a.y, a.z, a.w},
                     {b.x, b.y, b.z, b.w}, alpha);
    }

    void applyProceduralPose(double elapsedSeconds) {
        if (proceduralBoneCount_ == 0) return;
        const float phaseTime = static_cast<float>(elapsedSeconds);
        constexpr float pi = 3.14159265358979323846F;
        for (std::size_t i = 0; i < pivots_.size(); ++i) {
            const std::string name = lowerText(pivots_[i].name);
            const ProceduralJoint joint = proceduralJointForName(name);
            if (joint == ProceduralJoint::none) continue;

            float sidePhase = (i & 1U) ? pi : 0.0F;
            const bool leftSide =
                name.rfind("l ", 0) == 0 ||
                name.find("left") != std::string::npos ||
                name.find("_l") != std::string::npos ||
                name.find(" l ") != std::string::npos;
            const bool rightSide =
                name.rfind("r ", 0) == 0 ||
                name.find("right") != std::string::npos ||
                name.find("_r") != std::string::npos ||
                name.find(" r ") != std::string::npos;
            if (leftSide) sidePhase = 0.0F;
            else if (rightSide) sidePhase = pi;

            Vec3 axis{0.0F, 0.0F, 1.0F};
            float angle = 0.0F;
            switch (joint) {
                case ProceduralJoint::arm:
                    angle = std::sin(phaseTime * 2.2F + sidePhase) * 0.34F;
                    break;
                case ProceduralJoint::forearm:
                    angle = std::sin(phaseTime * 2.2F + sidePhase + 0.65F) * 0.16F;
                    break;
                case ProceduralJoint::hand:
                    angle = std::sin(phaseTime * 2.2F + sidePhase + 1.0F) * 0.07F;
                    break;
                case ProceduralJoint::leg:
                    axis = {1.0F, 0.0F, 0.0F};
                    angle = std::sin(phaseTime * 2.2F + sidePhase + pi) * 0.28F;
                    break;
                case ProceduralJoint::head:
                    axis = {0.0F, 1.0F, 0.0F};
                    angle = std::sin(phaseTime * 1.1F) * 0.055F;
                    break;
                case ProceduralJoint::torso:
                    angle = std::sin(phaseTime * 2.2F) * 0.035F;
                    break;
                case ProceduralJoint::none:
                    break;
            }
            localPoseScratch_[i].rotation = multiply(
                bindLocal_[i].rotation, axisAngle(axis, angle));
        }
    }

    bool buildPose(double elapsedSeconds) {
        if (!bindPoseValid_ || bindLocal_.size() != pivots_.size()
            || bindWorld_.size() != pivots_.size()) {
            return false;
        }

        localPoseScratch_ = bindLocal_;
        const bool originalAnimationUsable =
            originalAnimationEnabled_
            && animation_.frameCount > 0 && mappedBoneCount_ >= 4
            && !boneTracks_.empty();
        if (originalAnimationUsable) {
            const double fps = animation_.frameRate > 0.0F
                ? static_cast<double>(animation_.frameRate) : 30.0;
            if (!animationPlaybackClockStarted_) {
                animationPlaybackStartSeconds_ = std::max(0.0, elapsedSeconds);
                animationPlaybackClockStarted_ = true;
            }
            const double playbackSeconds = std::max(
                0.0, elapsedSeconds - animationPlaybackStartSeconds_);
            const double framePosition = std::fmod(
                playbackSeconds * fps,
                static_cast<double>(animation_.frameCount));
            const auto frame0 = static_cast<std::size_t>(
                std::floor(framePosition));
            const auto frame1 = (frame0 + 1U) % animation_.frameCount;
            const float alpha = static_cast<float>(
                framePosition - static_cast<double>(frame0));

            for (std::size_t i = 0; i < boneTracks_.size(); ++i) {
                const auto* track = boneTracks_[i];
                if (!track) continue;

                localPoseScratch_[i].position = samplePosition(
                    track->positions, frame0, frame1, alpha,
                    bindLocal_[i].position);
                if (!track->rotations.empty()) {
                    const Quat raw = sampleRotation(
                        track->rotations, frame0, frame1, alpha,
                        conjugate(bindLocal_[i].rotation));
                    localPoseScratch_[i].rotation =
                        normalize(conjugate(raw));
                }
            }
        }

        // Procedural fallback is used whenever no sufficiently mapped original
        // biped clip is available; local pose is reset to bind pose each frame.
        if (proceduralAnimationEnabled_ && !originalAnimationUsable) {
            applyProceduralPose(elapsedSeconds);
        }

        if (!buildWorldTransforms(
                pivots_, localPoseScratch_, animatedWorldScratch_)) {
            return false;
        }

        skinMatricesScratch_.resize(bindWorld_.size());
        for (std::size_t i = 0; i < bindWorld_.size(); ++i) {
            skinMatricesScratch_[i] = combine(
                animatedWorldScratch_[i], inverseTransform(bindWorld_[i]));
        }
        return true;
    }

    bool calculatePosedBounds(
        const CpuMesh& source, Vec3& minimum, Vec3& maximum) const noexcept {
        const float limit = std::numeric_limits<float>::max();
        minimum = {limit, limit, limit};
        maximum = {-limit, -limit, -limit};
        bool found = false;

        for (std::size_t vertexIndex = 0;
             vertexIndex < source.vertices.size(); ++vertexIndex) {
            const auto& vertex = source.vertices[vertexIndex];
            Vec3 position{};
            float totalWeight = 0.0F;

            if (source.skinned && vertexIndex < source.skin.size()) {
                const auto& weights = source.skin[vertexIndex];
                const auto influenceCount = std::min<std::size_t>(
                    weights.influenceCount, 4);
                for (std::size_t influence = 0;
                     influence < influenceCount; ++influence) {
                    const auto joint = weights.joints[influence];
                    const float weight = weights.weights[influence];
                    if (joint >= skinMatricesScratch_.size()
                        || !std::isfinite(weight) || weight <= 0.0F) {
                        continue;
                    }
                    position = add(position, mul(
                        transformPoint(skinMatricesScratch_[joint],
                                       vertex.position), weight));
                    totalWeight += weight;
                }
            }

            if (totalWeight > 1.0e-6F) {
                position = mul(position, 1.0F / totalWeight);
            } else if (!animatedWorldScratch_.empty()) {
                const auto pivot = std::min<std::size_t>(
                    source.pivotIndex, animatedWorldScratch_.size() - 1);
                position = transformPoint(
                    animatedWorldScratch_[pivot], vertex.position);
            } else {
                position = vertex.position;
            }

            if (!std::isfinite(position.x) || !std::isfinite(position.y)
                || !std::isfinite(position.z)) {
                continue;
            }

            minimum.x = std::min(minimum.x, position.x);
            minimum.y = std::min(minimum.y, position.y);
            minimum.z = std::min(minimum.z, position.z);
            maximum.x = std::max(maximum.x, position.x);
            maximum.y = std::max(maximum.y, position.y);
            maximum.z = std::max(maximum.z, position.z);
            found = true;
        }
        return found;
    }

    void appendPosedBoundsDiagnostics(std::ostringstream& report) {
        report << "\nPOSED MESH BOUNDS (original animation samples)";
        if (animation_.frameCount == 0 || mappedBoneCount_ < 4) {
            report << "\nUnavailable: no usable original animation";
            return;
        }

        const double fps = animation_.frameRate > 0.0F
            ? static_cast<double>(animation_.frameRate) : 30.0;
        std::size_t previousFrame = std::numeric_limits<std::size_t>::max();
        for (std::size_t sample = 0; sample < 4; ++sample) {
            const std::size_t frame =
                (static_cast<std::size_t>(animation_.frameCount) - 1U)
                * sample / 3U;
            if (frame == previousFrame) continue;
            previousFrame = frame;

            if (!buildPose(static_cast<double>(frame) / fps)) {
                report << "\nFrame " << frame << ": POSE BUILD FAILED";
                continue;
            }

            report << "\nFrame " << frame << "/" << animation_.frameCount;
            for (std::size_t meshIndex = 0;
                 meshIndex < meshes_.size(); ++meshIndex) {
                Vec3 minimum{};
                Vec3 maximum{};
                if (!calculatePosedBounds(
                        meshes_[meshIndex], minimum, maximum)) {
                    report << "\nM" << meshIndex << ": NO VALID VERTICES";
                    continue;
                }
                const Vec3 extent = sub(maximum, minimum);
                report << "\nM" << meshIndex << " XYZ: "
                       << extent.x << ", " << extent.y << ", " << extent.z
                       << " | min: " << minimum.x << ", " << minimum.y
                       << ", " << minimum.z
                       << " | max: " << maximum.x << ", " << maximum.y
                       << ", " << maximum.z;
            }
        }

        if (!buildPose(0.0)) {
            report << "\nWARNING: could not restore frame-zero pose";
        }
    }

    void buildGpuVertices(
        const CpuMesh& source,
        std::vector<GpuVertex>& output) const {
        if (output.size() != source.vertices.size()) {
            output.resize(source.vertices.size());
        }

        for (std::size_t vertexIndex = 0;
             vertexIndex < source.vertices.size(); ++vertexIndex) {
            const auto& vertex = source.vertices[vertexIndex];
            Vec3 position{};
            Vec3 normal{};
            float totalWeight = 0.0F;

            if (source.skinned && vertexIndex < source.skin.size()) {
                const auto& weights = source.skin[vertexIndex];
                const auto influenceCount = std::min<std::size_t>(
                    weights.influenceCount, 4);
                for (std::size_t influence = 0;
                     influence < influenceCount; ++influence) {
                    const auto joint = weights.joints[influence];
                    const float weight = weights.weights[influence];
                    if (joint >= skinMatricesScratch_.size()
                        || !std::isfinite(weight) || weight <= 0.0F) {
                        continue;
                    }
                    const auto& matrix = skinMatricesScratch_[joint];
                    position = add(position,
                        mul(transformPoint(matrix, vertex.position), weight));
                    normal = add(normal,
                        mul(rotate(matrix.rotation, vertex.normal), weight));
                    totalWeight += weight;
                }
            }

            if (totalWeight > 1.0e-6F) {
                position = mul(position, 1.0F / totalWeight);
                normal = normalize(normal);
            } else {
                const auto pivot = std::min<std::size_t>(
                    source.pivotIndex,
                    animatedWorldScratch_.empty()
                        ? 0 : animatedWorldScratch_.size() - 1);
                if (animatedWorldScratch_.empty()) {
                    position = vertex.position;
                    normal = vertex.normal;
                } else {
                    position = transformPoint(
                        animatedWorldScratch_[pivot], vertex.position);
                    normal = normalize(rotate(
                        animatedWorldScratch_[pivot].rotation, vertex.normal));
                }
            }

            position = mul(sub(position, modelCenter_), modelScale_);
            normal = normalize(normal);
            output[vertexIndex] = {
                {position.x, position.y, position.z},
                {normal.x, normal.y, normal.z},
                {vertex.uv[0], vertex.uv[1]}
            };
        }
    }

    void updateDynamicBuffers(double elapsedSeconds) noexcept {
        try {
            if (!buildPose(elapsedSeconds)
                || gpuMeshes_.size() != meshes_.size()) {
                return;
            }

            for (std::size_t i = 0; i < gpuMeshes_.size(); ++i) {
                auto& gpu = gpuMeshes_[i];
                buildGpuVertices(meshes_[i], gpu.dynamicVertices);
                if (!gpu.geometry.updateVertices(
                        gpu.dynamicVertices.data(),
                        gpu.dynamicVertices.size())) {
                    __android_log_print(
                        ANDROID_LOG_WARN, kTag,
                        "Dynamic mesh update failed at mesh %zu", i);
                }
            }
            glBindBuffer(GL_ARRAY_BUFFER, 0);
        } catch (...) {
            __android_log_print(
                ANDROID_LOG_ERROR, kTag,
                "CPU animation/skinning update failed");
        }
    }

    void releaseGraphics() noexcept {
        for (auto& mesh : gpuMeshes_) {
            mesh.geometry.release();
        }

        gpuMeshes_.clear();

        for (GLuint texture : gpuTextures_) {
            if (texture) {
                glDeleteTextures(1, &texture);
            }
        }

        gpuTextures_.clear();

        if (program_) {
            glDeleteProgram(program_);
            program_ = 0;
        }

        angleLocation_ = -1;
        aspectLocation_ = -1;
        textureLocation_ = -1;
        hasTextureLocation_ = -1;
    }

    const char* graphicsError_ = "GRAPHICS_CREATE_FAILED";
    char shaderError_[1024]{};

    std::vector<CpuMesh> meshes_;
    std::vector<Vec3> meshExtents_;
    std::vector<assets::RgbaImage> textures_;
    std::vector<std::string> textureNames_;
    std::vector<assets::ModelPivot> pivots_;
    assets::AnimationResource animation_;
    std::vector<Transform> bindLocal_;
    std::vector<Transform> bindWorld_;
    std::vector<Transform> localPoseScratch_;
    std::vector<Transform> animatedWorldScratch_;
    std::vector<Transform> skinMatricesScratch_;
    std::vector<const assets::AnimationTrack*> boneTracks_;
    Vec3 modelCenter_{};
    Vec3 modelExtent_{};
    float modelScale_ = 1.0F;
    std::size_t mappedBoneCount_ = 0;
    std::size_t proceduralBoneCount_ = 0;
    bool proceduralAnimationEnabled_ = false;
    bool originalAnimationEnabled_ = false;
    bool animationPlaybackClockStarted_ = false;
    double animationPlaybackStartSeconds_ = 0.0;
    bool bindPoseValid_ = true;
    std::string animationDiagnostics_;
    std::string diagnostics_;
    const assets::GameData* animationGameData_ = nullptr;
    std::unique_ptr<assets::NazArchive> animationArchive_;
    std::function<void(const char*)> animationProgress_;
    bool animationScanStarted_ = false;
    std::atomic<bool> stopAnimationScan_{false};
    std::mutex animationResultMutex_;
    std::thread animationWorker_;
    assets::AnimationResource pendingAnimation_;
    std::string pendingAnimationDiagnostics_;
    bool pendingAnimationReady_ = false;

    std::vector<GpuMesh> gpuMeshes_;
    std::vector<GLuint> gpuTextures_;

    GLuint program_ = 0;
    GLint angleLocation_ = -1;
    GLint aspectLocation_ = -1;
    GLint textureLocation_ = -1;
    GLint hasTextureLocation_ = -1;

    float aspect_ = 1.0F;
};

class StartupSceneEngine final : public Engine {
public:
    bool createGraphics() noexcept override {
        graphicsError_[0] = '\0';
        const GLuint vs = compileShader(
            GL_VERTEX_SHADER, kVertexShader_, graphicsError_, sizeof(graphicsError_));
        if (!vs) return false;
        const GLuint fs = compileShader(
            GL_FRAGMENT_SHADER, kFragmentShader_, graphicsError_, sizeof(graphicsError_));
        if (!fs) {
            glDeleteShader(vs);
            return false;
        }

        program_ = glCreateProgram();
        if (!program_) {
            std::snprintf(graphicsError_, sizeof(graphicsError_),
                          "%s", "STARTUP_SCENE_PROGRAM_CREATE_FAILED");
            glDeleteShader(vs);
            glDeleteShader(fs);
            return false;
        }
        glAttachShader(program_, vs);
        glAttachShader(program_, fs);
        glLinkProgram(program_);
        glDeleteShader(vs);
        glDeleteShader(fs);

        GLint linked = GL_FALSE;
        glGetProgramiv(program_, GL_LINK_STATUS, &linked);
        if (linked != GL_TRUE) {
            char log[768]{};
            glGetProgramInfoLog(program_, sizeof(log), nullptr, log);
            std::snprintf(graphicsError_, sizeof(graphicsError_),
                          "STARTUP_SCENE_LINK_FAILED: %.700s", log);
            glDeleteProgram(program_);
            program_ = 0;
            return false;
        }

        timeLocation_ = glGetUniformLocation(program_, "uTime");
        loadLocation_ = glGetUniformLocation(program_, "uLoadTest");
        glGenVertexArrays(1, &vao_);
        if (!vao_) {
            std::snprintf(graphicsError_, sizeof(graphicsError_),
                          "%s", "STARTUP_SCENE_VAO_CREATE_FAILED");
            glDeleteProgram(program_);
            program_ = 0;
            return false;
        }
        status_ = "STARTUP_SCENE_TEST_WAITING_FOR_FIRST_FRAME";
        return true;
    }

    const char* graphicsError() const noexcept override {
        return graphicsError_[0] ? graphicsError_ : "STARTUP_SCENE_GRAPHICS_FAILED";
    }

    const char* diagnostics() const noexcept override {
        return status_.c_str();
    }

    void setLoadTestEnabled(bool enabled) noexcept override {
        loadTestEnabled_ = enabled;
        updateStatus(lastElapsedSeconds_);
    }

    void onFramePresented() noexcept override {
        if (!firstFramePresented_) {
            firstFramePresented_ = true;
            updateStatus(lastElapsedSeconds_);
        }
    }

    void resize(int width, int height) noexcept override {
        glViewport(0, 0, width, height);
    }

    void render(FrameTime time) noexcept override {
        lastElapsedSeconds_ = std::max(0.0, time.elapsedSeconds);
        if (!program_) {
            glClearColor(0.025F, 0.035F, 0.055F, 1.0F);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            return;
        }

        glDisable(GL_DEPTH_TEST);
        glUseProgram(program_);
        glUniform1f(timeLocation_, static_cast<float>(lastElapsedSeconds_));
        glUniform1f(loadLocation_, loadTestEnabled_ ? 1.0F : 0.0F);
        glBindVertexArray(vao_);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glBindVertexArray(0);
        updateStatus(lastElapsedSeconds_);
    }

    void abandonGraphics() noexcept override {
        if (vao_) glDeleteVertexArrays(1, &vao_);
        if (program_) glDeleteProgram(program_);
        vao_ = 0;
        program_ = 0;
        timeLocation_ = -1;
        loadLocation_ = -1;
    }

private:
    void updateStatus(double seconds) noexcept {
        const int shown = static_cast<int>(std::min(10.0, seconds));
        const char* phase = seconds >= 10.0
            ? "STARTUP_SCENE_TEST_10S_REACHED"
            : "STARTUP_SCENE_TEST";
        std::snprintf(statusBuffer_, sizeof(statusBuffer_),
                      "%s | %d/10s | firstFrame=%s | loadTest=%s",
                      phase, shown,
                      firstFramePresented_ ? "yes" : "no",
                      loadTestEnabled_ ? "ON" : "OFF");
        try {
            status_ = statusBuffer_;
        } catch (...) {
            // Diagnostics must not interrupt frame presentation.
        }
    }

    static constexpr const char* kVertexShader_ = R"(#version 300 es
precision highp float;
out vec2 vUv;
void main() {
    vec2 p;
    if (gl_VertexID == 0) p = vec2(-1.0, -1.0);
    else if (gl_VertexID == 1) p = vec2(3.0, -1.0);
    else p = vec2(-1.0, 3.0);
    vUv = p * 0.5 + 0.5;
    gl_Position = vec4(p, 0.0, 1.0);
}
)";

    static constexpr const char* kFragmentShader_ = R"(#version 300 es
precision highp float;
in vec2 vUv;
uniform float uTime;
uniform float uLoadTest;
out vec4 outColor;

float hash1(float x) {
    return fract(sin(x * 127.1) * 43758.5453);
}

void main() {
    vec2 uv = vUv;
    float t = min(uTime, 10.0);

    float horizon = 0.36 + 0.012 * sin(t * 0.35);
    vec3 skyTop = vec3(0.035, 0.055, 0.105);
    vec3 skyBottom = vec3(0.88, 0.255, 0.105);
    vec3 color = mix(skyBottom, skyTop, smoothstep(horizon, 1.0, uv.y));

    float sunDist = length((uv - vec2(0.73, 0.56)) * vec2(1.0, 1.25));
    float sun = 1.0 - smoothstep(0.055, 0.09, sunDist);
    color += vec3(1.0, 0.45, 0.16) * sun * 0.85;

    float cityCell = floor(uv.x * 58.0);
    float cityHeight = 0.035 + hash1(cityCell + 3.0) * 0.12;
    float skyline = horizon + cityHeight;
    float city = step(horizon, uv.y) * step(uv.y, skyline);
    color = mix(color, vec3(0.075, 0.055, 0.065), city);

    float mountain = horizon + 0.025 * sin(uv.x * 16.0)
                   + 0.018 * sin(uv.x * 37.0 + 1.2);
    float ridge = step(uv.y, mountain) * step(horizon - 0.025, uv.y);
    color = mix(color, vec3(0.20, 0.095, 0.075), ridge);

    vec3 ground = mix(vec3(0.36, 0.15, 0.085),
                      vec3(0.13, 0.075, 0.065),
                      smoothstep(0.0, horizon, uv.y));
    color = mix(ground, color, step(horizon, uv.y));

    float roadProgress = clamp((horizon - uv.y) / horizon, 0.0, 1.0);
    float roadHalfWidth = mix(0.018, 0.43, roadProgress);
    float road = 1.0 - smoothstep(roadHalfWidth, roadHalfWidth + 0.008,
                                abs(uv.x - 0.5));
    color = mix(color, vec3(0.065, 0.062, 0.065), road);
    float centerDash = step(0.72, fract(roadProgress * 13.0 - t * 0.55));
    float centerLine = road * centerDash
                     * (1.0 - smoothstep(0.002, 0.009, abs(uv.x - 0.5)));
    color = mix(color, vec3(0.95, 0.66, 0.28), centerLine);

    float lights = step(0.985, hash1(floor(uv.x * 140.0) + 71.0))
                 * city * (0.25 + 0.75 * sin(t * 0.7 + uv.x * 40.0));
    color += vec3(1.0, 0.45, 0.15) * lights * 0.6;

    if (uLoadTest > 0.5) {
        vec2 p = uv * 3.0 + vec2(t * 0.025, 0.0);
        float workload = 0.0;
        for (int i = 0; i < 6; ++i) {
            p = fract(p * 1.71 + 0.13);
            workload += sin(p.x * 19.0 + p.y * 23.0 + float(i));
        }
        color += vec3(0.018, 0.012, 0.008) * abs(workload);
    }

    float vignette = 1.0 - smoothstep(0.22, 0.95, length((uv - 0.5) * vec2(0.9, 1.0)));
    color *= 0.78 + 0.22 * vignette;
    color += (hash1(floor(uv.x * 900.0 + uv.y * 1200.0) + t) - 0.5) * 0.012;
    outColor = vec4(color, 1.0);
}
)";

    GLuint program_ = 0;
    GLuint vao_ = 0;
    GLint timeLocation_ = -1;
    GLint loadLocation_ = -1;
    char graphicsError_[1024]{};
    char statusBuffer_[192]{};
    std::string status_ = "STARTUP_SCENE_TEST_CREATED";
    double lastElapsedSeconds_ = 0.0;
    bool firstFramePresented_ = false;
    bool loadTestEnabled_ = false;
};

class FallbackEngine final : public Engine {
public:
    bool createGraphics() noexcept override {
        return true;
    }

    void resize(int width, int height) noexcept override {
        glViewport(0, 0, width, height);
    }

    void render(FrameTime) noexcept override {
        glClearColor(0.035F, 0.045F, 0.065F, 1.0F);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    }

    void abandonGraphics() noexcept override {}
};

} // namespace

std::unique_ptr<Engine> createEngine(
    const assets::GameData& data,
    const std::function<void(const char*)>& progress,
    bool ramPreviewEnabled) {

    if (!ramPreviewEnabled) {
        auto cutscene = createBinkVideoEngine(data, progress);
        if (cutscene) {
            if (progress) progress("ORIGINAL_INTRO_CUTSCENE_SELECTED");
            return cutscene;
        }
        if (progress) progress("STARTUP_SCENE_TEST_BEGIN");
        auto engine = std::make_unique<StartupSceneEngine>();
        if (progress) progress("STARTUP_SCENE_TEST_CREATED");
        return engine;
    }

    if (progress) progress("RAM_PREVIEW_BEGIN");
    assets::ModelResource model;
    std::vector<assets::RgbaImage> textures;
    std::unique_ptr<assets::NazArchive> animationArchive;
    if (!loadFirstModel(data, model, textures, animationArchive, progress)) {
        if (progress) progress("RAM_PREVIEW_LOAD_FAILED_STARTUP_FALLBACK");
        return std::make_unique<StartupSceneEngine>();
    }

    std::vector<CpuMesh> meshes;
    std::vector<Vec3> meshExtents;
    Vec3 modelCenter{};
    Vec3 modelExtent{};
    float modelScale = 1.0F;
    if (!prepareGeometry(
            model, meshes, modelCenter, modelExtent, meshExtents, modelScale)) {
        if (progress) progress("RAM_PREVIEW_GEOMETRY_FAILED_STARTUP_FALLBACK");
        return std::make_unique<StartupSceneEngine>();
    }

    std::vector<std::string> textureNames = model.textures;
    auto engine = std::make_unique<ModelPreviewEngine>(
        std::move(meshes),
        std::move(meshExtents),
        std::move(textures),
        std::move(textureNames),
        std::move(model.pivots),
        assets::AnimationResource{},
        modelCenter,
        modelExtent,
        modelScale,
        "Original animation scan not started. Press the animation button to load it.",
        data,
        std::move(animationArchive),
        progress);
    if (progress) progress("RAM_PREVIEW_ENGINE_CREATED");
    return engine;
}

} // namespace tod
