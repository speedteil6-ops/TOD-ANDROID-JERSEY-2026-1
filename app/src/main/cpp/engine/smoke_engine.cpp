#include "engine/engine.hpp"
#include "assets/model_reader.hpp"
#include "assets/animation_reader.hpp"
#include "assets/texture_asset_decoder.hpp"

#include <GLES3/gl3.h>
#include <android/log.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <limits>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace tod {
#define graphicsError_ graphicsStatus_

namespace {

constexpr char kTag[] = "TodModelPreview";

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
    GLuint vao = 0;
    GLuint vertexBuffer = 0;
    GLuint indexBuffer = 0;
    GLuint texture = 0;
    std::int32_t textureIndex = -1;
    GLsizei count = 0;
    GLenum primitive = GL_TRIANGLES;
    bool indexed = false;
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
    const assets::ModelResource& model,
    const assets::AnimationResource& animation) {

    std::size_t matched = 0;
    for (const auto& pivot : model.pivots) {
        if (pivot.name.empty()) continue;
        const std::string wanted = lowerText(pivot.name);
        for (const auto& track : animation.tracks) {
            if (lowerText(track.boneName) == wanted) {
                ++matched;
                break;
            }
        }
    }
    return matched;
}

bool loadSharedAnimation(
    const assets::GameData& data,
    const assets::NazArchive& archive,
    const assets::ModelResource& model,
    assets::AnimationResource& output,
    std::string& diagnostics) noexcept {

    diagnostics.clear();
    output = {};
    try {
        assets::AnimationReader reader;
        assets::AnimationResource best;
        std::string bestName;
        std::size_t bestCoverage = 0;
        std::size_t mainFiles = 0;
        std::size_t animationDescriptors = 0;
        std::size_t decodedAnimations = 0;
        std::size_t parseFailures = 0;
        std::string firstFailure;
        std::string firstFailureAsset;
        std::uint64_t firstFailureOffset = 0;
        std::string bestTrackNames;

        // AnimationAsset records live in the MAIN info buffer itself.
        // Their keyframe block is addressed by the record's +0x5C self-relative
        // pointer; it is not a standalone payload in the MAIN data table.
        for (const auto& entry : archive.entries()) {
            const std::string path = lowerText(entry.path);
            if (path.size() < 5
                || path.compare(path.size() - 5, 5, ".main") != 0) {
                continue;
            }
            ++mainFiles;
            auto main = data.loadMain(archive, entry.path);
            if (!main.value) continue;
            assets::ArchiveIssue indexIssue{};
            auto descriptors = main.value->indexPcDescriptors(indexIssue);
            if (!descriptors) continue;
            auto info = main.value->openInfo();
            if (!info) continue;

            for (const auto& asset : *descriptors) {
                if (asset.type != assets::MainAssetType::animation) continue;
                ++animationDescriptors;
                assets::AnimationResource candidate;
                assets::ArchiveIssue readIssue{};
                if (!reader.read(*info, asset.infoOffset,
                                 asset.name, candidate, readIssue)) {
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
                const std::size_t coverage =
                    animationBoneCoverage(model, candidate);
                if (coverage > bestCoverage
                    || (coverage == bestCoverage
                        && candidate.frameCount > best.frameCount)) {
                    bestCoverage = coverage;
                    bestName = asset.name;
                    bestTrackNames.clear();
                    for (std::size_t i = 0;
                         i < candidate.tracks.size() && i < 24; ++i) {
                        if (!bestTrackNames.empty()) bestTrackNames += ", ";
                        bestTrackNames += candidate.tracks[i].boneName;
                    }
                    best = std::move(candidate);
                }
            }
        }

        std::ostringstream report;
        report << "Animation records: " << animationDescriptors
               << "\nDecoded: " << decodedAnimations
               << "\nRejected: " << parseFailures;
        if (best.frameCount == 0 || bestCoverage < 4) {
            report << "\nNo sufficiently mapped original animation clip."
                   << "\nBest match: "
                   << (bestName.empty() ? "none" : bestName)
                   << "\nBest frames: " << best.frameCount
                   << "\nBest matched bones: " << bestCoverage
                   << "\nBest channel names: "
                   << (bestTrackNames.empty() ? "none" : bestTrackNames);
            if (!firstFailure.empty()) {
                report << "\nFirst parse error: " << firstFailure
                       << " | " << firstFailureAsset
                       << " | info offset 0x" << std::hex
                       << firstFailureOffset << std::dec;
            }
            report << "\nModel bone names:";
            for (std::size_t i = 0; i < model.pivots.size(); ++i) {
                report << (i == 0 ? " " : " | ") << model.pivots[i].name;
            }
            report << "\nMAIN files: " << mainFiles;
            diagnostics = report.str();
            return false;
        }

        output = std::move(best);
        report << "\nClip: " << bestName
               << "\nFrames: " << output.frameCount
               << "\nChannels: " << output.tracks.size()
               << "\nMapped bones: " << bestCoverage
               << "/" << std::count_if(model.pivots.begin(), model.pivots.end(),
                    [](const assets::ModelPivot& pivot) {
                        return !pivot.name.empty();
                    })
               << "\nChannel names: " << bestTrackNames
               << "\nMAIN files: " << mainFiles;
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
    assets::AnimationResource& animation,
    std::string& animationDiagnostics) noexcept {

    try {
        auto archive = data.loadNaz("blocks.naz");

        if (!archive.value) {
            __android_log_print(
                ANDROID_LOG_ERROR, kTag, "Could not open blocks.naz");
            return false;
        }

        assets::ModelReader reader;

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

                loadModelTextures(
                    *main.value, *descriptors, candidate, textures);

                bindMeshTexturesByAssetReference(candidate, *descriptors);

                output = std::move(candidate);

                const bool hasAnimation = loadSharedAnimation(
                    data, *archive.value, output, animation, animationDiagnostics);
                __android_log_print(
                    ANDROID_LOG_INFO, kTag,
                    "Loaded model %s: pivots=%zu meshes=%zu textures=%zu",
                    output.name.c_str(),
                    output.pivots.size(),
                    output.meshes.size(),
                    output.textures.size());
                __android_log_print(
                    hasAnimation ? ANDROID_LOG_INFO : ANDROID_LOG_WARN,
                    kTag, "ANIMATION: %s",
                    hasAnimation ? animationDiagnostics.c_str()
                                 : animationDiagnostics.c_str());

                return true;
            }
        }

        __android_log_print(
            ANDROID_LOG_ERROR, kTag, "Ram model not found");

    } catch (...) {
        __android_log_print(
            ANDROID_LOG_ERROR, kTag, "Model loading exception");
    }

    return false;
}

