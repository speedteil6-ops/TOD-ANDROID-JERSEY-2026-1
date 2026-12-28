#include "assets/model_reader.hpp"
#include "assets/resource_pipeline.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace tod::assets {
namespace {

constexpr std::uint64_t kModelHeaderSize = 0x38;
constexpr std::uint64_t kTextureReferenceStride = 0x08;
constexpr std::uint64_t kPivotStride = 0x7C;
constexpr std::uint64_t kSkinnedMeshStride = 0x3C;
constexpr std::uint64_t kMeshBufferMinimumSize = 0x4C;
constexpr std::uint64_t kVertexBufferMinimumSize = 0x16;
constexpr std::uint64_t kIndexBufferMinimumSize = 0x10;

constexpr std::uint32_t kMaxTextures = 4096;
constexpr std::uint32_t kMaxPivots = 4096;
constexpr std::uint32_t kMaxMeshesPerPivot = 4096;
constexpr std::uint64_t kMaxTotalMeshes = 65536;
constexpr std::uint32_t kMaxVerticesPerMesh = 200000;
constexpr std::uint64_t kMaxTotalVertices = 2000000;
constexpr std::uint32_t kMaxIndicesPerMesh = 4000000;
constexpr std::uint64_t kMaxTotalIndices = 8000000;
constexpr std::uint64_t kMaxGeometryBytes = 128ULL * 1024ULL * 1024ULL;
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

// Kapow relative offsets are signed and relative to the offset field itself.
// The low two bits are alignment flags; the resolved address is 4-byte aligned.
bool resolveRelative(const BinaryReader& reader, std::uint64_t field,
                     std::uint64_t& target, bool& isNull) noexcept {
    std::int32_t relative = 0;
    if (!readI32(reader, field, relative)) return false;

    if ((relative & ~std::int32_t{3}) == 0) {
        target = 0;
        isNull = true;
        return true;
    }

    std::uint64_t absolute = 0;
    if (relative < 0) {
        const auto magnitude =
            static_cast<std::uint64_t>(-static_cast<std::int64_t>(relative));
        if (magnitude > field) return false;
        absolute = field - magnitude;
    } else {
        if (!addOffset(field, static_cast<std::uint64_t>(relative), absolute)) {
            return false;
        }
    }

    target = absolute & ~std::uint64_t{3};
    isNull = false;
    return target < reader.size();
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
    if (count == 0) {
        target = 0;
        return allowEmpty;
    }

    bool isNull = false;
    if (!resolveRelative(reader, field, target, isNull) || isNull
        || elementSize == 0
        || count > std::numeric_limits<std::uint64_t>::max() / elementSize) {
        return false;
    }
    return rangeFits(reader.size(), target, count * elementSize);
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

float readF32Bytes(const std::uint8_t* p) noexcept {
    const auto bits = readU32Bytes(p);
    float value = 0.0F;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

struct VertexLayout {
    std::uint16_t stride;
    std::int16_t normalOffset;
    std::int16_t colorOffset;
    std::int16_t uv0Offset;
    std::int16_t uv1Offset;
};

// Layouts observed in the Kapow Noesis importer. Position is always XYZ at 0.
bool findVertexLayout(std::uint32_t fvf, std::uint16_t stride,
                      VertexLayout& layout) noexcept {
    layout = {stride, -1, -1, -1, -1};

    if (fvf == 0x044 && stride == 20) {
        layout.colorOffset = 16;
    } else if (fvf == 0x104 && stride == 24) {
        layout.uv0Offset = 16;
    } else if (fvf == 0x144 && stride == 28) {
        layout.colorOffset = 16; layout.uv0Offset = 20;
    } else if (fvf == 0x012 && stride == 24) {
        layout.normalOffset = 12;
    } else if (fvf == 0x042 && stride == 16) {
        layout.colorOffset = 12;
    } else if (fvf == 0x052 && stride == 28) {
        layout.normalOffset = 12; layout.colorOffset = 24;
    } else if (fvf == 0x112 && stride == 32) {
        layout.normalOffset = 12; layout.uv0Offset = 24;
    } else if (fvf == 0x212 && stride == 40) {
        layout.normalOffset = 12; layout.uv0Offset = 24; layout.uv1Offset = 32;
    } else if (fvf == 0x142 && stride == 24) {
        layout.colorOffset = 12; layout.uv0Offset = 16;
    } else if (fvf == 0x152 && stride == 36) {
        layout.normalOffset = 12; layout.colorOffset = 24; layout.uv0Offset = 28;
    } else if (fvf == 0x112 && stride == 48) {
        layout.normalOffset = 12; layout.uv0Offset = 24;
    } else if (fvf == 0x012 && stride == 40) {
        layout.normalOffset = 12;
    } else {
        return false;
    }
    return true;
}

bool readVertex(const std::uint8_t* bytes, const VertexLayout& layout,
                ModelVertex& vertex) noexcept {
    for (std::size_t axis = 0; axis < 3; ++axis) {
        vertex.position[axis] = readF32Bytes(bytes + axis * 4);
        if (!std::isfinite(vertex.position[axis])) return false;
    }

    if (layout.normalOffset >= 0) {
        for (std::size_t axis = 0; axis < 3; ++axis) {
            vertex.normal[axis] =
                readF32Bytes(bytes + layout.normalOffset + axis * 4);
            if (!std::isfinite(vertex.normal[axis])) return false;
        }
    }

    if (layout.colorOffset >= 0) {
        vertex.diffuse = readU32Bytes(bytes + layout.colorOffset);
        vertex.hasDiffuse = true;
    }

    if (layout.uv0Offset >= 0) {
        vertex.uv0 = {
            readF32Bytes(bytes + layout.uv0Offset),
            readF32Bytes(bytes + layout.uv0Offset + 4)
        };
        if (!std::isfinite(vertex.uv0[0]) || !std::isfinite(vertex.uv0[1])) {
            return false;
        }
    }

    if (layout.uv1Offset >= 0) {
        vertex.uv1 = {
            readF32Bytes(bytes + layout.uv1Offset),
            readF32Bytes(bytes + layout.uv1Offset + 4)
        };
        vertex.hasUv1 = true;
        if (!std::isfinite(vertex.uv1[0]) || !std::isfinite(vertex.uv1[1])) {
            return false;
        }
    }
    return true;
}

bool mapPrimitive(std::uint32_t topology, ModelPrimitive& primitive) noexcept {
    // Direct3D primitive type values used by Kapow.
    switch (topology) {
        case 1: primitive = ModelPrimitive::pointList; return true;
        case 2: primitive = ModelPrimitive::lineList; return true;
        case 3: primitive = ModelPrimitive::lineStrip; return true;
        case 4: primitive = ModelPrimitive::triangleList; return true;
        case 5: primitive = ModelPrimitive::triangleStrip; return true;
        case 6: primitive = ModelPrimitive::triangleFan; return true;
        default: return false;
    }
}

enum class SkinReadResult { rigid, skinned, invalid };

SkinReadResult tryReadSkin(const BinaryReader& reader, std::uint64_t meshBuffer,
                 std::uint32_t vertexCount, std::uint32_t pivotCount,
                 ModelMesh& mesh) {
    // The two skin streams are independent self-relative pointers in MeshBuffer:
    // +0x44 -> 96-byte records, +0x48 -> one u16 influence count per vertex.
    std::uint32_t skinPointerBits = 0;
    std::uint32_t influencePointerBits = 0;
    if (!readU32(reader, meshBuffer + 0x44, skinPointerBits)
        || !readU32(reader, meshBuffer + 0x48, influencePointerBits)) {
        return SkinReadResult::invalid;
    }

    const auto isDebugFill = [](std::uint32_t value) noexcept {
        return value == 0xBAADF00DU || value == 0xCDCDCDCDU
            || value == 0xDDDDDDDDU || value == 0xFEEEFEEEU
            || value == 0xCCCCCCCCU;
    };
    if (isDebugFill(skinPointerBits)
        || isDebugFill(influencePointerBits)) {
        return SkinReadResult::rigid;
    }

    std::uint64_t skinData = 0;
    std::uint64_t influenceData = 0;
    bool skinNull = false;
    bool influenceNull = false;
    if (!resolveRelative(reader, meshBuffer + 0x44, skinData, skinNull)
        || !resolveRelative(reader, meshBuffer + 0x48, influenceData, influenceNull)) {
        return SkinReadResult::invalid;
    }
    if (skinNull || influenceNull) {
        return SkinReadResult::rigid;
    }

    constexpr std::uint64_t kSkinStride = 0x60;
    constexpr std::uint64_t kInfluenceStride = 2;
    if (vertexCount > std::numeric_limits<std::uint64_t>::max() / kSkinStride
        || vertexCount > std::numeric_limits<std::uint64_t>::max() / kInfluenceStride) {
        return SkinReadResult::invalid;
    }
    const std::uint64_t skinBytes = std::uint64_t{vertexCount} * kSkinStride;
    const std::uint64_t influenceBytes =
        std::uint64_t{vertexCount} * kInfluenceStride;
    if (!rangeFits(reader.size(), skinData, skinBytes)
        || !rangeFits(reader.size(), influenceData, influenceBytes)) {
        return SkinReadResult::invalid;
    }

    std::vector<std::uint8_t> records(static_cast<std::size_t>(skinBytes));
    if (!reader.readBytes(skinData, records.data(), records.size())) return SkinReadResult::invalid;

    std::vector<ModelSkinWeights> decoded(vertexCount);
    for (std::uint32_t vertex = 0; vertex < vertexCount; ++vertex) {
        std::uint16_t influenceCount = 0;
        const std::uint64_t countOffset =
            influenceData + std::uint64_t{vertex} * kInfluenceStride;
        if (!readU16(reader, countOffset, influenceCount)
            || influenceCount == 0 || influenceCount > 4) {
            return SkinReadResult::invalid;
        }

        const auto* record =
            records.data() + static_cast<std::size_t>(vertex) * kSkinStride;
        std::array<std::uint32_t, 4> joints{};
        std::array<float, 4> weights{};
        float totalWeight = 0.0F;

        for (std::size_t i = 0; i < influenceCount; ++i) {
            std::int32_t joint = 0;
            const auto jointBits = readU32Bytes(record + 0x20 + i * 4);
            std::memcpy(&joint, &jointBits, sizeof(joint));
            const float weight = readF32Bytes(record + 0x40 + i * 4);
            if (joint < 0 || static_cast<std::uint32_t>(joint) >= pivotCount
                || !std::isfinite(weight) || weight < 0.0F || weight > 1.01F) {
                return SkinReadResult::invalid;
            }
            joints[i] = static_cast<std::uint32_t>(joint);
            weights[i] = weight;
            totalWeight += weight;
        }

        if (!std::isfinite(totalWeight) || totalWeight <= 1.0e-8F) {
            return SkinReadResult::invalid;
        }

        auto& skin = decoded[vertex];
        skin.influenceCount = static_cast<std::uint8_t>(influenceCount);
        for (std::size_t i = 0; i < influenceCount; ++i) {
            skin.joints[i] = joints[i];
            skin.weights[i] = weights[i] / totalWeight;
        }
    }

    mesh.skin = std::move(decoded);
    mesh.skinned = true;
    return SkinReadResult::skinned;
}

bool readMesh(const BinaryReader& reader, std::uint64_t skinnedMesh,
              std::uint32_t pivotIndex, std::uint32_t pivotCount,
              const std::vector<std::string>& modelTextures,
              std::uint64_t& totalVertices, std::uint64_t& totalIndices,
              std::uint64_t& totalGeometryBytes,
              ModelMesh& mesh, ArchiveIssue& issue) {
    mesh.pivotIndex = pivotIndex;

    // SkinnedMesh +0x38 stores flags; low five bits select the LOD.
    std::uint32_t meshFlags = 0;
    if (!readU32(reader, skinnedMesh + 0x38, meshFlags)) {
        issue = {"Could not read model mesh flags", skinnedMesh + 0x38};
        return false;
    }
    mesh.lodLevel = meshFlags & 0x1FU;

    // Kapow/Noesis uses material slot 0 when a submesh has no valid texture-set entry.
    if (!modelTextures.empty()) {
        mesh.textureIndex = 0;
    }

    std::uint64_t meshBuffer = 0;
    bool meshBufferNull = false;
    if (!resolveRelative(reader, skinnedMesh, meshBuffer, meshBufferNull)) {
        issue = {"Invalid model MeshBuffer pointer", skinnedMesh};
        return false;
    }
    if (meshBufferNull) return true; // Empty submesh entry.
    if (!rangeFits(reader.size(), meshBuffer, kMeshBufferMinimumSize)) {
        issue = {"Model MeshBuffer exceeds MAIN INFO bounds", meshBuffer};
        return false;
    }

    // SkinnedMesh +0x08/+0x0C is a pointer/count pair of texture-set indices.
    std::uint32_t textureSetCount = 0;
    std::uint64_t textureSetList = 0;
    if (!readU32(reader, skinnedMesh + 0x0C, textureSetCount)
        || textureSetCount > 4096
        || !pointerArray(reader, skinnedMesh + 0x08, textureSetCount, 4,
                         textureSetList, true)) {
        issue = {"Invalid model mesh texture-set list", skinnedMesh + 0x08};
        return false;
    }

    mesh.textureSetIndices.reserve(textureSetCount);
    for (std::uint32_t i = 0; i < textureSetCount; ++i) {
        std::uint32_t index = 0;
        const auto offset = textureSetList + std::uint64_t{i} * 4;
        if (!readU32(reader, offset, index)) {
            issue = {"Could not read model texture-set index", offset};
            return false;
        }
        mesh.textureSetIndices.push_back(index);

        if (index < modelTextures.size()) {
            ModelTextureReference reference;
            reference.name = modelTextures[index];
            mesh.textureReferences.push_back(std::move(reference));
        }
    }

    if (!mesh.textureSetIndices.empty()) {
        const auto first = mesh.textureSetIndices.front();
        if (first < modelTextures.size()) {
            mesh.textureIndex = static_cast<std::int32_t>(first);
        }
    }

    std::uint64_t vertexBuffer = 0;
    std::uint64_t indexBuffer = 0;
    bool vertexNull = false;
    bool indexNull = false;
    if (!resolveRelative(reader, meshBuffer + 0x0C, vertexBuffer, vertexNull)
        || !resolveRelative(reader, meshBuffer + 0x10, indexBuffer, indexNull)
        || vertexNull || indexNull
        || !rangeFits(reader.size(), vertexBuffer, kVertexBufferMinimumSize)
        || !rangeFits(reader.size(), indexBuffer, kIndexBufferMinimumSize)) {
        issue = {"Invalid model vertex or index buffer pointer", meshBuffer + 0x0C};
        return false;
    }

    std::uint32_t vertexCount = 0;
    std::uint32_t fvf = 0;
    std::uint32_t vertexBytes = 0;
    std::uint16_t stride = 0;
    std::uint64_t vertexData = 0;
    bool vertexDataNull = false;

    if (!readU32(reader, vertexBuffer, vertexCount)
        || !readU32(reader, vertexBuffer + 0x08, fvf)
        || !readU32(reader, vertexBuffer + 0x0C, vertexBytes)
        || !resolveRelative(reader, vertexBuffer + 0x10, vertexData, vertexDataNull)
        || !readU16(reader, vertexBuffer + 0x14, stride)
        || vertexCount == 0 || vertexCount > kMaxVerticesPerMesh
        || vertexDataNull) {
        issue = {"Invalid model vertex-buffer header", vertexBuffer};
        return false;
    }

    VertexLayout layout{};
    if (!findVertexLayout(fvf, stride, layout)) {
        issue = {"Unsupported model vertex format FVF/stride", vertexBuffer + 0x08};
        return false;
    }

    const std::uint64_t expectedVertexBytes = std::uint64_t{vertexCount} * stride;
    if (vertexBytes != expectedVertexBytes
        || !rangeFits(reader.size(), vertexData, expectedVertexBytes)
        || totalVertices > kMaxTotalVertices - vertexCount) {
        issue = {"Model vertex data size is inconsistent or exceeds limits",
                 vertexBuffer + 0x0C};
        return false;
    }

    std::uint32_t indexCount = 0;
    std::uint32_t topology = 0;
    std::uint64_t indexData = 0;
    bool indexDataNull = false;
    if (!readU32(reader, indexBuffer, indexCount)
        || !readU32(reader, indexBuffer + 0x08, topology)
        || !resolveRelative(reader, indexBuffer + 0x0C, indexData, indexDataNull)
        || indexCount > kMaxIndicesPerMesh
        || (indexCount > 0 && indexDataNull)
        || !rangeFits(reader.size(), indexData, std::uint64_t{indexCount} * 2)
        || !mapPrimitive(topology, mesh.primitive)) {
        issue = {"Invalid model index-buffer header or data range", indexBuffer};
        return false;
    }

    const std::uint64_t indexBytes = std::uint64_t{indexCount} * 2;
    if (totalIndices > kMaxTotalIndices - indexCount) {
        issue = {"Model exceeds the total index limit", indexBuffer};
        return false;
    }

    const std::uint64_t geometryBytes = expectedVertexBytes + indexBytes;
    if (geometryBytes > kMaxGeometryBytes - totalGeometryBytes) {
        issue = {"Model exceeds the total geometry byte limit", vertexData};
        return false;
    }

    std::vector<std::uint8_t> vertexBufferBytes(
        static_cast<std::size_t>(expectedVertexBytes));
    std::vector<std::uint8_t> indexBufferBytes(
        static_cast<std::size_t>(indexBytes));

    if (!reader.readBytes(vertexData, vertexBufferBytes.data(),
                          vertexBufferBytes.size())
        || (indexBytes != 0
            && !reader.readBytes(indexData, indexBufferBytes.data(),
                                 indexBufferBytes.size()))) {
        issue = {"Could not read model vertex or index data", vertexData};
        return false;
    }

    mesh.vertices.resize(vertexCount);
    mesh.indices.resize(indexCount);

    for (std::uint32_t i = 0; i < vertexCount; ++i) {
        const auto* bytes =
            vertexBufferBytes.data() + static_cast<std::size_t>(i) * stride;
        if (!readVertex(bytes, layout, mesh.vertices[i])) {
            issue = {"Invalid or non-finite model vertex",
                     vertexData + std::uint64_t{i} * stride};
            return false;
        }
    }

    for (std::uint32_t i = 0; i < indexCount; ++i) {
        const auto index =
            readU16Bytes(indexBufferBytes.data() + static_cast<std::size_t>(i) * 2);
        if (index >= vertexCount) {
            issue = {"Model index references a vertex outside the vertex buffer",
                     indexData + std::uint64_t{i} * 2};
            return false;
        }
        mesh.indices[i] = index;
    }

    // Skin records and influence counts are separate MeshBuffer streams.
    // Invalid/debug-fill pointers leave this mesh rigid without rejecting geometry.
    if (indexCount >= 3) {
        const auto skinResult =
            tryReadSkin(reader, meshBuffer, vertexCount, pivotCount, mesh);
        if (skinResult == SkinReadResult::invalid) {
            issue = {"Invalid model skinning records or influence data",
                     meshBuffer + 0x44};
            return false;
        }
    }

    totalVertices += vertexCount;
    totalIndices += indexCount;
    totalGeometryBytes += geometryBytes;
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
            return false;
        }

        std::uint64_t textureList = 0;
        if (!pointerArray(reader, modelInfoOffset + 0x20,
                          static_cast<std::uint32_t>(textureCountSigned),
                          kTextureReferenceStride, textureList, true)) {
            issue = {"Invalid ModelAsset texture-reference list",
                     modelInfoOffset + 0x20};
            return false;
        }

        output.textures.reserve(static_cast<std::size_t>(textureCountSigned));
        for (std::int32_t i = 0; i < textureCountSigned; ++i) {
            const auto entry =
                textureList + static_cast<std::uint64_t>(i) * kTextureReferenceStride;
            std::string textureName;
            if (!readRelativeString(reader, entry + 4, textureName, true)) {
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

            for (std::uint32_t meshIndex = 0; meshIndex < meshCount; ++meshIndex) {
                ModelMesh mesh;
                const auto record =
                    skinnedMeshList + std::uint64_t{meshIndex} * kSkinnedMeshStride;

                if (!readMesh(reader, record, pivotIndex,
                              static_cast<std::uint32_t>(pivotCountSigned),
                              output.textures, totalVertices, totalIndices,
                              totalGeometryBytes, mesh, issue)) {
                    output = {};
                    return false;
                }

                // Null MeshBuffer entries are intentionally omitted.
                if (!mesh.vertices.empty()) {
                    output.meshes.push_back(std::move(mesh));
                }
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
