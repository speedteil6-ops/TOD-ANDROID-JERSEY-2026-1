#pragma once

#include <memory>

namespace tod::assets { class GameData; }

namespace tod {

struct FrameTime {
    double deltaSeconds;
    double elapsedSeconds;
};

class Engine {
public:
    virtual ~Engine() = default;

    // These callbacks run on the render thread with a current GLES 3 context.
    virtual bool createGraphics() noexcept = 0;
    virtual void resize(int width, int height) noexcept = 0;
    virtual void render(FrameTime time) noexcept = 0;

    // Invalidate GPU handles. EGL may already have lost the context.
    virtual void abandonGraphics() noexcept = 0;
};

// Replace this factory when integrating Kapow. The data service outlives the engine.
std::unique_ptr<Engine> createEngine(const assets::GameData& data);

} // namespace tod
