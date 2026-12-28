#pragma once

#include "assets/game_data.hpp"
#include "engine/engine.hpp"

#include <android/native_window.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace tod {

using WindowRef = std::shared_ptr<ANativeWindow>;

class RenderThread {
public:
    explicit RenderThread(std::string gameDataPath);
    ~RenderThread();

    RenderThread(const RenderThread&) = delete;
    RenderThread& operator=(const RenderThread&) = delete;

    void setWindow(WindowRef window) noexcept;
    void resize(int width, int height) noexcept;
    void setResumed(bool resumed) noexcept;
    void reloadResources() noexcept;
    void setProceduralAnimation(bool enabled) noexcept;
    void setLoadTestEnabled(bool enabled) noexcept;
    void setRamPreviewEnabled(bool enabled) noexcept;
    void setOriginalAnimationEnabled(bool enabled) noexcept;
    void shutdown() noexcept;

    std::string status() const;

private:
    struct State {
        WindowRef window;
        int width = 0;
        int height = 0;
        bool resumed = false;
        bool stopping = false;
        std::uint64_t revision = 0;
        std::uint64_t graphicsGeneration = 0;
        std::uint64_t engineGeneration = 0;

        bool canRender() const noexcept {
            return resumed && window &&
                   width > 0 && height > 0 && !stopping;
        }
    };

    void run() noexcept;
    void setStatus(const char* value);
    void recordEvent(const std::string& value) noexcept;

    std::string gameDataPath_;
    assets::GameData data_;
    std::unique_ptr<Engine> engine_;

    mutable std::mutex mutex_;
    std::mutex logMutex_;
    std::condition_variable changed_;

    State desired_;
    std::string status_ = "WAITING_FOR_SURFACE";
    std::atomic<bool> proceduralAnimation_{false};
    std::atomic<bool> loadTestEnabled_{false};
    std::atomic<bool> ramPreviewEnabled_{false};
    std::atomic<bool> originalAnimationEnabled_{false};

    std::uint64_t appliedRevision_ = 0;
    std::once_flag shutdownOnce_;
    std::thread worker_;
};

} // namespace tod
