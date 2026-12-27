#include "assets/model_reader.hpp"
#include "assets/resource_pipeline.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <new>
#include <utility>
#include <vector>

namespace tod::assets {
namespace {

constexpr std::uint64_t kModelHeaderSize = 0x38;
constexpr std::uint64_t kTextureReferenceStride = 0x08;
constexpr std::uint64_t kPivotStride = 0x7C;
constexpr std::uint64_t kSkinnedMeshStride = 0x3C;
constexpr std::uint64_t kMeshBufferSize = 0x4C;
constexpr std::uint64_t kSkinRecordStride = 0x60;

constexpr std::uint32_t kMaxTextures = 4096;
constexpr std::uint32_t kMaxPivots = 4096;
constexpr std::uint32_t kMaxMeshesPerPivot = 4096;
constexpr std::uint64_t kMaxTotalMeshes = 65536;
constexpr std::uint32_t kMaxVerticesPerMesh = 200000;
constexpr std::uint64_t kMaxTotalVertices = 2000000;
constexpr std::uint32_t kMaxIndicesPerMesh = 4000000;
constexpr std::uint64_t kMaxTotalIndices = 8000000;
constexpr std::uint64_t kMaxGeometryBytes = 128ULL * 1024ULL * 1024ULL;

constexpr std::uint32_t kMaxTextureRefsPerMesh = 64;
constexpr std::uint32_t kMaxTextureSetIndicesPerMesh = 4096;
constexpr std::uint32_t kMaxEnvMapCoefficientsPerMesh = 4096;
constexpr std::size_t kMaxStringBytes = 4096;

bool rangeFits(std::uint64_t size, std::uint64_t offset,
               std::uint64_t count) noexcept {
    return offset <= size && count <= size - offset;
}

bool addOffset(std::uint64_t base, std::uint64_t delta,
               std::uint64_t& result) noexcept {
    if (delta > std::numeric_limits<std::uint64_t>::max() - base) return false;
    result = base + delta;
    return true;
}

bool readU16(const BinaryReader& reader, std::uint64_t offset,
             std::uint16_t& value) noexcept {
    return reader.readU16LE(offset, value);
}

bool readU32(const BinaryReader& reader, std::uint64_t offset,
             std::uint32_t& value) noexcept {
    return reader.readU32LE(offset, value);
}

bool readI32(const BinaryReader& reader, std::uint64_t offset,
             std::int32_t& value) noexcept {
    std::uint32_t bits = 0;
    if (!readU32(reader, offset, bits)) return false;
    std::memcpy(&value, &bits, sizeof(value));
    return true;
}

bool readFiniteF32(const BinaryReader& reader, std::uint64_t offset,
                   float& value) noexcept {
    return reader.readF32LE(offset, value) && std::isfinite(value);
}

// Serialized pointers are relative to the address of the pointer field.
// The low two bits are flags. Zero and 0x80000000 are null encodings.
bool resolveRelative(const BinaryReader& reader, std::uint64_t field,
                     std::uint64_t& target, bool& isNull) noexcept {
    std::uint32_t raw = 0;
    if (!readU32(reader, field, raw)) return false;

    if (raw == 0 || raw == 0x80000000U) {
        target = 0;
        isNull = true;
        return true;
    }

    const std::uint64_t delta = raw & 0xFFFFFFFCU;
    if (!addOffset(field, delta, target) || target >= reader.size()) return false;

    isNull = false;
    return true;
}

bool readRelativeString(const BinaryReader& reader, std::uint64_t field,
                        std::string& value, bool allowNull) {
    std::uint64_t target = 0;
    bool isNull = false;

    if (!resolveRelative(reader, field, target, isNull)) return false;

    if (isNull) {
        value.clear();
        return allowNull;
    }

    return reader.readCString(target, kMaxStringBytes, value);
}

bool pointerArray(const BinaryReader& reader, std::uint64_t field,
                  std::uint64_t count, std::uint64_t elementSize,
                  std::uint64_t& target, bool allowEmpty) noexcept {
    bool isNull = false;

    if (!resolveRelative(reader, field, target, isNull)) return false;
    if (count == 0) return allowEmpty;

    if (isNull || elementSize == 0
        || count > std::numeric_limits<std::uint64_t>::max() / elementSize) {
        return false;
    }

    return rangeFits(reader.size(), target, count * elementSize);
}

bool isDebugFill(std::uint32_t raw) noexcept {
    return (raw & 0xFFFF0000U) == 0xBAAD0000U;
}

bool validParentTree(const std::vector<ModelPivot>& pivots) {
    std::vector<std::uint8_t> state(pivots.size(), 0);

    for (std::size_t start = 0; start < pivots.size(); ++start) {
        if (state[start] == 2) continue;

        std::vector<std::size_t> chain;
        std::size_t current = start;

        while (current < pivots.size() && state[current] == 0) {
            state[current] = 1;
            chain.push_back(current);

            const auto parent = pivots[current].parentIndex;
            if (parent < 0) {
                current = pivots.size();
                break;
            }

            current = static_cast<std::size_t>(parent);
        }

        if (current < pivots.size() && state[current] == 1) return false;

        for (const auto node : chain) state[node] = 2;
    }

    return true;
}

std::uint16_t readU16Bytes(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>(
        p[0] | (std::uint16_t{p[1]} << 8));
}

std::uint32_t readU32Bytes(const std::uint8_t* p) noexcept {
    return std::uint32_t{p[0]}
         | (std::uint32_t{p[1]} << 8)
         | (std::uint32_t{p[2]} << 16)
         | (std::uint32_t{p[3]} << 24);
}

std::int32_t readI32Bytes(const std::uint8_t* p) noexcept {
    const auto bits = readU32Bytes(p);
    std::int32_t value = 0;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

float readF32Bytes(const std::uint8_t* p) noexcept {
    const auto bits = readU32Bytes(p);
    float value = 0.0F;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

bool readVertex(const std::uint8_t* bytes, std::uint16_t stride,
                ModelVertex& vertex) noexcept {
    for (std::size_t i = 0; i < 3; ++i) {
        vertex.position[i] = readF32Bytes(bytes + i * 4);
        vertex.normal[i] = readF32Bytes(bytes + 12 + i * 4);

        if (!std::isfinite(vertex.position[i])
            || !std::isfinite(vertex.normal[i])) {
            return false;
        }
    }

    if (stride == 36) {
        vertex.diffuse = readU32Bytes(bytes + 24);
        vertex.hasDiffuse = true;
        vertex.uv0 = {
            readF32Bytes(bytes + 28),
            readF32Bytes(bytes + 32)
        };
    } else {
        vertex.uv0 = {
            readF32Bytes(bytes + 24),
            readF32Bytes(bytes + 28)
        };

        if (stride == 40) {
            vertex.uv1 = {
                readF32Bytes(bytes + 32),
                readF32Bytes(bytes + 36)
            };
            vertex.hasUv1 = true;
        }
    }

    return std::isfinite(vertex.uv0[0])
        && std::isfinite(vertex.uv0[1])
        && (!vertex.hasUv1
            || (std::isfinite(vertex.uv1[0])
                && std::isfinite(vertex.uv1[1])));
}

bool readMesh(const BinaryReader& reader, std::uint64_t skinnedMesh,
              std::uint32_t pivotIndex, std::uint32_t pivotCount,
              std::uint64_t& totalVertices,
              std::uint64_t& totalIndices,
              std::uint64_t& totalGeometryBytes,
              ModelMesh& mesh, ArchiveIssue& issue) {
    mesh.pivotIndex = pivotIndex;

    std::uint64_t meshBuffer = 0;
    bool meshBufferNull = false;

    if (!resolveRelative(reader, skinnedMesh, meshBuffer, meshBufferNull)
        || meshBufferNull
        || !rangeFits(reader.size(), meshBuffer, kMeshBufferSize)) {
        issue = {"Invalid model MeshBuffer pointer", skinnedMesh};
        return false;
    }

    // TextureSetsReferencesList:
    // each entry contains two relative pointers:
    // TextureAsset pointer at +0 and name pointer at +4.
    std::uint32_t textureReferenceCount = 0;
    std::uint64_t textureReferenceList = 0;

    if (!readU32(reader, skinnedMesh + 0x0C, textureReferenceCount)
        || textureReferenceCount > kMaxTextureRefsPerMesh
        || !pointerArray(reader, skinnedMesh + 0x08,
                         textureReferenceCount, kTextureReferenceStride,
                         textureReferenceList, true)) {
        issue = {"Invalid model mesh texture-reference list", skinnedMesh + 0x08};
        return false;
    }

    mesh.textureReferences.reserve(textureReferenceCount);

    for (std::uint32_t i = 0; i < textureReferenceCount; ++i) {
        const auto entry = textureReferenceList
                         + std::uint64_t{i} * kTextureReferenceStride;

        ModelTextureReference reference;
        bool assetNull = false;

        if (!resolveRelative(reader, entry,
                             reference.textureAssetOffset, assetNull)) {
            issue = {"Invalid model mesh texture-asset pointer", entry};
            return false;
        }

        if (assetNull) reference.textureAssetOffset = 0;

        if (!readRelativeString(reader, entry + 4, reference.name, false)) {
            issue = {"Invalid model mesh texture-reference name", entry + 4};
            return false;
        }

        mesh.textureReferences.push_back(std::move(reference));
    }

    // TextureSetsList is a separate array of uint32 values.
    std::uint32_t textureSetCount = 0;
    std::uint64_t textureSetList = 0;

    if (!readU32(reader, skinnedMesh + 0x18, textureSetCount)
        || textureSetCount > kMaxTextureSetIndicesPerMesh
        || !pointerArray(reader, skinnedMesh + 0x14,
                         textureSetCount, 4, textureSetList, true)) {
        issue = {"Invalid model mesh texture-set list", skinnedMesh + 0x14};
        return false;
    }

    mesh.textureSetIndices.reserve(textureSetCount);

    for (std::uint32_t i = 0; i < textureSetCount; ++i) {
        std::uint32_t value = 0;
        const auto offset = textureSetList + std::uint64_t{i} * 4;

        if (!readU32(reader, offset, value)) {
            issue = {"Could not read model mesh texture-set index", offset};
            return false;
        }

        mesh.textureSetIndices.push_back(value);
    }

    // Preserve raw EnvMap coefficient bits until their runtime meaning
    // and exact interpretation are confirmed.
    std::uint32_t envMapCount = 0;
    std::uint64_t envMapList = 0;

    if (!readU32(reader, skinnedMesh + 0x28, envMapCount)
        || envMapCount > kMaxEnvMapCoefficientsPerMesh
        || !pointerArray(reader, skinnedMesh + 0x24,
                         envMapCount, 4, envMapList, true)) {
        issue = {"Invalid model mesh environment-map list", skinnedMesh + 0x24};
        return false;
    }

    mesh.envMapCoefficientBits.reserve(envMapCount);

    for (std::uint32_t i = 0; i < envMapCount; ++i) {
        std::uint32_t value = 0;
        const auto offset = envMapList + std::uint64_t{i} * 4;

        if (!readU32(reader, offset, value)) {
            issue = {"Could not read environment-map coefficient", offset};
            return false;
        }

        mesh.envMapCoefficientBits.push_back(value);
    }

    std::uint64_t vertexBuffer = 0;
    std::uint64_t indexBuffer = 0;
    bool vertexNull = false;
    bool indexNull = false;

    if (!resolveRelative(reader, meshBuffer + 0x0C, vertexBuffer, vertexNull)
        || !resolveRelative(reader, meshBuffer + 0x10, indexBuffer, indexNull)
        || vertexNull || indexNull
        || !rangeFits(reader.size(), vertexBuffer, 0x16)
        || !rangeFits(reader.size(), indexBuffer, 0x10)) {
        issue = {"Invalid model vertex or index buffer pointer", meshBuffer + 0x0C};
        return false;
    }

    std::int32_t vertexCountSigned = 0;
    std::int32_t vertexBytesSigned = 0;
    std::uint16_t stride = 0;
    std::uint64_t vertexData = 0;
    bool vertexDataNull = false;

    if (!readI32(reader, vertexBuffer, vertexCountSigned)
        || !readI32(reader, vertexBuffer + 0x0C, vertexBytesSigned)
        || !readU16(reader, vertexBuffer + 0x14, stride)
        || !resolveRelative(reader, vertexBuffer + 0x10, vertexData, vertexDataNull)
        || vertexCountSigned <= 0
        || static_cast<std::uint32_t>(vertexCountSigned) > kMaxVerticesPerMesh
        || (stride != 32 && stride != 36 && stride != 40)
        || vertexDataNull) {
        issue = {"Invalid model vertex-buffer header", vertexBuffer};
        return false;
    }

    const auto vertexCount = static_cast<std::uint32_t>(vertexCountSigned);
    const std::uint64_t expectedVertexBytes = std::uint64_t{vertexCount} * stride;

    if (vertexBytesSigned < 0
        || static_cast<std::uint64_t>(vertexBytesSigned) != expectedVertexBytes
        || !rangeFits(reader.size(), vertexData, expectedVertexBytes)
        || totalVertices > kMaxTotalVertices - vertexCount) {
        issue = {"Model vertex data size is inconsistent or exceeds limits",
                 vertexBuffer + 0x0C};
        return false;
    }

    totalVertices += vertexCount;

    std::int32_t indexCountSigned = 0;
    std::int32_t primitiveSigned = 0;
    std::uint64_t indexData = 0;
    bool indexDataNull = false;

    if (!readI32(reader, indexBuffer, indexCountSigned)
        || !readI32(reader, indexBuffer + 0x04, primitiveSigned)
        || !resolveRelative(reader, indexBuffer + 0x0C, indexData, indexDataNull)
        || indexCountSigned < 0
        || static_cast<std::uint32_t>(indexCountSigned) > kMaxIndicesPerMesh
        || primitiveSigned < 0 || primitiveSigned > 5
        || (indexCountSigned > 0 && indexDataNull)
        || !rangeFits(reader.size(), indexData,
                      std::uint64_t{static_cast<std::uint32_t>(indexCountSigned)} * 2)) {
        issue = {"Invalid model index-buffer header or data range", indexBuffer};
        return false;
    }

    const auto indexCount = static_cast<std::uint32_t>(indexCountSigned);
    const std::uint64_t indexBytes = std::uint64_t{indexCount} * 2;

    if (totalIndices > kMaxTotalIndices - indexCount) {
        issue = {"Model exceeds the total index limit", indexBuffer};
        return false;
    }

    totalIndices += indexCount;
    mesh.primitive = static_cast<ModelPrimitive>(primitiveSigned);

    std::uint32_t skinRaw = 0;
    std::uint32_t influenceRaw = 0;

    if (!readU32(reader, meshBuffer + 0x44, skinRaw)
        || !readU32(reader, meshBuffer + 0x48, influenceRaw)) {
        issue = {"Could not read model skinning pointers", meshBuffer + 0x44};
        return false;
    }

    std::uint64_t skinData = 0;
    std::uint64_t influenceData = 0;
    bool skinNull = false;
    bool influenceNull = false;

    const bool skinPointerValid =
        resolveRelative(reader, meshBuffer + 0x44, skinData, skinNull);
    const bool influencePointerValid =
        resolveRelative(reader, meshBuffer + 0x48, influenceData, influenceNull);

    const std::uint64_t skinRangeBytes =
        std::uint64_t{vertexCount} * kSkinRecordStride;
    const std::uint64_t influenceRangeBytes =
        std::uint64_t{vertexCount} * 2;

    const bool skinRangesFit =
        skinPointerValid && influencePointerValid
        && !skinNull && !influenceNull
        && rangeFits(reader.size(), skinData, skinRangeBytes)
        && rangeFits(reader.size(), influenceData, influenceRangeBytes);

    const bool debugPlaceholders =
        isDebugFill(skinRaw) && isDebugFill(influenceRaw);

    const bool bothNull =
        skinPointerValid && influencePointerValid && skinNull && influenceNull;

    if (skinRangesFit) {
        mesh.skinned = true;
    } else if (bothNull || debugPlaceholders) {
        mesh.skinned = false;
    } else {
        issue = {"Model skinning pointers are partially initialized or out of range",
                 meshBuffer + 0x44};
        return false;
    }

    const std::uint64_t skinBytes =
        mesh.skinned ? std::uint64_t{vertexCount} * kSkinRecordStride : 0;
    const std::uint64_t influenceBytes =
        mesh.skinned ? std::uint64_t{vertexCount} * 2 : 0;

    const std::uint64_t geometryBytes =
        expectedVertexBytes + indexBytes + skinBytes + influenceBytes;

    if (geometryBytes > kMaxGeometryBytes - totalGeometryBytes) {
        issue = {"Model exceeds the total geometry byte limit", vertexData};
        return false;
    }

    totalGeometryBytes += geometryBytes;

    std::vector<std::uint8_t> vertexBytes;
    std::vector<std::uint8_t> indexBytesBuffer;
    std::vector<std::uint8_t> skinBytesBuffer;
    std::vector<std::uint8_t> influenceBytesBuffer;

    try {
        vertexBytes.resize(static_cast<std::size_t>(expectedVertexBytes));
        indexBytesBuffer.resize(static_cast<std::size_t>(indexBytes));

        if (mesh.skinned) {
            skinBytesBuffer.resize(static_cast<std::size_t>(skinBytes));
            influenceBytesBuffer.resize(static_cast<std::size_t>(influenceBytes));
        }

        mesh.vertices.resize(vertexCount);
        mesh.indices.resize(indexCount);

        if (mesh.skinned) mesh.skin.resize(vertexCount);
    } catch (const std::bad_alloc&) {
        issue = {"Not enough memory for model geometry", vertexData};
        return false;
    }

    if (!reader.readBytes(vertexData, vertexBytes.data(), vertexBytes.size())
        || (indexBytes
            && !reader.readBytes(indexData, indexBytesBuffer.data(),
                                 indexBytesBuffer.size()))
        || (mesh.skinned
            && (!reader.readBytes(skinData, skinBytesBuffer.data(),
                                  skinBytesBuffer.size())
                || !reader.readBytes(influenceData, influenceBytesBuffer.data(),
                                     influenceBytesBuffer.size())))) {
        issue = {"Could not read one or more model geometry buffers", vertexData};
        return false;
    }

    for (std::uint32_t i = 0; i < vertexCount; ++i) {
        const auto* vertex =
            vertexBytes.data() + static_cast<std::size_t>(i) * stride;

        if (!readVertex(vertex, stride, mesh.vertices[i])) {
            issue = {"Invalid or non-finite model vertex",
                     vertexData + std::uint64_t{i} * stride};
            return false;
        }

        if (mesh.skinned) {
            const auto* record =
                skinBytesBuffer.data()
                + static_cast<std::size_t>(i) * kSkinRecordStride;

            const auto influenceCount =
                readU16Bytes(influenceBytesBuffer.data()
                             + static_cast<std::size_t>(i) * 2);

            if (influenceCount == 0 || influenceCount > 4) {
                issue = {"Invalid model vertex influence count",
                         influenceData + std::uint64_t{i} * 2};
                return false;
            }

            auto& skin = mesh.skin[i];
            skin.influenceCount = static_cast<std::uint8_t>(influenceCount);

            float weightSum = 0.0F;

            for (std::uint32_t j = 0; j < 4; ++j) {
                const auto joint = readI32Bytes(record + 0x20 + j * 4);
                const auto weight = readF32Bytes(record + 0x40 + j * 4);

                if (!std::isfinite(weight)) {
                    issue = {"Invalid model skin weight",
                             skinData + std::uint64_t{i} * kSkinRecordStride
                             + 0x40 + j * 4};
                    return false;
                }

                if (j < influenceCount) {
                    if (joint < 0
                        || static_cast<std::uint32_t>(joint) >= pivotCount
                        || weight < 0.0F) {
                        issue = {"Model skin joint or weight is out of range",
                                 skinData + std::uint64_t{i} * kSkinRecordStride
                                 + 0x20 + j * 4};
                        return false;
                    }

                    skin.joints[j] = static_cast<std::uint32_t>(joint);
                    skin.weights[j] = weight;
                    weightSum += weight;
                }
            }

            if (!std::isfinite(weightSum) || weightSum <= 1.0e-8F) {
                issue = {"Model skin weights have zero or invalid total",
                         skinData + std::uint64_t{i} * kSkinRecordStride + 0x40};
                return false;
            }

            for (std::uint32_t j = 0; j < influenceCount; ++j) {
                skin.weights[j] /= weightSum;
            }
        }
    }

    for (std::uint32_t i = 0; i < indexCount; ++i) {
        const auto index =
            readU16Bytes(indexBytesBuffer.data() + static_cast<std::size_t>(i) * 2);

        if (index >= vertexCount) {
            issue = {"Model index references a vertex outside the vertex buffer",
                     indexData + std::uint64_t{i} * 2};
            return false;
        }

        mesh.indices[i] = index;
    }

    std::uint32_t flags = 0;

    if (!readU32(reader, skinnedMesh + 0x38, flags)) {
        issue = {"Could not read model mesh flags", skinnedMesh + 0x38};
        return false;
    }

    mesh.lodLevel = flags & 0x1FU;
    return true;
}

} // namespace

bool ModelReader::read(const MainResources& main, const MainAssetInfo& asset,
                       ModelResource& output, ArchiveIssue& issue) const noexcept {
    issue = {};
    output = {};

    if (asset.type != MainAssetType::model) {
        issue = {"MAIN descriptor is not a model resource", asset.infoOffset};
        return false;
    }

    try {
        auto info = main.openInfo();

        if (!info) {
            issue = {"Could not open MAIN INFO region for model decoding",
                     asset.infoOffset};
            return false;
        }

        return read(*info, asset.infoOffset, asset.name, output, issue);
    } catch (const std::bad_alloc&) {
        issue = {"Not enough memory to open MAIN INFO region", asset.infoOffset};
        return false;
    } catch (...) {
        issue = {"Unexpected failure opening MAIN INFO region", asset.infoOffset};
        return false;
    }
}

bool ModelReader::read(const ByteSource& info, std::uint64_t modelInfoOffset,
                       std::string_view resourceName, ModelResource& output,
                       ArchiveIssue& issue) const noexcept {
    issue = {};
    output = {};

    try {
        const BinaryReader reader(info);

        if (!rangeFits(reader.size(), modelInfoOffset, kModelHeaderSize)) {
            issue = {"ModelAsset header exceeds MAIN INFO bounds", modelInfoOffset};
            return false;
        }

        if (!resourceName.empty()) {
            output.name.assign(resourceName.data(), resourceName.size());
        }

        std::int32_t textureCountSigned = 0;
        std::int32_t pivotCountSigned = 0;

        if (!readI32(reader, modelInfoOffset + 0x24, textureCountSigned)
            || !readI32(reader, modelInfoOffset + 0x34, pivotCountSigned)
            || textureCountSigned < 0
            || static_cast<std::uint32_t>(textureCountSigned) > kMaxTextures
            || pivotCountSigned <= 0
            || static_cast<std::uint32_t>(pivotCountSigned) > kMaxPivots) {
            issue = {"Invalid ModelAsset texture or pivot count",
                     modelInfoOffset + 0x24};
            output = {};
            return false;
        }

        std::uint64_t textureList = 0;

        if (!pointerArray(reader, modelInfoOffset + 0x20,
                          static_cast<std::uint32_t>(textureCountSigned),
                          kTextureReferenceStride, textureList, true)) {
            issue = {"Invalid ModelAsset texture-reference list",
                     modelInfoOffset + 0x20};
            output = {};
            return false;
        }

        output.textures.reserve(static_cast<std::size_t>(textureCountSigned));

        for (std::int32_t i = 0; i < textureCountSigned; ++i) {
            std::string textureName;

            const auto entry =
                textureList + static_cast<std::uint64_t>(i) * kTextureReferenceStride;

            if (!readRelativeString(reader, entry + 4, textureName, false)) {
                issue = {"Invalid model texture name pointer", entry + 4};
                output = {};
                return false;
            }

            output.textures.push_back(std::move(textureName));
        }

        std::uint64_t pivotList = 0;

        if (!pointerArray(reader, modelInfoOffset + 0x30,
                          static_cast<std::uint32_t>(pivotCountSigned),
                          kPivotStride, pivotList, false)) {
            issue = {"Invalid ModelAsset pivot list", modelInfoOffset + 0x30};
            output = {};
            return false;
        }

        output.pivots.reserve(static_cast<std::size_t>(pivotCountSigned));

        for (std::int32_t i = 0; i < pivotCountSigned; ++i) {
            const auto pivotOffset =
                pivotList + static_cast<std::uint64_t>(i) * kPivotStride;

            ModelPivot pivot;

            for (std::size_t axis = 0; axis < 3; ++axis) {
                if (!readFiniteF32(reader, pivotOffset + axis * 4,
                                   pivot.position[axis])) {
                    issue = {"Invalid model pivot position", pivotOffset + axis * 4};
                    output = {};
                    return false;
                }
            }

            for (std::size_t axis = 0; axis < 4; ++axis) {
                if (!readFiniteF32(reader, pivotOffset + 0x0C + axis * 4,
                                   pivot.rotation[axis])) {
                    issue = {"Invalid model pivot rotation",
                             pivotOffset + 0x0C + axis * 4};
                    output = {};
                    return false;
                }
            }

            if (!readRelativeString(reader, pivotOffset + 0x1C, pivot.name, true)
                || !readI32(reader, pivotOffset + 0x58, pivot.parentIndex)) {
                issue = {"Invalid model pivot name or parent field",
                         pivotOffset + 0x1C};
                output = {};
                return false;
            }

            if (pivot.parentIndex < -1
                || (pivot.parentIndex >= 0
                    && static_cast<std::uint32_t>(pivot.parentIndex)
                       >= static_cast<std::uint32_t>(pivotCountSigned))) {
                issue = {"Model pivot parent index is out of range",
                         pivotOffset + 0x58};
                output = {};
                return false;
            }

            std::int32_t meshCount = 0;

            if (!readI32(reader, pivotOffset + 0x28, meshCount)
                || meshCount < 0
                || static_cast<std::uint32_t>(meshCount) > kMaxMeshesPerPivot) {
                issue = {"Invalid model pivot mesh count", pivotOffset + 0x28};
                output = {};
                return false;
            }

            pivot.meshCount = static_cast<std::uint32_t>(meshCount);
            output.pivots.push_back(std::move(pivot));
        }

        if (!validParentTree(output.pivots)) {
            issue = {"Model pivot hierarchy contains a cycle", pivotList};
            output = {};
            return false;
        }

        std::uint64_t totalMeshes = 0;
        std::uint64_t totalVertices = 0;
        std::uint64_t totalIndices = 0;
        std::uint64_t totalGeometryBytes = 0;

        for (std::uint32_t pivotIndex = 0;
             pivotIndex < output.pivots.size(); ++pivotIndex) {
            const auto pivotOffset =
                pivotList + std::uint64_t{pivotIndex} * kPivotStride;

            const auto meshCount = output.pivots[pivotIndex].meshCount;
            if (meshCount == 0) continue;

            std::uint64_t skinnedMeshList = 0;

            if (!pointerArray(reader, pivotOffset + 0x24, meshCount,
                              kSkinnedMeshStride, skinnedMeshList, false)
                || totalMeshes > kMaxTotalMeshes - meshCount) {
                issue = {"Invalid model pivot SkinnedMeshBuffer list",
                         pivotOffset + 0x24};
                output = {};
                return false;
            }

            totalMeshes += meshCount;

            for (std::uint32_t meshIndex = 0;
                 meshIndex < meshCount; ++meshIndex) {
                ModelMesh mesh;

                const auto record =
                    skinnedMeshList + std::uint64_t{meshIndex} * kSkinnedMeshStride;

                if (!readMesh(reader, record, pivotIndex,
                              static_cast<std::uint32_t>(pivotCountSigned),
                              totalVertices, totalIndices, totalGeometryBytes,
                              mesh, issue)) {
                    output = {};
                    return false;
                }

                output.meshes.push_back(std::move(mesh));
            }
        }

        return true;
    } catch (const std::bad_alloc&) {
        output = {};
        issue = {"Not enough memory to decode model resource", modelInfoOffset};
        return false;
    } catch (...) {
        output = {};
        issue = {"Unexpected failure while decoding model resource", modelInfoOffset};
        return false;
    }
}

} // namespace tod::assets
