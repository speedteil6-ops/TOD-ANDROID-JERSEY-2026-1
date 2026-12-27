#include "platform/render_thread.hpp"
#include "assets/game_data.hpp"
#include "assets/archive_readers.hpp"
#include "assets/texture_asset_decoder.hpp"
#include "assets/model_reader.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <exception>
#include <limits>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>

#include <android/log.h>
#include <android/native_window_jni.h>
#include <jni.h>

namespace {

constexpr char kTag[] = "TodJni";

std::mutex registryMutex;
std::unordered_map<jlong, std::shared_ptr<tod::RenderThread>> renderers;
jlong nextHandle = 1;

std::shared_ptr<tod::RenderThread> findRenderer(jlong handle) {
    std::lock_guard lock(registryMutex);
    const auto found = renderers.find(handle);
    return found == renderers.end() ? nullptr : found->second;
}

} // namespace

extern "C" JNIEXPORT jstring JNICALL
Java_dev_todjersey_android_MainActivity_nativeValidateNaz(
    JNIEnv* env, jclass, jstring directory) {

    if (!directory) {
        return env->NewStringUTF("Missing game-data directory");
    }

    const char* chars = env->GetStringUTFChars(directory, nullptr);
    if (!chars) {
        return env->NewStringUTF("Cannot read directory path");
    }

    std::string root(chars);
    env->ReleaseStringUTFChars(directory, chars);

    try {
        tod::assets::GameData data(root);
        auto loaded = data.loadNaz("blocks.naz");

        if (!loaded.value) {
            const char* reason = loaded.issue.message
                ? loaded.issue.message : "NAZ decoder rejected archive";
            return env->NewStringUTF(reason);
        }

        std::size_t mainCount = 0;
        std::size_t parsedMain = 0;
        std::size_t failedMain = 0;
        std::uint64_t descriptors = 0;

        tod::assets::TodMainDecoder decoder;

        for (const auto& entry : loaded.value->entries()) {
            std::string lower = entry.path;

            std::transform(lower.begin(), lower.end(), lower.begin(),
                [](unsigned char c) {
                    return static_cast<char>(std::tolower(c));
                });

            if (lower.size() < 5 ||
                lower.compare(lower.size() - 5, 5, ".main") != 0) {
                continue;
            }

            ++mainCount;

            tod::assets::ArchiveIssue issue;
            auto source = loaded.value->openEntry(entry.path, issue);

            if (!source) {
                ++failedMain;
                continue;
            }

            auto main = decoder.decode(std::move(source), issue);

            if (main && main->header()) {
                ++parsedMain;
                descriptors += main->header()->fileCount;
            } else {
                ++failedMain;
            }
        }

        std::ostringstream result;

        result << (failedMain == 0 && mainCount > 0
                       ? "NAZ OK" : "NAZ PARTIAL")
               << "\nEntries: " << loaded.value->entries().size()
               << "\nMAIN found: " << mainCount
               << "\nMAIN parsed: " << parsedMain
               << "\nMAIN failed: " << failedMain
               << "\nResource descriptors: " << descriptors;

        return env->NewStringUTF(result.str().c_str());

    } catch (const std::exception& error) {
        return env->NewStringUTF(error.what());
    }
}

