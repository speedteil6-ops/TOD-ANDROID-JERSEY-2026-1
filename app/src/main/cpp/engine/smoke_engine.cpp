#include "engine/engine.hpp"
#include "assets/archive_readers.hpp"
#include "assets/texture_asset_decoder.hpp"
#include "assets/dxt1_decoder.hpp"

#include <GLES3/gl3.h>
#include <android/log.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace tod {
namespace {

constexpr char kTag[] = "TodTexture";
constexpr char kTextureName[] = "/data/Textures/Hud/LoadScreens/pc_lores/start_loadscreen.bmp";


bool loadStartTexture(
    const assets::GameData& data,
    assets::RgbaImage& image) noexcept {

    try {
        std::unique_ptr<assets::MainResources> mainResources;

        auto archiveResult = data.loadNaz("blocks.naz");

        if (archiveResult.value) {
            const assets::NazEntry* sharedEntry = nullptr;

            for (const auto& entry : archiveResult.value->entries()) {
                std::string path = entry.path;

                std::transform(path.begin(), path.end(), path.begin(),
                    [](unsigned char c) {
                        return static_cast<char>(std::tolower(c));
                    });

                if (path.find("/shared/") != std::string::npos
                    && path.size() >= 5
                    && path.compare(path.size() - 5, 5, ".main") == 0) {
                    sharedEntry = &entry;
                    break;
                }
            }

            if (sharedEntry) {
                auto result = data.loadMain(
                    *archiveResult.value, sharedEntry->path);
                mainResources = std::move(result.value);
            }
        }

        if (!mainResources) {
            auto result = data.loadMain("shared.main");
            mainResources = std::move(result.value);
        }

        if (!mainResources) {
            __android_log_print(
                ANDROID_LOG_ERROR, kTag,
                "Could not load shared.main");
            return false;
        }

        assets::ArchiveIssue issue;
        auto index = mainResources->indexPcDescriptors(issue);

        if (!index) {
            __android_log_print(
                ANDROID_LOG_ERROR, kTag,
                "MAIN descriptor index failed: %s",
                issue.message ? issue.message : "unknown error");
            return false;
        }

        std::size_t nextPayloadIndex = 0;

        for (const auto& asset : *index) {
            if (asset.type != assets::MainAssetType::texture) {
                continue;
            }

            std::size_t payloadIndex = 0;
            assets::TextureAssetInfo texture;

            if (!assets::resolveTexturePayload(
                    *mainResources,
                    asset,
                    nextPayloadIndex,
                    payloadIndex,
                    texture,
                    issue)) {
                __android_log_print(
                    ANDROID_LOG_ERROR, kTag,
                    "Texture payload mapping failed: %s",
                    issue.message ? issue.message : "unknown error");
                return false;
            }

            if (asset.name != kTextureName) {
                continue;
            }

            if (!assets::decodeTexturePayload(
                    *mainResources,
                    payloadIndex,
                    texture,
                    image,
                    issue)) {
                __android_log_print(
                    ANDROID_LOG_ERROR, kTag,
                    "Startup texture decode failed: %s",
                    issue.message ? issue.message : "unknown error");
                return false;
            }

            __android_log_print(
                ANDROID_LOG_INFO, kTag,
                "Startup texture loaded: %ux%u format %u payload %zu",
                image.width,
                image.height,
                texture.format,
                payloadIndex);

            return true;
        }

        __android_log_print(
            ANDROID_LOG_ERROR, kTag,
            "Startup texture not found");

    } catch (...) {
        __android_log_print(
            ANDROID_LOG_ERROR, kTag,
            "Unexpected startup texture loading error");
    }

    return false;
}

bool loadStartTexture(
    const assets::GameData& data,
    assets::RgbaImage& image) noexcept {

    try {
        std::unique_ptr<assets::MainResources> mainResources;

        auto archiveResult = data.loadNaz("blocks.naz");

        if (archiveResult.value) {
            const assets::NazEntry* sharedEntry = nullptr;

            for (const auto& entry : archiveResult.value->entries()) {
                std::string path = entry.path;

                std::transform(path.begin(), path.end(), path.begin(),
                    [](unsigned char c) {
                        return static_cast<char>(std::tolower(c));
                    });

                if (path.find("/shared/") != std::string::npos
                    && path.size() >= 5
                    && path.compare(path.size() - 5, 5, ".main") == 0) {
                    sharedEntry = &entry;
                    break;
                }
            }

            if (sharedEntry) {
                auto result = data.loadMain(
                    *archiveResult.value, sharedEntry->path);
                mainResources = std::move(result.value);
            }
        }

        if (!mainResources) {
            auto result = data.loadMain("shared.main");
            mainResources = std::move(result.value);
        }

        if (!mainResources) {
            __android_log_print(
                ANDROID_LOG_ERROR, kTag,
                "Could not load shared.main");
            return false;
        }

        assets::ArchiveIssue issue;
        auto index = mainResources->indexPcDescriptors(issue);

        if (!index) {
            __android_log_print(
                ANDROID_LOG_ERROR, kTag,
                "MAIN descriptor index failed: %s",
                issue.message ? issue.message : "unknown error");
            return false;
        }

        std::size_t nextPayloadIndex = 0;

        for (const auto& asset : *index) {
            if (asset.type != assets::MainAssetType::texture) {
                continue;
            }

            std::size_t payloadIndex = 0;
            assets::TextureAssetInfo texture;

            if (!assets::resolveTexturePayload(
                    *mainResources,
                    asset,
                    nextPayloadIndex,
                    payloadIndex,
                    texture,
                    issue)) {
                __android_log_print(
                    ANDROID_LOG_ERROR, kTag,
                    "Texture payload mapping failed: %s",
                    issue.message ? issue.message : "unknown error");
                return false;
            }

            if (asset.name != kTextureName) {
                continue;
            }

            if (!assets::decodeTexturePayload(
                    *mainResources,
                    payloadIndex,
                    texture,
                    image,
                    issue)) {
                __android_log_print(
                    ANDROID_LOG_ERROR, kTag,
                    "Startup texture decode failed: %s",
                    issue.message ? issue.message : "unknown error");
                return false;
            }

            __android_log_print(
                ANDROID_LOG_INFO, kTag,
                "Startup texture loaded: %ux%u format %u payload %zu",
                image.width,
                image.height,
                texture.format,
                payloadIndex);

            return true;
        }

        __android_log_print(
            ANDROID_LOG_ERROR, kTag,
            "Startup texture not found");

    } catch (...) {
        __android_log_print(
            ANDROID_LOG_ERROR, kTag,
            "Unexpected startup texture loading error");
    }

    return false;
}
 noexcept {
    try {
        std::unique_ptr<assets::MainResources> mainResources;
        auto archiveResult = data.loadNaz("blocks.naz");
        if (archiveResult.value) {
            const assets::NazEntry* sharedEntry = nullptr;
            for (const auto& entry : archiveResult.value->entries()) {
                std::string path = entry.path;
                std::transform(path.begin(), path.end(), path.begin(),
                    [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (path.find("/shared/") != std::string::npos
                    && path.size() >= 5 && path.compare(path.size() - 5, 5, ".main") == 0) {
                    sharedEntry = &entry;
                    break;
                }
            }
            if (sharedEntry) {
                auto mainResult = data.loadMain(*archiveResult.value, sharedEntry->path);
                mainResources = std::move(mainResult.value);
                if (!mainResources) {
                    __android_log_print(ANDROID_LOG_WARN, kTag, "shared MAIN in NAZ rejected: %s",
                        mainResult.issue.message ? mainResult.issue.message : "unknown error");
                }
            }
        } else {
            __android_log_print(ANDROID_LOG_INFO, kTag, "blocks.naz not available; trying bundled shared.main");
        }
        if (!mainResources) {
            auto directMain = data.loadMain("shared.main");
            mainResources = std::move(directMain.value);
            if (!mainResources) {
                __android_log_print(ANDROID_LOG_INFO, kTag, "No shared MAIN available: %s",
                    directMain.issue.message ? directMain.issue.message : "file not found");
                return false;
            }
        }
        assets::ArchiveIssue issue;
        auto index = mainResources->indexPcDescriptors(issue);
        if (!index) {
            __android_log_print(ANDROID_LOG_WARN, kTag, "MAIN descriptor index unavailable: %s",
                issue.message ? issue.message : "unknown error");
            return false;
        }

        for (std::size_t i = 0; i < index->size(); ++i) {
            const auto& asset = (*index)[i];
            if (asset.name != kTextureName) continue;
            if (asset.type != assets::MainAssetType::texture) {
                __android_log_print(ANDROID_LOG_WARN, kTag, "Startup resource has unexpected type");
                return false;
            }
            auto payload = mainResources->openPayload(i);
            if (!payload || !assets::decodeDxt1(*payload, kTextureWidth, kTextureHeight, image, issue)) {
                __android_log_print(ANDROID_LOG_WARN, kTag, "Startup texture decode failed: %s",
                    issue.message ? issue.message : "missing payload");
                return false;
            }
            __android_log_print(ANDROID_LOG_INFO, kTag,
                "Loaded %s (MAIN resource %zu, %ux%u, DXT1)",
                kTextureName, i, image.width, image.height);
            return true;
        }
        __android_log_print(ANDROID_LOG_WARN, kTag, "Startup texture path not found in shared MAIN");
    } catch (...) {
        __android_log_print(ANDROID_LOG_ERROR, kTag, "Unexpected error loading startup texture");
    }
    return false;
}

constexpr char kTextureVertex[] = R"(#version 300 es
precision highp float;
uniform float screenAspect;
out vec2 uv;
const vec2 positions[4] = vec2[](vec2(-1.0,-1.0), vec2(1.0,-1.0), vec2(-1.0,1.0), vec2(1.0,1.0));
const vec2 texcoords[4] = vec2[](vec2(0.0,1.0), vec2(1.0,1.0), vec2(0.0,0.0), vec2(1.0,0.0));
void main() {
    vec2 scale = vec2(min(1.0, 2.0 / screenAspect), min(1.0, screenAspect / 2.0));
    gl_Position = vec4(positions[gl_VertexID] * scale, 0.0, 1.0);
    uv = texcoords[gl_VertexID];
}
)";
constexpr char kTextureFragment[] = R"(#version 300 es
precision mediump float;
uniform sampler2D imageTexture;
in vec2 uv;
out vec4 pixel;
void main() { pixel = texture(imageTexture, uv); }
)";

GLuint compileShader(GLenum type, const char* source) noexcept {
    const GLuint shader = glCreateShader(type);
    if (!shader) return 0;
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok == GL_TRUE) return shader;
    char log[512]{};
    glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
    __android_log_print(ANDROID_LOG_ERROR, kTag, "Shader compile failed: %s", log);
    glDeleteShader(shader);
    return 0;
}

