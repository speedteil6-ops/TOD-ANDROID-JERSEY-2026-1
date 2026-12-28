#pragma once

#include "assets/model_reader.hpp"

#include <GLES3/gl3.h>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace tod {

// Context-bound GPU storage for one parsed Kapow model mesh.
// The owner must call release() while its GLES context is current, or
// abandon() after context loss. The destructor intentionally makes no GL calls.
class GlesMeshBuffer final {
public:
    GlesMeshBuffer() = default;
    ~GlesMeshBuffer() = default;

    GlesMeshBuffer(const GlesMeshBuffer&) = delete;
    GlesMeshBuffer& operator=(const GlesMeshBuffer&) = delete;

    GlesMeshBuffer(GlesMeshBuffer&& other) noexcept;
    GlesMeshBuffer& operator=(GlesMeshBuffer&& other) noexcept;

    bool upload(const assets::ModelMesh& mesh) noexcept;

    // Uploads an interleaved position/normal/UV0 stream for CPU-skinned meshes.
    // The vertex layout must match the private Vertex structure below.
    bool uploadDynamic(
        const void* vertexData,
        std::size_t vertexCount,
        const std::uint16_t* indices,
        std::size_t indexCount,
        assets::ModelPrimitive primitive) noexcept;

    // Replaces the complete dynamic vertex stream without rebuilding the VAO/EBO.
    bool updateVertices(
        const void* vertexData,
        std::size_t vertexCount) noexcept;

    void draw() const noexcept;

    // Call only with the owning GLES context current.
    void release() noexcept;

    // Call after EGL context loss; performs no GLES calls.
    void abandon() noexcept;

    bool ready() const noexcept { return vao_ != 0 && vertexCount_ > 0; }
    GLsizei vertexCount() const noexcept { return vertexCount_; }
    GLsizei indexCount() const noexcept { return indexCount_; }
    bool indexed() const noexcept { return indexCount_ > 0; }

private:
    struct Vertex {
        float position[3];
        float normal[3];
        float uv0[2];
    };

    static GLenum primitiveMode(assets::ModelPrimitive primitive) noexcept;
    void take(GlesMeshBuffer& other) noexcept;

    GLuint vao_ = 0;
    GLuint vertexBuffer_ = 0;
    GLuint indexBuffer_ = 0;
    GLenum mode_ = GL_TRIANGLE_STRIP;
    GLsizei vertexCount_ = 0;
    GLsizei indexCount_ = 0;
};

} // namespace tod
