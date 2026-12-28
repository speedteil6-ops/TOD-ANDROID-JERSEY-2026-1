#include "engine/gles_mesh_buffer.hpp"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <utility>

namespace tod {
namespace {

void clearPendingGlErrors() noexcept {
    // A lost GLES context may keep reporting GL_CONTEXT_LOST. Never spin forever.
    for (unsigned int i = 0; i < 16; ++i) {
        if (glGetError() == GL_NO_ERROR) break;
    }
}

GLenum consumeGlErrors() noexcept {
    GLenum firstError = GL_NO_ERROR;
    for (unsigned int i = 0; i < 16; ++i) {
        const GLenum error = consumeGlErrors();
        if (error == GL_NO_ERROR) break;
        if (firstError == GL_NO_ERROR) firstError = error;
    }
    return firstError;
}

bool fitsGlSize(std::size_t count, std::size_t elementSize) noexcept {
    if (elementSize != 0 &&
        count > static_cast<std::size_t>(
            std::numeric_limits<GLsizeiptr>::max()) / elementSize) {
        return false;
    }
    return true;
}

} // namespace

GlesMeshBuffer::GlesMeshBuffer(GlesMeshBuffer&& other) noexcept {
    take(other);
}

GlesMeshBuffer& GlesMeshBuffer::operator=(GlesMeshBuffer&& other) noexcept {
    if (this != &other) {
        // GPU objects are not deleted here because a move assignment may happen
        // after the source context has already been detached. The caller must
        // release() the destination before replacing live resources.
        abandon();
        take(other);
    }
    return *this;
}

void GlesMeshBuffer::take(GlesMeshBuffer& other) noexcept {
    vao_ = std::exchange(other.vao_, 0);
    vertexBuffer_ = std::exchange(other.vertexBuffer_, 0);
    indexBuffer_ = std::exchange(other.indexBuffer_, 0);
    mode_ = std::exchange(other.mode_, GL_TRIANGLE_STRIP);
    vertexCount_ = std::exchange(other.vertexCount_, 0);
    indexCount_ = std::exchange(other.indexCount_, 0);
}

GLenum GlesMeshBuffer::primitiveMode(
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

bool GlesMeshBuffer::upload(const assets::ModelMesh& mesh) noexcept {
    if (mesh.vertices.empty()) {
        release();
        return false;
    }

    std::vector<Vertex> vertices;
    try {
        vertices.resize(mesh.vertices.size());
        for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
            const auto& input = mesh.vertices[i];
            auto& output = vertices[i];
            std::copy(input.position.begin(), input.position.end(), output.position);
            std::copy(input.normal.begin(), input.normal.end(), output.normal);
            std::copy(input.uv0.begin(), input.uv0.end(), output.uv0);
        }
    } catch (...) {
        release();
        return false;
    }

    return uploadDynamic(
        vertices.data(), vertices.size(),
        mesh.indices.empty() ? nullptr : mesh.indices.data(),
        mesh.indices.size(), mesh.primitive);
}

bool GlesMeshBuffer::uploadDynamic(
    const void* vertexData,
    std::size_t vertexCount,
    const std::uint16_t* indices,
    std::size_t indexCount,
    assets::ModelPrimitive primitive) noexcept {
    release();

    if (vertexData == nullptr || vertexCount == 0
        || vertexCount > static_cast<std::size_t>(
            std::numeric_limits<GLsizei>::max())
        || indexCount > static_cast<std::size_t>(
            std::numeric_limits<GLsizei>::max())
        || (indexCount > 0 && indices == nullptr)
        || !fitsGlSize(vertexCount, sizeof(Vertex))
        || !fitsGlSize(indexCount, sizeof(std::uint16_t))) {
        return false;
    }

    GLuint vao = 0;
    GLuint vertexBuffer = 0;
    GLuint indexBuffer = 0;

    clearPendingGlErrors();

    glGenVertexArrays(1, &vao);
    glGenBuffers(1, &vertexBuffer);
    if (indexCount > 0) {
        glGenBuffers(1, &indexBuffer);
    }

    if (vao == 0 || vertexBuffer == 0
        || (indexCount > 0 && indexBuffer == 0)) {
        if (indexBuffer != 0) glDeleteBuffers(1, &indexBuffer);
        if (vertexBuffer != 0) glDeleteBuffers(1, &vertexBuffer);
        if (vao != 0) glDeleteVertexArrays(1, &vao);
        return false;
    }

    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vertexBuffer);
    glBufferData(
        GL_ARRAY_BUFFER,
        static_cast<GLsizeiptr>(vertexCount * sizeof(Vertex)),
        vertexData, GL_DYNAMIC_DRAW);