GLenum primitiveToGl(
    assets::ModelPrimitive primitive) noexcept {

    switch (primitive) {
        case assets::ModelPrimitive::triangleStrip:
            return GL_TRIANGLE_STRIP;
        case assets::ModelPrimitive::triangleList:
            return GL_TRIANGLES;
        case assets::ModelPrimitive::triangleFan:
            return GL_TRIANGLE_FAN;
        case assets::ModelPrimitive::pointList:
            return GL_POINTS;
        case assets::ModelPrimitive::lineList:
            return GL_LINES;
        case assets::ModelPrimitive::lineStrip:
            return GL_LINE_STRIP;
    }

    return GL_TRIANGLES;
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
        std::string animationDiagnostics)
        : meshes_(std::move(meshes)),
          meshExtents_(std::move(meshExtents)),
          textures_(std::move(textures)),
          textureNames_(std::move(textureNames)),
          pivots_(std::move(pivots)),
          animation_(std::move(animation)),
          modelCenter_(modelCenter),
          modelExtent_(modelExtent),
          modelScale_(modelScale),
          animationDiagnostics_(std::move(animationDiagnostics)) {
        for (const auto& pivot : pivots_) {
            if (proceduralJointForName(pivot.name) != ProceduralJoint::none)
                ++proceduralBoneCount_;
        }
        if (!buildBindPose(pivots_, bindLocal_, bindWorld_)) {
            bindPoseValid_ = false;
        }
        boneTracks_.assign(pivots_.size(), nullptr);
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

        while (glGetError() != GL_NO_ERROR) {}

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
            gpu.primitive = primitiveToGl(source.primitive);
            gpu.indexed = !source.indices.empty();

            gpu.count = static_cast<GLsizei>(
                gpu.indexed
                    ? source.indices.size()
                    : source.vertices.size());

            if (source.textureIndex >= 0 &&
                static_cast<std::size_t>(source.textureIndex) <
                    gpuTextures_.size()) {
                gpu.texture =
                    gpuTextures_[static_cast<std::size_t>(
                        source.textureIndex)];
            }

            glGenVertexArrays(1, &gpu.vao);
            glGenBuffers(1, &gpu.vertexBuffer);

            if (!gpu.vao || !gpu.vertexBuffer) {
                if (gpu.vao) glDeleteVertexArrays(1, &gpu.vao);

                if (gpu.vertexBuffer) {
                    glDeleteBuffers(1, &gpu.vertexBuffer);
                }

                graphicsError_ = "GPU_OBJECT_CREATE_FAILED";
                releaseGraphics();
                return false;
            }

            glBindVertexArray(gpu.vao);
            glBindBuffer(GL_ARRAY_BUFFER, gpu.vertexBuffer);

            glBufferData(
                GL_ARRAY_BUFFER,
                static_cast<GLsizeiptr>(
                    gpu.dynamicVertices.size() * sizeof(GpuVertex)),
                gpu.dynamicVertices.data(),
                GL_DYNAMIC_DRAW);

            glEnableVertexAttribArray(0);
            glVertexAttribPointer(
                0, 3, GL_FLOAT, GL_FALSE,
                sizeof(GpuVertex),
                reinterpret_cast<const void*>(
                    offsetof(GpuVertex, position)));

            glEnableVertexAttribArray(1);
            glVertexAttribPointer(
                1, 3, GL_FLOAT, GL_FALSE,
                sizeof(GpuVertex),
                reinterpret_cast<const void*>(
                    offsetof(GpuVertex, normal)));

            glEnableVertexAttribArray(2);
            glVertexAttribPointer(
                2, 2, GL_FLOAT, GL_FALSE,
                sizeof(GpuVertex),
                reinterpret_cast<const void*>(
                    offsetof(GpuVertex, uv)));

            if (gpu.indexed) {
                glGenBuffers(1, &gpu.indexBuffer);

                if (!gpu.indexBuffer) {
                    glDeleteBuffers(1, &gpu.vertexBuffer);
                    glDeleteVertexArrays(1, &gpu.vao);

                    graphicsError_ = "INDEX_BUFFER_CREATE_FAILED";
                    releaseGraphics();
                    return false;
                }

                glBindBuffer(
                    GL_ELEMENT_ARRAY_BUFFER, gpu.indexBuffer);

                glBufferData(
                    GL_ELEMENT_ARRAY_BUFFER,
                    static_cast<GLsizeiptr>(
                        source.indices.size() *
                        sizeof(std::uint16_t)),
                    source.indices.data(),
                    GL_STATIC_DRAW);
            }

            const GLenum error = glGetError();

            if (error != GL_NO_ERROR) {
                __android_log_print(
                    ANDROID_LOG_ERROR, kTag,
                    "GPU mesh upload error: 0x%04x", error);

                if (gpu.indexBuffer) {
                    glDeleteBuffers(1, &gpu.indexBuffer);
                }

                glDeleteBuffers(1, &gpu.vertexBuffer);
                glDeleteVertexArrays(1, &gpu.vao);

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
            glBindVertexArray(mesh.vao);

            if (mesh.texture) {
                glBindTexture(GL_TEXTURE_2D, mesh.texture);
                glUniform1i(hasTextureLocation_, 1);
            } else {
                glBindTexture(GL_TEXTURE_2D, 0);
                glUniform1i(hasTextureLocation_, 0);
            }

            if (mesh.indexed) {
                glDrawElements(
                    mesh.primitive,
                    mesh.count,
                    GL_UNSIGNED_SHORT,
                    nullptr);
            } else {
                glDrawArrays(
                    mesh.primitive, 0, mesh.count);
            }
        }

        glBindVertexArray(0);
        glBindTexture(GL_TEXTURE_2D, 0);
    }

    void abandonGraphics() noexcept override {
        gpuMeshes_.clear();
        gpuTextures_.clear();

        program_ = 0;
        angleLocation_ = -1;
        aspectLocation_ = -1;
        textureLocation_ = -1;
        hasTextureLocation_ = -1;
    }

