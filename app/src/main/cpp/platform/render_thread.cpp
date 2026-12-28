#include "platform/render_thread.hpp"
#include "platform/egl_session.hpp"

#include <android/log.h>

#include <algorithm>
#include <chrono>
#include <exception>
#include <fstream>
#include <utility>

namespace tod {
namespace {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

constexpr auto kFramePeriod = 16ms;
constexpr auto kRetryDelay = 250ms;
constexpr char kTag[] = "TodRender";

} // namespace

RenderThread::RenderThread(std::string gameDataPath)
    : gameDataPath_(gameDataPath),
      data_(std::move(gameDataPath)) {
    // Truncate before starting the worker so early lifecycle events cannot be lost.
    try {
        std::ofstream log(gameDataPath_ + "/tod-diagnostics.log",
                          std::ios::out | std::ios::trunc);
        if (log) {
            log << "NATIVE_SESSION_CREATED\n---\n";
            log.flush();
        }
    } catch (...) {
    }
    worker_ = std::thread([this] { run(); });
}

RenderThread::~RenderThread() {
    shutdown();
}

std::string RenderThread::status() const {
    std::lock_guard lock(mutex_);
    return status_;
}

void RenderThread::recordEvent(const std::string& value) noexcept {
    try {
        std::lock_guard lock(logMutex_);
        std::ofstream log(gameDataPath_ + "/tod-diagnostics.log", std::ios::out | std::ios::app);
        if (log) {
            log << value << "\n---\n";
            log.flush();
        }
    } catch (...) {
    }
}

void RenderThread::setStatus(const char* value) {
    const std::string message = value ? value : "";
    bool changed = false;
    {
        std::lock_guard lock(mutex_);
        if (status_ != message) {
            status_ = message;
            changed = true;
        }
    }
    if (changed) {
        __android_log_print(ANDROID_LOG_INFO, kTag,
                            "Renderer status: %s", message.c_str());
        recordEvent("STATUS: " + message);
    }
}

void RenderThread::setWindow(WindowRef window) noexcept {
    std::unique_lock lock(mutex_);

    if (desired_.stopping) {
        if (!window) {
            changed_.wait(lock, [this] {
                return appliedRevision_ >= desired_.revision;
            });
        }
        return;
    }

    desired_.window = std::move(window);
    desired_.width = 0;
    desired_.height = 0;

    ++desired_.graphicsGeneration;

    const auto revision = ++desired_.revision;
    const bool attached = static_cast<bool>(desired_.window);
    const int width = desired_.width;
    const int height = desired_.height;
    changed_.notify_all();
    recordEvent(std::string("SURFACE_SET: attached=") + (attached ? "true" : "false")
                + ", revision=" + std::to_string(revision)
                + ", size=" + std::to_string(width) + "x" + std::to_string(height));

    if (!desired_.window) {
        changed_.wait(lock, [this, revision] {
            return appliedRevision_ >= revision;
        });
    }
}

void RenderThread::resize(int width, int height) noexcept {
    std::lock_guard lock(mutex_);

    if (desired_.stopping || !desired_.window) {
        return;
    }

    desired_.width = width;
    desired_.height = height;
    const auto revision = ++desired_.revision;
    changed_.notify_all();
    recordEvent("SURFACE_SIZE: " + std::to_string(width) + "x"
                + std::to_string(height) + ", revision=" + std::to_string(revision));
}

void RenderThread::setResumed(bool resumed) noexcept {
    std::unique_lock lock(mutex_);

    if (desired_.stopping) {
        if (!resumed) {
            changed_.wait(lock, [this] {
                return appliedRevision_ >= desired_.revision;
            });
        }
        return;
    }

    desired_.resumed = resumed;

    if (!resumed) {
        ++desired_.graphicsGeneration;
    }

    const auto revision = ++desired_.revision;
    changed_.notify_all();
    recordEvent(std::string("ACTIVITY_RESUMED: ") + (resumed ? "true" : "false")
                + ", revision=" + std::to_string(revision));

    if (!resumed) {
        changed_.wait(lock, [this, revision] {
            return appliedRevision_ >= revision;
        });
    }
}

void RenderThread::setProceduralAnimation(bool enabled) noexcept {
    proceduralAnimation_.store(enabled, std::memory_order_relaxed);
}

void RenderThread::setLoadTestEnabled(bool enabled) noexcept {
    loadTestEnabled_.store(enabled, std::memory_order_relaxed);
    recordEvent(std::string("LOAD_TEST: ") + (enabled ? "ON" : "OFF"));
}

void RenderThread::setRamPreviewEnabled(bool enabled) noexcept {
    ramPreviewEnabled_.store(enabled, std::memory_order_relaxed);
    recordEvent(std::string("RAM_PREVIEW_REQUEST: ") + (enabled ? "ON" : "OFF"));
    reloadResources();
}

void RenderThread::setOriginalAnimationEnabled(bool enabled) noexcept {
    originalAnimationEnabled_.store(enabled, std::memory_order_relaxed);
    recordEvent(std::string("ORIGINAL_ANIMATION_REQUEST: ")
                + (enabled ? "ON" : "OFF"));
}

void RenderThread::reloadResources() noexcept {
    std::lock_guard lock(mutex_);

    if (desired_.stopping) {
        return;
    }

    ++desired_.engineGeneration;
    ++desired_.revision;

    changed_.notify_all();
}

void RenderThread::shutdown() noexcept {
    std::call_once(shutdownOnce_, [this] {
        {
            std::lock_guard lock(mutex_);

            desired_.stopping = true;
            desired_.window.reset();

            ++desired_.revision;
        }

        changed_.notify_all();
        worker_.join();
    });
}

void RenderThread::run() noexcept {
    setStatus("ENGINE_INITIALIZING");

    setStatus("ENGINE_CREATE_BEGIN");
    try {
        engine_ = createEngine(data_, [this](const char* stage) {
            recordEvent(std::string("ENGINE_STAGE: ") + (stage ? stage : "UNKNOWN"));
        }, ramPreviewEnabled_.load(std::memory_order_relaxed));
        setStatus(engine_ ? "ENGINE_CREATE_OK" : "ENGINE_CREATE_EMPTY");
    } catch (const std::exception& error) {
        __android_log_print(
            ANDROID_LOG_ERROR, kTag,
            "Could not initialize engine: %s",
            error.what());
    } catch (...) {
        __android_log_print(
            ANDROID_LOG_ERROR, kTag,
            "Could not initialize engine");
    }

    if (!engine_) {
        setStatus("ENGINE_INIT_FAILED");

        {
            std::unique_lock lock(mutex_);

            while (!desired_.stopping) {
                changed_.wait(lock);

                appliedRevision_ = desired_.revision;
                changed_.notify_all();
            }
        }

        setStatus("STOPPED");
        return;
    }

    setStatus("WAITING_FOR_SURFACE");

    WindowRef retainedWindow;
    EglSession egl;

    auto wake = Clock::time_point::max();
    auto previousFrame = Clock::time_point{};

    std::uint64_t observedRevision = 0;
    std::uint64_t graphicsGeneration = 0;
    std::uint64_t engineGeneration = 0;

    int renderWidth = 0;
    int renderHeight = 0;

    double activeTime = 0.0;
    bool graphicsReady = false;

    const auto releaseGraphics = [&] {
        if (retainedWindow) {
            engine_->abandonGraphics();
            egl.reset();
            retainedWindow.reset();
        }

        graphicsReady = false;
        previousFrame = Clock::time_point{};
    };

    for (;;) {
        State state;

        {
            std::unique_lock lock(mutex_);

            const auto updated = [this, &observedRevision] {
                return desired_.revision != observedRevision;
            };

            if (wake == Clock::time_point::max()) {
                changed_.wait(lock, updated);
            } else {
                changed_.wait_until(lock, wake, updated);
            }

            state = desired_;
            observedRevision = state.revision;
        }

        recordEvent("STATE_CHECK: revision=" + std::to_string(state.revision)
                    + ", window=" + (state.window ? std::string("true") : std::string("false"))
                    + ", resumed=" + (state.resumed ? std::string("true") : std::string("false"))
                    + ", size=" + std::to_string(state.width) + "x"
                    + std::to_string(state.height)
                    + ", canRender=" + (state.canRender() ? std::string("true") : std::string("false")));

        if (!state.canRender() ||
            state.graphicsGeneration != graphicsGeneration) {

            releaseGraphics();
            graphicsGeneration = state.graphicsGeneration;
        }

        if (state.engineGeneration != engineGeneration) {
            releaseGraphics();

            setStatus("ENGINE_RELOADING");

            try {
                auto replacement = createEngine(data_, [this](const char* stage) {
                    recordEvent(std::string("ENGINE_RELOAD_STAGE: ") + (stage ? stage : "UNKNOWN"));
                }, ramPreviewEnabled_.load(std::memory_order_relaxed));

                if (replacement) {
                    engine_ = std::move(replacement);
                }
            } catch (const std::exception& error) {
                __android_log_print(
                    ANDROID_LOG_ERROR, kTag,
                    "Could not reload game resources: %s",
                    error.what());
            } catch (...) {
                __android_log_print(
                    ANDROID_LOG_ERROR, kTag,
                    "Could not reload game resources");
            }

            engineGeneration = state.engineGeneration;
        }

        {
            std::lock_guard lock(mutex_);
            appliedRevision_ = observedRevision;
        }

        changed_.notify_all();

        if (state.stopping) {
            releaseGraphics();

            if (!eglReleaseThread()) {
                __android_log_print(
                    ANDROID_LOG_ERROR, kTag,
                    "eglReleaseThread failed: 0x%04x",
                    eglGetError());
            }

            setStatus("STOPPED");
            return;
        }

        if (!state.canRender()) {
            if (!state.window) {
                setStatus("WAITING_FOR_SURFACE");
            } else if (!state.resumed) {
                setStatus("WAITING_FOR_RESUME");
            } else {
                setStatus("WAITING_FOR_SIZE");
            }

            wake = Clock::time_point::max();
            continue;
        }

        const auto frameStart = Clock::now();

        if (!graphicsReady) {
            retainedWindow = state.window;

            setStatus("EGL_ATTACHING");

            if (!egl.attach(retainedWindow.get(), gameDataPath_)) {
                setStatus("EGL_ATTACH_FAILED");

                releaseGraphics();
                wake = Clock::now() + kRetryDelay;
                continue;
            }

            setStatus("GRAPHICS_INITIALIZING");

            try {
                if (!engine_->createGraphics()) {
                    const char* reason = engine_->graphicsError();
                    setStatus(reason ? reason : "GRAPHICS_CREATE_FAILED");
                    releaseGraphics();
                    wake = Clock::now() + kRetryDelay;
                    continue;
                }
            } catch (const std::exception& error) {
                const std::string message =
                    std::string("GRAPHICS_CREATE_EXCEPTION: ") + error.what();
                __android_log_print(ANDROID_LOG_ERROR, kTag, "%s", message.c_str());
                setStatus(message.c_str());
                releaseGraphics();
                wake = Clock::now() + kRetryDelay;
                continue;
            } catch (...) {
                setStatus("GRAPHICS_CREATE_EXCEPTION: unknown exception");
                releaseGraphics();
                wake = Clock::now() + kRetryDelay;
                continue;
            }

            graphicsReady = true;

            renderWidth = 0;
            renderHeight = 0;
        }

        if (renderWidth != state.width ||
            renderHeight != state.height) {

            int width = 0;
            int height = 0;

            if (!egl.querySize(width, height)) {
                setStatus("EGL_QUERY_SIZE_FAILED");

                releaseGraphics();
                wake = Clock::now() + kRetryDelay;
                continue;
            }

            if (width != renderWidth ||
                height != renderHeight) {

                try {
                    engine_->resize(width, height);
                } catch (const std::exception& error) {
                    const std::string message =
                        std::string("RESIZE_EXCEPTION: ") + error.what();
                    __android_log_print(ANDROID_LOG_ERROR, kTag, "%s", message.c_str());
                    setStatus(message.c_str());
                    releaseGraphics();
                    wake = Clock::now() + kRetryDelay;
                    continue;
                } catch (...) {
                    setStatus("RESIZE_EXCEPTION: unknown exception");
                    releaseGraphics();
                    wake = Clock::now() + kRetryDelay;
                    continue;
                }

                renderWidth = width;
                renderHeight = height;
            }
        }

        const double delta =
            previousFrame == Clock::time_point{}
                ? 0.0
                : std::min(
                    std::chrono::duration<double>(
                        frameStart - previousFrame).count(),
                    0.25);

        previousFrame = frameStart;
        activeTime += delta;

        engine_->setProceduralAnimation(
            proceduralAnimation_.load(std::memory_order_relaxed));
        engine_->setLoadTestEnabled(
            loadTestEnabled_.load(std::memory_order_relaxed));
        engine_->setOriginalAnimationEnabled(
            originalAnimationEnabled_.load(std::memory_order_relaxed));
        try {
            engine_->render({delta, activeTime});
        } catch (const std::exception& error) {
            const std::string message =
                std::string("RENDER_EXCEPTION: ") + error.what();
            __android_log_print(ANDROID_LOG_ERROR, kTag, "%s", message.c_str());
            setStatus(message.c_str());
            releaseGraphics();
            wake = Clock::now() + kRetryDelay;
            continue;
        } catch (...) {
            setStatus("RENDER_EXCEPTION: unknown exception");
            releaseGraphics();
            wake = Clock::now() + kRetryDelay;
            continue;
        }

        if (!egl.swap()) {
            setStatus("EGL_SWAP_FAILED");

            releaseGraphics();
            wake = Clock::now() + kRetryDelay;
            continue;
        }

        engine_->onFramePresented();

        const char* diagnostic = engine_->diagnostics();
setStatus(
    diagnostic && diagnostic[0]
        ? diagnostic
        : "RENDERING");

        wake = frameStart + kFramePeriod;
    }
}

} // namespace tod
