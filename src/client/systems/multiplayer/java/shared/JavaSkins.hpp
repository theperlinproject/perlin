#pragma once
#include "network/JavaTextures.hpp"
#include "client/systems/model/EntityTracker.hpp"
#include <memory>
namespace perlin::java {
    std::shared_ptr<const entity::SkinData> DownloadTextures(const Textures& textures);
}
