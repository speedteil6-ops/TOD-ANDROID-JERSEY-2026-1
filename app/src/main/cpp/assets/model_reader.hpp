#pragma once

#include "assets/game_data.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace tod::assets {

enum class ModelPrimitive : std::uint32_t {
    triangleStrip = 0,
    triangleList = 1,
    triangleFan = 2,
    pointList = 3,
    lineList = 4,
    lineStrip = 5,
};

struct ModelVertex {
    std::array<float, 3> position{};
    std::array<float, 3> normal{};
    std::array<float, 2> uv0{};
    std::array<float, 2> uv1{};
    std::uint32_t diffuse = 0xFFFFFFFFU;
    bool hasDiffuse = false;
    bool hasUv1 = false;
};

struct ModelSkinWeights {
    std::array<std::uint32_t, 4> joints{};
    std::array<float, 4> weights{};
    std::uint8_t influenceCount = 0;
};

struct ModelPivot {
    std::array<float, 3> position{};
    std::array<float, 4> rotation{};
    std::string name;
    std::int32_t parentIndex = -1;
    std::uint32_t meshCount = 0;
};

struct ModelTextureReference {
    std::uint64_t textureAssetOffset = 0;
    std::string name;
};

struct ModelMesh {
    std::uint32_t pivotIndex = 0;

    // -1 means that no verified global texture mapping exists yet.
    std::int32_t textureIndex = -1;

    std::vector<ModelTextureReference> textureReferences;
    std::vector<std::uint32_t> textureSetIndices;

    // Raw 32-bit values are preserved until their exact runtime meaning is mapped.
    std::vector<std::uint32_t> envMapCoefficientBits;

    std::uint32_t lodLevel = 0;
    ModelPrimitive primitive = ModelPrimitive::triangleStrip;
    bool skinned = false;

    std::vector<ModelVertex> vertices;
    std::vector<std::uint16_t> indices;
    std::vector<ModelSkinWeights> skin;
};

struct ModelResource {
    std::string name;
    std::vector<std::string> textures;
    std::vector<ModelPivot> pivots;
    std::vector<ModelMesh> meshes;
};

class ModelReader final {
public:
    bool read(const ByteSource& info, std::uint64_t modelInfoOffset,
              std::string_view resourceName, ModelResource& output,
              ArchiveIssue& issue) const noexcept;

    bool read(const MainResources& main, const MainAssetInfo& asset,
              ModelResource& output, ArchiveIssue& issue) const noexcept;
};

} // namespace tod::assets
