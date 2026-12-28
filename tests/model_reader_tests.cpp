#include "assets/model_reader.hpp"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

using namespace tod::assets;

namespace {

class MemorySource final : public ByteSource {
public:
    explicit MemorySource(std::vector<std::uint8_t> bytes) : bytes_(std::move(bytes)) {}
    std::uint64_t size() const noexcept override { return bytes_.size(); }
    bool readAt(std::uint64_t offset, void* destination, std::size_t count) const noexcept override {
        if (offset > bytes_.size() || count > bytes_.size() - offset || (count && !destination)) return false;
        if (count) std::memcpy(destination, bytes_.data() + static_cast<std::size_t>(offset), count);
        return true;
    }
    std::vector<std::uint8_t>& bytes() noexcept { return bytes_; }
private:
    std::vector<std::uint8_t> bytes_;
};

constexpr std::size_t kInfoSize = 0xB00;
constexpr std::uint32_t kTextureList = 0x100;
constexpr std::uint32_t kTextureName = 0x120;
constexpr std::uint32_t kPivot = 0x200;
constexpr std::uint32_t kPivotName = 0x280;
constexpr std::uint32_t kSkinnedMesh = 0x300;
constexpr std::uint32_t kTextureVector = 0x380;
constexpr std::uint32_t kMeshBuffer = 0x400;
constexpr std::uint32_t kVertexBuffer = 0x500;
constexpr std::uint32_t kIndexBuffer = 0x600;
constexpr std::uint32_t kSkinData = 0x700;
constexpr std::uint32_t kInfluenceData = 0x840;
constexpr std::uint32_t kVertexData = 0x900;
constexpr std::uint32_t kIndexData = 0xA00;

void putU16(std::vector<std::uint8_t>& b, std::size_t o, std::uint16_t v) {
    b[o] = static_cast<std::uint8_t>(v);
    b[o + 1] = static_cast<std::uint8_t>(v >> 8);
}
void putU32(std::vector<std::uint8_t>& b, std::size_t o, std::uint32_t v) {
    for (unsigned i = 0; i < 4; ++i) b[o + i] = static_cast<std::uint8_t>(v >> (i * 8));
}
void putI32(std::vector<std::uint8_t>& b, std::size_t o, std::int32_t v) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    putU32(b, o, bits);
}
void putF32(std::vector<std::uint8_t>& b, std::size_t o, float v) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    putU32(b, o, bits);
}
void putRelative(std::vector<std::uint8_t>& b, std::size_t field, std::size_t target,
                 std::uint32_t lowFlags = 0) {
    assert(target >= field);
    const auto delta = target - field;
    assert((delta & 3U) == 0 && delta <= 0xFFFFFFFCU);
    putU32(b, field, static_cast<std::uint32_t>(delta) | (lowFlags & 3U));
}
void putString(std::vector<std::uint8_t>& b, std::size_t offset, const std::string& value) {
    std::memcpy(b.data() + offset, value.c_str(), value.size() + 1);
}

MemorySource makeModel(std::uint16_t stride = 32, bool skinned = true) {
    std::vector<std::uint8_t> b(kInfoSize, 0);
    putRelative(b, 0x20, kTextureList);
    putI32(b, 0x24, 1);
    putRelative(b, 0x30, kPivot);
    putI32(b, 0x34, 1);

    putRelative(b, kTextureList + 4, kTextureName);
    putString(b, kTextureName, "/data/textures/body.bmp");

    putF32(b, kPivot + 0x00, 0.0F);
    putF32(b, kPivot + 0x04, 0.0F);
    putF32(b, kPivot + 0x08, 0.0F);
    putF32(b, kPivot + 0x0C, 0.0F);
    putF32(b, kPivot + 0x10, 0.0F);
    putF32(b, kPivot + 0x14, 0.0F);
    putF32(b, kPivot + 0x18, 1.0F);
    putRelative(b, kPivot + 0x1C, kPivotName);
    putString(b, kPivotName, "Root");
    putRelative(b, kPivot + 0x24, kSkinnedMesh);
    putI32(b, kPivot + 0x28, 1);
    putI32(b, kPivot + 0x58, -1);

    putRelative(b, kSkinnedMesh + 0x00, kMeshBuffer);
    putRelative(b, kSkinnedMesh + 0x08, kTextureVector);
    putI32(b, kSkinnedMesh + 0x0C, 1);
    putI32(b, kTextureVector, 0);
    putU32(b, kSkinnedMesh + 0x38, 2U);

    putRelative(b, kMeshBuffer + 0x0C, kVertexBuffer);
    putRelative(b, kMeshBuffer + 0x10, kIndexBuffer);
    if (skinned) {
        putRelative(b, kMeshBuffer + 0x44, kSkinData);
        putRelative(b, kMeshBuffer + 0x48, kInfluenceData);
    } else {
        putU32(b, kMeshBuffer + 0x44, 0xBAADF00DU);
        putU32(b, kMeshBuffer + 0x48, 0xBAADF00DU);
    }

    putI32(b, kVertexBuffer + 0x00, 3);
    const std::uint32_t fvf = stride == 32 ? 0x112U
        : (stride == 36 ? 0x152U : 0x212U);
    putU32(b, kVertexBuffer + 0x08, fvf);
    putI32(b, kVertexBuffer + 0x0C, 3 * stride);
    putRelative(b, kVertexBuffer + 0x10, kVertexData);
    putU16(b, kVertexBuffer + 0x14, stride);

    putI32(b, kIndexBuffer + 0x00, 3);
    putI32(b, kIndexBuffer + 0x08, 1); // D3DPT_TRIANGLELIST
    putRelative(b, kIndexBuffer + 0x0C, kIndexData);
    putU16(b, kIndexData + 0, 0);
    putU16(b, kIndexData + 2, 1);
    putU16(b, kIndexData + 4, 2);

    for (std::uint32_t i = 0; i < 3; ++i) {
        const auto v = kVertexData + i * stride;
        putF32(b, v + 0, static_cast<float>(i));
        putF32(b, v + 4, 0.0F);
        putF32(b, v + 8, 0.0F);
        putF32(b, v + 12, 0.0F);
        putF32(b, v + 16, 1.0F);
        putF32(b, v + 20, 0.0F);
        if (stride == 36) {
            putU32(b, v + 24, 0xFF112233U);
            putF32(b, v + 28, 0.25F);
            putF32(b, v + 32, 0.75F);
        } else {
            putF32(b, v + 24, 0.25F);
            putF32(b, v + 28, 0.75F);
            if (stride == 40) {
                putF32(b, v + 32, 0.5F);
                putF32(b, v + 36, 0.5F);
            }
        }
        if (skinned) {
            const auto skin = kSkinData + i * 96;
            putI32(b, skin + 0x20, 0);
            putF32(b, skin + 0x40, 1.0F);
            putU16(b, kInfluenceData + i * 2, 1);
        }
    }
    return MemorySource(std::move(b));
}

