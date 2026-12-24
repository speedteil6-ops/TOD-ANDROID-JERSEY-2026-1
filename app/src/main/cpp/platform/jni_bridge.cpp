#include "platform/render_thread.hpp"
#include "assets/game_data.hpp"
#include "assets/archive_readers.hpp"

#include <algorithm>
#include <cctype>
#include <sstream>

#include <android/log.h>
#include <android/native_window_jni.h>
#include <jni.h>

#include <exception>
#include <limits>
#include <unordered_map>
#include <utility>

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
Java_dev_todjersey_android_MainActivity_nativeValidateNaz(JNIEnv* env, jclass, jstring directory) {
    if (!directory) return env->NewStringUTF("Missing game-data directory");
    const char* chars = env->GetStringUTFChars(directory, nullptr);
    if (!chars) return env->NewStringUTF("Cannot read directory path");
    std::string root(chars);
    env->ReleaseStringUTFChars(directory, chars);
    try {
        tod::assets::GameData data(root);
        auto loaded = data.loadNaz("blocks.naz");
        if (!loaded.value) {
            const char* reason = loaded.issue.message ? loaded.issue.message : "NAZ decoder rejected archive";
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
                [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (lower.size() < 5 || lower.compare(lower.size() - 5, 5, ".main") != 0) continue;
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
        result << (failedMain == 0 && mainCount > 0 ? "NAZ OK" : "NAZ PARTIAL")
               << "\nEntries: " << loaded.value->entries().size()
               << "\nMAIN found: " << mainCount << "\nMAIN parsed: " << parsedMain
               << "\nMAIN failed: " << failedMain
               << "\nResource descriptors: " << descriptors;
        return env->NewStringUTF(result.str().c_str());
    } catch (const std::exception& error) {
        return env->NewStringUTF(error.what());
    }
}

extern "C" JNIEXPORT jlong JNICALL
Java_dev_todjersey_android_MainActivity_nativeCreate(JNIEnv* env, jclass, jstring directory) {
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
        __android_log_print(ANDROID_LOG_ERROR, kTag, "Could not start renderer: %s", error.what());
        return 0;
    }
}

extern "C" JNIEXPORT void JNICALL
Java_dev_todjersey_android_MainActivity_nativeSetSurface(JNIEnv* env, jclass, jlong handle,
                                                        jobject surface) {
    const auto renderer = findRenderer(handle);
    if (!renderer) {
        return;
    }

    tod::WindowRef window;
    try {
        if (surface) {
            // fromSurface returns one owned reference, adopted by the shared pointer.
            if (auto* raw = ANativeWindow_fromSurface(env, surface)) {
                window = tod::WindowRef(raw, ANativeWindow_release);
            } else {
                __android_log_print(ANDROID_LOG_WARN, kTag, "Could not acquire surface window");
            }
        }
    } catch (const std::exception& error) {
        __android_log_print(ANDROID_LOG_ERROR, kTag, "Could not retain native window: %s", error.what());
    }
    renderer->setWindow(std::move(window));
}

extern "C" JNIEXPORT void JNICALL
Java_dev_todjersey_android_MainActivity_nativeResize(JNIEnv*, jclass, jlong handle,
                                                     jint width, jint height) {
    if (const auto renderer = findRenderer(handle)) {
        renderer->resize(width, height);
    }
}

extern "C" JNIEXPORT void JNICALL
Java_dev_todjersey_android_MainActivity_nativeSetResumed(JNIEnv*, jclass, jlong handle,
                                                         jboolean resumed) {
    if (const auto renderer = findRenderer(handle)) {
        renderer->setResumed(resumed == JNI_TRUE);
    }
}

extern "C" JNIEXPORT void JNICALL
Java_dev_todjersey_android_MainActivity_nativeReloadResources(JNIEnv*, jclass, jlong handle) {
    if (const auto renderer = findRenderer(handle)) {
        renderer->reloadResources();
    }
}

extern "C" JNIEXPORT void JNICALL
Java_dev_todjersey_android_MainActivity_nativeDestroy(JNIEnv*, jclass, jlong handle) {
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
