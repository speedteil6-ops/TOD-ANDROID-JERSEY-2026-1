#pragma once

#include "engine/engine.hpp"

namespace tod::assets {
class GameData;
}

namespace tod {

std::unique_ptr<Engine> createBinkVideoEngine(
    const assets::GameData& data,
    const std::function<void(const char*)>& progress);

} // namespace tod