extern "C" JNIEXPORT jstring JNICALL
Java_dev_todjersey_android_MainActivity_nativeValidateTextures(
    JNIEnv* env, jclass, jstring directory) {

    if (!directory) {
        return env->NewStringUTF("Missing directory");
    }

    const char* chars = env->GetStringUTFChars(directory, nullptr);
    if (!chars) {
        return env->NewStringUTF("Cannot read directory");
    }

    std::string root(chars);
    env->ReleaseStringUTFChars(directory, chars);

    try {
        tod::assets::GameData data(root);
        auto archive = data.loadNaz("blocks.naz");

        if (!archive.value) {
            return env->NewStringUTF("Cannot load blocks.naz");
        }

        std::string sharedPath;

        for (const auto& entry : archive.value->entries()) {
            std::string lower = entry.path;

            std::transform(lower.begin(), lower.end(), lower.begin(),
                [](unsigned char c) {
                    return static_cast<char>(std::tolower(c));
                });

            if (lower.size() >= 5 &&
                lower.find("/shared/") != std::string::npos &&
                lower.compare(lower.size() - 5, 5, ".main") == 0) {
                sharedPath = entry.path;
                break;
            }
        }

        if (sharedPath.empty()) {
            std::ostringstream names;
            names << "Shared MAIN not found"
                  << "\nMAIN FILES FOUND:";

            for (const auto& entry : archive.value->entries()) {
                std::string lower = entry.path;

                std::transform(lower.begin(), lower.end(), lower.begin(),
                    [](unsigned char c) {
                        return static_cast<char>(std::tolower(c));
                    });

                if (lower.size() >= 5 &&
                    lower.compare(lower.size() - 5, 5, ".main") == 0) {
                    names << "\n" << entry.path;
                }
            }

            return env->NewStringUTF(names.str().c_str());
        }

        auto main = data.loadMain(*archive.value, sharedPath);

        if (!main.value) {
            return env->NewStringUTF("Cannot parse shared MAIN");
        }

        tod::assets::ArchiveIssue issue;
        auto assets = main.value->indexPcDescriptors(issue);

        if (!assets) {
            return env->NewStringUTF(
                "Cannot index shared MAIN descriptors");
        }

        std::size_t found = 0;
        std::size_t resolved = 0;
        std::size_t decoded = 0;
        std::size_t failed = 0;
        std::size_t bgra = 0;
        std::size_t dxt1 = 0;
        std::size_t other = 0;
        std::size_t nextPayload = 0;

        std::uint32_t firstWidth = 0;
        std::uint32_t firstHeight = 0;

        for (const auto& asset : *assets) {
            if (asset.type != tod::assets::MainAssetType::texture) {
                continue;
            }

            ++found;

            std::size_t payloadIndex = 0;
            tod::assets::TextureAssetInfo info{};

            if (!tod::assets::resolveTexturePayload(
                    *main.value, asset, nextPayload,
                    payloadIndex, info, issue)) {
                ++failed;
                continue;
            }

            ++resolved;

            if (info.format == 1) {
                ++bgra;
            } else if (info.format == 7) {
                ++dxt1;
            } else {
                ++other;
            }

            tod::assets::RgbaImage image;

            if (tod::assets::decodeTexturePayload(
                    *main.value, payloadIndex, info, image, issue)) {
                ++decoded;

                if (firstWidth == 0) {
                    firstWidth = info.width;
                    firstHeight = info.height;
                }
            } else {
                ++failed;
            }
        }

        std::ostringstream result;

        result << "TEXTURE TEST"
               << "\nFound: " << found
               << "\nResolved: " << resolved
               << "\nDecoded: " << decoded
               << "\nFailed: " << failed
               << "\nBGRA format 1: " << bgra
               << "\nDXT1 format 7: " << dxt1
               << "\nOther formats: " << other
               << "\nFirst size: " << firstWidth
               << "x" << firstHeight;

        return env->NewStringUTF(result.str().c_str());

    } catch (const std::exception& error) {
        return env->NewStringUTF(error.what());
    }
}