class LoadscreenEngine final : public Engine {
public:
    explicit LoadscreenEngine(assets::RgbaImage image) : image_(std::move(image)) {}

    bool createGraphics() noexcept override {
        const GLuint vs = compileShader(GL_VERTEX_SHADER, kTextureVertex);
        const GLuint fs = compileShader(GL_FRAGMENT_SHADER, kTextureFragment);
        if (!vs || !fs) {
            if (vs) glDeleteShader(vs);
            if (fs) glDeleteShader(fs);
            return false;
        }
        program_ = glCreateProgram();
        if (!program_) { glDeleteShader(vs); glDeleteShader(fs); return false; }
        glAttachShader(program_, vs);
        glAttachShader(program_, fs);
        glLinkProgram(program_);
        glDeleteShader(vs);
        glDeleteShader(fs);
        GLint linked = GL_FALSE;
        glGetProgramiv(program_, GL_LINK_STATUS, &linked);
        if (linked != GL_TRUE) {
            char log[512]{};
            glGetProgramInfoLog(program_, sizeof(log), nullptr, log);
            __android_log_print(ANDROID_LOG_ERROR, kTag, "Program link failed: %s", log);
            glDeleteProgram(program_); program_ = 0;
            return false;
        }
        aspectLocation_ = glGetUniformLocation(program_, "screenAspect");
        textureLocation_ = glGetUniformLocation(program_, "imageTexture");
        glGenVertexArrays(1, &vao_);
        glGenTextures(1, &texture_);
        if (!vao_ || !texture_ || aspectLocation_ < 0 || textureLocation_ < 0) return false;
        glBindTexture(GL_TEXTURE_2D, texture_);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(image_.width),
                     static_cast<GLsizei>(image_.height), 0, GL_RGBA, GL_UNSIGNED_BYTE,
                     image_.pixels.data());
        const GLenum uploadError = glGetError();
        if (uploadError != GL_NO_ERROR) {
            __android_log_print(ANDROID_LOG_ERROR, kTag,
                "Could not upload startup texture (GL error 0x%04x)", uploadError);
            return false;
        }
        __android_log_print(ANDROID_LOG_INFO, kTag,
            "Startup texture uploaded to GLES: %ux%u RGBA8", image_.width, image_.height);
        return true;
    }

    void resize(int width, int height) noexcept override {
        glViewport(0, 0, width, height);
        aspect_ = height > 0 ? static_cast<float>(width) / static_cast<float>(height) : 1.0F;
    }
    void render(FrameTime) noexcept override {
        glClearColor(0.0F, 0.0F, 0.0F, 1.0F);
        glClear(GL_COLOR_BUFFER_BIT);
        glUseProgram(program_);
        glUniform1f(aspectLocation_, aspect_);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, texture_);
        glUniform1i(textureLocation_, 0);
        glBindVertexArray(vao_);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
    void abandonGraphics() noexcept override {
        // EGL owns these handles; the context may already be gone.
        program_ = texture_ = vao_ = 0;
        aspectLocation_ = textureLocation_ = -1;
        aspect_ = 1.0F;
    }
