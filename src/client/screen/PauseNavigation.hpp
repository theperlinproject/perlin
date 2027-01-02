#pragma once

// These integers also identify screens in previews and UI scope tracking.
namespace perlin::pause_view {
    inline constexpr int kNoRequest = -1;
    inline constexpr int kMenu = 0;
    inline constexpr int kOptions = 1;
    inline constexpr int kWorld = 3;
    inline constexpr int kMods = 4;
    inline constexpr int kWardrobe = 5;
    inline constexpr int kJavaStatistics = 6;
    inline constexpr int kJavaAdvancements = 7;
    inline constexpr int kReport = 8;
    inline constexpr int kScreenshots = 9;
    inline constexpr int kMyReports = 10;
    inline constexpr int kSafeArea = 11;
}

namespace perlin::options_page {
    inline constexpr int kMain = 0;
    inline constexpr int kVideo = 1;
    inline constexpr int kSound = 2;
    inline constexpr int kControls = 3;
    inline constexpr int kPerlin = 4;
    inline constexpr int kKeyBindings = 5;
    inline constexpr int kLanguage = 6;
    inline constexpr int kResourcePacks = 7;
    inline constexpr int kShaderPacks = 8;
    inline constexpr int kSkin = 9;
    inline constexpr int kShaderSettings = 10;
    inline constexpr int kModSettings = 11;
    inline constexpr int kChat = 12;
    inline constexpr int kStorage = 13;
    inline constexpr int kLogs = 14;
    inline constexpr int kReport = 15;
    inline constexpr int kPackSettings = 16;
}