extern "C" JNIEXPORT jstring JNICALL
Java_dev_todjersey_android_MainActivity_nativeValidateModels(
    JNIEnv* env, jclass, jstring directory) {

    if (!directory) return env->NewStringUTF("Missing directory");

    const char* chars = env->GetStringUTFChars(directory, nullptr);
    if (!chars) return env->NewStringUTF("Cannot read directory");

    std::string root(chars);
    env->ReleaseStringUTFChars(directory, chars);

    try {
        tod::assets::GameData data(root);
        auto archive = data.loadNaz("blocks.naz");

        if (!archive.value)
            return env->NewStringUTF("Cannot load blocks.naz");

        tod::assets::ModelReader reader;

        std::size_t mainFiles = 0;
        std::size_t indexedMain = 0;
        std::size_t modelDescriptors = 0;
        std::size_t checked = 0;
        std::size_t parsed = 0;
        std::size_t failed = 0;
        std::size_t emptyModels = 0;

        std::uint64_t meshes = 0;
        std::uint64_t vertices = 0;
        std::uint64_t indices = 0;
        std::uint64_t skinnedMeshes = 0;

        std::ostringstream failures;
        std::ostringstream emptyList;

        std::size_t failureLines = 0;
        std::size_t emptyLines = 0;

        for (const auto& entry : archive.value->entries()) {
            std::string lower = entry.path;

            std::transform(lower.begin(), lower.end(), lower.begin(),
                [](unsigned char c) {
                    return static_cast<char>(std::tolower(c));
                });

            if (lower.size() < 5 ||
                lower.compare(lower.size() - 5, 5, ".main") != 0)
                continue;

            ++mainFiles;

            auto main = data.loadMain(*archive.value, entry.path);
            if (!main.value) continue;

            tod::assets::ArchiveIssue issue;
            auto assets = main.value->indexPcDescriptors(issue);
            if (!assets) continue;

            ++indexedMain;

            for (const auto& asset : *assets) {
                if (asset.type != tod::assets::MainAssetType::model)
                    continue;

                ++modelDescriptors;
                ++checked;

                tod::assets::ModelResource model;
                issue = {};

                if (!reader.read(*main.value, asset, model, issue)) {
                    ++failed;

                    if (failureLines < 20) {
                        if (failureLines) failures << "\n";

                        failures << asset.name
                                 << " | ERROR: "
                                 << (issue.message ? issue.message : "unknown")
                                 << " | OFFSET: " << issue.offset;

                        ++failureLines;
                    }

                    continue;
                }

                ++parsed;

                meshes += model.meshes.size();

                for (const auto& mesh : model.meshes) {
                    vertices += mesh.vertices.size();
                    indices += mesh.indices.size();

                    if (mesh.skinned)
                        ++skinnedMeshes;
                }

                if (model.meshes.empty()) {
                    ++emptyModels;

                    if (emptyLines < 10) {
                        if (emptyLines) emptyList << "\n";
                        emptyList << model.name
                                  << " | pivots: " << model.pivots.size();
                        ++emptyLines;
                    }
                }
            }
        }

        std::ostringstream result;

        result << "MODEL DIAGNOSTICS"
               << "\nMAIN files: " << mainFiles
               << "\nMAIN indexed: " << indexedMain
               << "\nModel descriptors: " << modelDescriptors
               << "\nChecked: " << checked
               << "\nParsed: " << parsed
               << "\nFailed: " << failed
               << "\nEmpty models: " << emptyModels
               << "\nMeshes: " << meshes
               << "\nVertices: " << vertices
               << "\nIndices: " << indices
               << "\nSkinned meshes: " << skinnedMeshes;

        if (failureLines)
            result << "\n\nFIRST FAILURES:\n" << failures.str();

        if (emptyLines)
            result << "\n\nEMPTY MODELS:\n" << emptyList.str();

        return env->NewStringUTF(result.str().c_str());

    } catch (const std::exception& error) {
        return env->NewStringUTF(error.what());
    } catch (...) {
        return env->NewStringUTF("Unexpected model validation failure");
    }
}

    const char* chars = env->GetStringUTFChars(directory, nullptr);
    if (!chars) {
        return env->NewStringUTF("Cannot read directory");
    }

    std::string root(chars);
    env->ReleaseStringUTFChars(directory, chars);

    try {
        tod::assets::GameData data(root);
        auto archive = data.loadNaz("blocks.naz");

        if (!archive.value) {
            return env->NewStringUTF("Cannot load blocks.naz");
        }

        tod::assets::ModelReader reader;

        std::size_t mainFiles = 0;
        std::size_t indexedMain = 0;
        std::size_t modelDescriptors = 0;
        std::size_t checked = 0;
        std::size_t parsed = 0;
        std::size_t failed = 0;

        std::uint64_t meshes = 0;
        std::uint64_t vertices = 0;
        std::uint64_t indices = 0;
        std::uint64_t skinnedMeshes = 0;

        std::ostringstream examples;

        for (const auto& entry : archive.value->entries()) {
            std::string lower = entry.path;
            std::transform(lower.begin(), lower.end(), lower.begin(),
                [](unsigned char c) {
                    return static_cast<char>(std::tolower(c));
                });

            if (lower.size() < 5 ||
                lower.compare(lower.size() - 5, 5, ".main") != 0) {
                continue;
            }

            ++mainFiles;

            auto main = data.loadMain(*archive.value, entry.path);
            if (!main.value) continue;

            tod::assets::ArchiveIssue issue;
            auto assets = main.value->indexPcDescriptors(issue);
            if (!assets) continue;

            ++indexedMain;

            for (const auto& asset : *assets) {
                if (asset.type != tod::assets::MainAssetType::model) {
                    continue;
                }

                ++modelDescriptors;

                if (checked >= 32) continue;
                ++checked;

                tod::assets::ModelResource model;

                if (!reader.read(*main.value, asset, model, issue)) {
                    ++failed;
                    continue;
                }

                ++parsed;
                meshes += model.meshes.size();

                for (const auto& mesh : model.meshes) {
                    vertices += mesh.vertices.size();
                    indices += mesh.indices.size();
                    if (mesh.skinned) ++skinnedMeshes;
                }

                if (parsed <= 8) {
                    if (parsed > 1) examples << "\n";
                    examples << model.name
                             << " | pivots " << model.pivots.size()
                             << " | meshes " << model.meshes.size();
                }
            }
        }

        std::ostringstream result;
        result << "MODEL TEST"
               << "\nMAIN files: " << mainFiles
               << "\nMAIN indexed: " << indexedMain
               << "\nModel descriptors: " << modelDescriptors
               << "\nChecked: " << checked
               << "\nParsed: " << parsed
               << "\nFailed: " << failed
               << "\nMeshes: " << meshes
               << "\nVertices: " << vertices
               << "\nIndices: " << indices
               << "\nSkinned meshes: " << skinnedMeshes;

        if (parsed) result << "\nModels:\n" << examples.str();

        return env->NewStringUTF(result.str().c_str());

    } catch (const std::exception& error) {
        return env->NewStringUTF(error.what());
    } catch (...) {
        return env->NewStringUTF("Unexpected model validation failure");
    }
}