private:
    assets::RgbaImage image_;
    GLuint program_ = 0, texture_ = 0, vao_ = 0;
    GLint aspectLocation_ = -1, textureLocation_ = -1;
    float aspect_ = 1.0F;
};

// A black diagnostic fallback is intentional: never show the old test triangle
// in place of the real Total Overdose startup image.
class FallbackEngine final : public Engine {
public:
    bool createGraphics() noexcept override { return true; }
    void resize(int width, int height) noexcept override { glViewport(0, 0, width, height); }
    void render(FrameTime) noexcept override {
        glClearColor(0.0F, 0.0F, 0.0F, 1.0F);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    void abandonGraphics() noexcept override {}
};

} // namespace

std::unique_ptr<Engine> createEngine(const assets::GameData& data) {
    assets::RgbaImage image;
    if (loadStartTexture(data, image)) {
        __android_log_print(ANDROID_LOG_INFO, kTag,
            "Startup image selected for rendering (%ux%u RGBA)", image.width, image.height);
        return std::make_unique<LoadscreenEngine>(std::move(image));
    }
    __android_log_print(ANDROID_LOG_ERROR, kTag,
        "Startup image unavailable; rendering black diagnostic fallback (not triangle)");
    return std::make_unique<FallbackEngine>();
}

} // namespace tod
