#pragma once

#include <functional>
#include <memory>

namespace tod::assets {
class GameData;
}

namespace tod {

struct FrameTime {
    double deltaSeconds;
    double elapsedSeconds;
};

class Engine {
public:
    virtual ~Engine() = default;

    virtual bool createGraphics() noexcept = 0;

    virtual const char* graphicsError() const noexcept {
        return "GRAPHICS_CREATE_FAILED";
    }

    virtual const char* diagnostics() const noexcept {
        return nullptr;
    }

    virtual void setProceduralAnimation(bool enabled) noexcept {
        (void)enabled;
    }

    // Enables a bounded diagnostic GPU workload; disabled by default.
    virtual void setLoadTestEnabled(bool enabled) noexcept {
        (void)enabled;
    }

    // Enables playback of a decoded original Kapow animation clip.
    virtual void setOriginalAnimationEnabled(bool enabled) noexcept {
        (void)enabled;
    }

    // Called only after a frame has been successfully presented.
    virtual void onFramePresented() noexcept {}

    virtual void resize(int width, int height) noexcept = 0;
    virtual void render(FrameTime time) noexcept = 0;
    virtual void abandonGraphics() noexcept = 0;
};

std::unique_ptr<Engine> createEngine(
    const assets::GameData& data,
    const std::function<void(const char*)>& progress,
    bool ramPreviewEnabled);

} // namespace tod