extern "C" JNIEXPORT jstring JNICALL
Java_dev_todjersey_android_MainActivity_nativeGetRendererStatus(
    JNIEnv* env, jclass, jlong handle) {

    const auto renderer = findRenderer(handle);

    if (!renderer) {
        return env->NewStringUTF("RENDERER_NOT_FOUND");
    }

    const std::string currentStatus = renderer->status();
    return env->NewStringUTF(currentStatus.c_str());
}

extern "C" JNIEXPORT jlong JNICALL
Java_dev_todjersey_android_MainActivity_nativeCreate(
    JNIEnv* env, jclass, jstring directory) {

    if (!directory) {
        return 0;
    }

    try {
        const auto releaseChars = [env, directory](const char* chars) {
            env->ReleaseStringUTFChars(directory, chars);
        };

        std::unique_ptr<const char, decltype(releaseChars)> chars(
            env->GetStringUTFChars(directory, nullptr), releaseChars);

        if (!chars) {
            return 0;
        }

        auto renderer = std::make_shared<tod::RenderThread>(chars.get());

        std::lock_guard lock(registryMutex);

        if (nextHandle == std::numeric_limits<jlong>::max()) {
            return 0;
        }

        const jlong handle = nextHandle++;
        renderers.emplace(handle, std::move(renderer));

        return handle;

    } catch (const std::exception& error) {
        __android_log_print(
            ANDROID_LOG_ERROR, kTag,
            "Could not start renderer: %s", error.what());
        return 0;
    }
}

extern "C" JNIEXPORT void JNICALL
Java_dev_todjersey_android_MainActivity_nativeSetSurface(
    JNIEnv* env, jclass, jlong handle, jobject surface) {

    const auto renderer = findRenderer(handle);

    if (!renderer) {
        return;
    }

    tod::WindowRef window;

    try {
        if (surface) {
            if (auto* raw = ANativeWindow_fromSurface(env, surface)) {
                window = tod::WindowRef(raw, ANativeWindow_release);
            } else {
                __android_log_print(
                    ANDROID_LOG_WARN, kTag,
                    "Could not acquire surface window");
            }
        }
    } catch (const std::exception& error) {
        __android_log_print(
            ANDROID_LOG_ERROR, kTag,
            "Could not retain native window: %s", error.what());
    }

    renderer->setWindow(std::move(window));
}

extern "C" JNIEXPORT void JNICALL
Java_dev_todjersey_android_MainActivity_nativeResize(
    JNIEnv*, jclass, jlong handle, jint width, jint height) {

    if (const auto renderer = findRenderer(handle)) {
        renderer->resize(width, height);
    }
}

extern "C" JNIEXPORT void JNICALL
Java_dev_todjersey_android_MainActivity_nativeSetResumed(
    JNIEnv*, jclass, jlong handle, jboolean resumed) {

    if (const auto renderer = findRenderer(handle)) {
        renderer->setResumed(resumed == JNI_TRUE);
    }
}

extern "C" JNIEXPORT void JNICALL
Java_dev_todjersey_android_MainActivity_nativeReloadResources(
    JNIEnv*, jclass, jlong handle) {

    if (const auto renderer = findRenderer(handle)) {
        renderer->reloadResources();
    }
}

extern "C" JNIEXPORT void JNICALL
Java_dev_todjersey_android_MainActivity_nativeDestroy(
    JNIEnv*, jclass, jlong handle) {

    std::shared_ptr<tod::RenderThread> renderer;

    {
        std::lock_guard lock(registryMutex);

        const auto found = renderers.find(handle);

        if (found == renderers.end()) {
            return;
        }

        renderer = std::move(found->second);
        renderers.erase(found);
    }

    renderer->shutdown();
}