private:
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
            animation_.frameCount > 0 && mappedBoneCount_ >= 4
            && !boneTracks_.empty();
        if (originalAnimationUsable) {
            const double fps = animation_.frameRate > 0.0F
                ? static_cast<double>(animation_.frameRate) : 30.0;
            const double framePosition = std::fmod(
                std::max(0.0, elapsedSeconds) * fps,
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
                glBindBuffer(GL_ARRAY_BUFFER, gpu.vertexBuffer);
                glBufferSubData(
                    GL_ARRAY_BUFFER, 0,
                    static_cast<GLsizeiptr>(
                        gpu.dynamicVertices.size() * sizeof(GpuVertex)),
                    gpu.dynamicVertices.data());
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
            if (mesh.indexBuffer) {
                glDeleteBuffers(1, &mesh.indexBuffer);
            }
            if (mesh.vertexBuffer) {
                glDeleteBuffers(1, &mesh.vertexBuffer);
            }
            if (mesh.vao) {
                glDeleteVertexArrays(1, &mesh.vao);
            }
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
    bool bindPoseValid_ = true;
    std::string animationDiagnostics_;
    std::string diagnostics_;

    std::vector<GpuMesh> gpuMeshes_;
    std::vector<GLuint> gpuTextures_;

    GLuint program_ = 0;
    GLint angleLocation_ = -1;
    GLint aspectLocation_ = -1;
    GLint textureLocation_ = -1;
    GLint hasTextureLocation_ = -1;

    float aspect_ = 1.0F;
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
    const assets::GameData& data) {

    try {
        assets::ModelResource model;
        assets::AnimationResource animation;
        std::vector<assets::RgbaImage> textures;
        std::string animationDiagnostics;

        if (!loadFirstModel(
                data, model, textures, animation, animationDiagnostics)) {
            return std::make_unique<FallbackEngine>();
        }

        std::vector<CpuMesh> geometry;
        std::vector<Vec3> meshExtents;
        Vec3 modelCenter{};
        Vec3 modelExtent{};
        float modelScale = 1.0F;

        if (!prepareGeometry(
                model, geometry, modelCenter, modelExtent,
                meshExtents, modelScale)) {
            __android_log_print(
                ANDROID_LOG_ERROR, kTag,
                "Could not prepare model geometry");
            return std::make_unique<FallbackEngine>();
        }

        __android_log_print(
            ANDROID_LOG_INFO, kTag,
            "Prepared geometry: %zu meshes; model textures: %zu; animation frames: %u",
            geometry.size(), textures.size(), animation.frameCount);

        return std::make_unique<ModelPreviewEngine>(
            std::move(geometry),
            std::move(meshExtents),
            std::move(textures),
            std::move(model.textures),
            std::move(model.pivots),
            std::move(animation),
            modelCenter,
            modelExtent,
            modelScale,
            std::move(animationDiagnostics));

    } catch (...) {
        __android_log_print(
            ANDROID_LOG_ERROR, kTag,
            "Engine creation failed");
        return std::make_unique<FallbackEngine>();
    }
}

} // namespace tod