    constexpr GLsizei stride = static_cast<GLsizei>(sizeof(Vertex));
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(
        0, 3, GL_FLOAT, GL_FALSE, stride,
        reinterpret_cast<const void*>(offsetof(Vertex, position)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(
        1, 3, GL_FLOAT, GL_FALSE, stride,
        reinterpret_cast<const void*>(offsetof(Vertex, normal)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(
        2, 2, GL_FLOAT, GL_FALSE, stride,
        reinterpret_cast<const void*>(offsetof(Vertex, uv0)));

    if (indexCount > 0) {
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indexBuffer);
        glBufferData(
            GL_ELEMENT_ARRAY_BUFFER,
            static_cast<GLsizeiptr>(indexCount * sizeof(std::uint16_t)),
            indices, GL_STATIC_DRAW);
    }

    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    const GLenum error = glGetError();
    if (error != GL_NO_ERROR) {
        if (indexBuffer != 0) glDeleteBuffers(1, &indexBuffer);
        glDeleteBuffers(1, &vertexBuffer);
        glDeleteVertexArrays(1, &vao);
        return false;
    }

    vao_ = vao;
    vertexBuffer_ = vertexBuffer;
    indexBuffer_ = indexBuffer;
    mode_ = primitiveMode(primitive);
    vertexCount_ = static_cast<GLsizei>(vertexCount);
    indexCount_ = static_cast<GLsizei>(indexCount);
    return true;
}

bool GlesMeshBuffer::updateVertices(
    const void* vertexData,
    std::size_t vertexCount) noexcept {
    if (!ready() || vertexData == nullptr
        || vertexCount != static_cast<std::size_t>(vertexCount_)
        || !fitsGlSize(vertexCount, sizeof(Vertex))) {
        return false;
    }

    clearPendingGlErrors();
    glBindBuffer(GL_ARRAY_BUFFER, vertexBuffer_);
    glBufferSubData(
        GL_ARRAY_BUFFER, 0,
        static_cast<GLsizeiptr>(vertexCount * sizeof(Vertex)),
        vertexData);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    return consumeGlErrors() == GL_NO_ERROR;
}

void GlesMeshBuffer::draw() const noexcept {
    if (!ready()) return;

    glBindVertexArray(vao_);
    if (indexCount_ > 0) {
        glDrawElements(mode_, indexCount_, GL_UNSIGNED_SHORT, nullptr);
    } else {
        glDrawArrays(mode_, 0, vertexCount_);
    }
    glBindVertexArray(0);
}

void GlesMeshBuffer::release() noexcept {
    if (indexBuffer_ != 0) glDeleteBuffers(1, &indexBuffer_);
    if (vertexBuffer_ != 0) glDeleteBuffers(1, &vertexBuffer_);
    if (vao_ != 0) glDeleteVertexArrays(1, &vao_);
    abandon();
}

void GlesMeshBuffer::abandon() noexcept {
    vao_ = 0;
    vertexBuffer_ = 0;
    indexBuffer_ = 0;
    mode_ = GL_TRIANGLE_STRIP;
    vertexCount_ = 0;
    indexCount_ = 0;
}

} // namespace tod
