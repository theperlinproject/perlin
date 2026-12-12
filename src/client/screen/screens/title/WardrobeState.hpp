#pragma once
#include "client/systems/resources/SkinLoader.hpp"

#include <memory>
#include <mutex>

#include <chrono>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace perlin::screen {
    // The signed-in Java account's own capes, read from the Minecraft services API.
    struct JavaWardrobe {
        std::mutex mutex;
        std::string authPath, error;
        bool ready = false;
        struct Cape {
            std::string file, id, name;
        };
        std::vector<Cape> capes;
        std::string activeId, uploadedSkin, baseCape;
    };
    struct JavaWardrobeChange {
        std::string skinPath, capeId;
        bool slim = false, javaCape = false, hideCape = false;
        bool uploadSkin = false, capeChanged = false;
    };
    struct WardrobeState {
        std::shared_ptr<JavaWardrobe> java;
        int line = 0;
        bool skinOpen = false, capeOpen = false, drag = false;
        float yaw = -25.0f, pitch = 0.0f, dragX = 0.0f, dragY = 0.0f;
        int previewSerial = 0;
        std::string previewKey, previewSource;
        std::vector<std::string> skins, capes;
        std::chrono::steady_clock::time_point listedAt;
        std::unordered_map<std::string, std::string> stamp;
        std::unordered_map<std::string, bool> slimGuess;
        std::string skin, cape;
        bool init = false;
        std::map<std::string, bool> slim;
        LoadedSkin previewLoaded;
    };
}