bool decode(MemorySource& source, ModelResource& model, ArchiveIssue& issue) {
    return ModelReader{}.read(source, 0, "/data/characters/test/test.model", model, issue);
}

void testValidSkinnedModel() {
    auto source = makeModel();
    ModelResource model;
    ArchiveIssue issue{};
    assert(decode(source, model, issue));
    assert(model.name == "/data/characters/test/test.model");
    assert(model.textures.size() == 1 && model.textures[0] == "/data/textures/body.bmp");
    assert(model.pivots.size() == 1 && model.pivots[0].name == "Root");
    assert(model.pivots[0].parentIndex == -1);
    assert(model.meshes.size() == 1);
    const auto& mesh = model.meshes[0];
    assert(mesh.skinned && mesh.vertices.size() == 3 && mesh.indices.size() == 3);
    assert(mesh.primitive == ModelPrimitive::triangleList);
    assert(mesh.textureIndex == 0 && mesh.lodLevel == 2);
    assert(mesh.skin.size() == 3 && mesh.skin[0].joints[0] == 0);
    assert(std::fabs(mesh.skin[0].weights[0] - 1.0F) < 0.0001F);
    assert(std::fabs(mesh.vertices[1].position[0] - 1.0F) < 0.0001F);
}

void testVertexLayouts() {
    for (const auto stride : {std::uint16_t{36}, std::uint16_t{40}}) {
        auto source = makeModel(stride, false);
        ModelResource model;
        ArchiveIssue issue{};
        assert(decode(source, model, issue));
        const auto& vertex = model.meshes[0].vertices[0];
        if (stride == 36) {
            assert(vertex.hasDiffuse && !vertex.hasUv1);
            assert(vertex.diffuse == 0xFF112233U);
            assert(std::fabs(vertex.uv0[0] - 0.25F) < 0.0001F);
        } else {
            assert(!vertex.hasDiffuse && vertex.hasUv1);
            assert(std::fabs(vertex.uv1[0] - 0.5F) < 0.0001F);
        }
    }
}

void testRigidMeshDebugPlaceholders() {
    auto source = makeModel(32, false);
    ModelResource model;
    ArchiveIssue issue{};
    assert(decode(source, model, issue));
    assert(!model.meshes[0].skinned && model.meshes[0].skin.empty());
}

void testRejectsBadPointersAndIndices() {
    {
        auto source = makeModel();
        putU32(source.bytes(), 0x30, 0xFFFFFFFCU);
        ModelResource model;
        ArchiveIssue issue{};
        assert(!decode(source, model, issue));
        assert(issue.message != nullptr);
    }
    {
        auto source = makeModel();
        putU16(source.bytes(), kIndexData + 4, 3);
        ModelResource model;
        ArchiveIssue issue{};
        assert(!decode(source, model, issue));
    }
}

void testRejectsInvalidHierarchyAndSkinning() {
    {
        auto source = makeModel();
        putI32(source.bytes(), kPivot + 0x58, 0);
        ModelResource model;
        ArchiveIssue issue{};
        assert(!decode(source, model, issue));
    }
    {
        auto source = makeModel();
        putI32(source.bytes(), kSkinData + 0x20, 1);
        ModelResource model;
        ArchiveIssue issue{};
        assert(!decode(source, model, issue));
    }
    {
        auto source = makeModel();
        putF32(source.bytes(), kSkinData + 0x40, -0.5F);
        ModelResource model;
        ArchiveIssue issue{};
        assert(!decode(source, model, issue));
    }
}

void testRejectsNonFiniteVertex() {
    auto source = makeModel();
    putF32(source.bytes(), kVertexData, std::numeric_limits<float>::quiet_NaN());
    ModelResource model;
    ArchiveIssue issue{};
    assert(!decode(source, model, issue));
}

} // namespace

int main() {
    testValidSkinnedModel();
    testVertexLayouts();
    testRigidMeshDebugPlaceholders();
    testRejectsBadPointersAndIndices();
    testRejectsInvalidHierarchyAndSkinning();
    testRejectsNonFiniteVertex();
    std::cout << "All model reader regression tests passed\n";
    return 0;
}
