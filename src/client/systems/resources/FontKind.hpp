#pragma once
#include <cctype>
#include <string>
#include <string_view>

namespace perlin::ui {
    enum class FontKind { Bitmap, Ten, Seven, Five };
    inline constexpr FontKind kThemeFonts[] = {FontKind::Ten, FontKind::Seven, FontKind::Five};
    inline constexpr const char* ThemeFontFile(FontKind kind) {
        switch (kind) {
        case FontKind::Ten:
            return "MinecraftTen.ttf";
        case FontKind::Seven:
            return "MinecraftSeven.ttf";
        case FontKind::Five:
            return "MinecraftFive-Regular.ttf";
        default:
            return "";
        }
    }
    inline constexpr const char* FontFamily(FontKind kind) {
        switch (kind) {
        case FontKind::Ten:
            return "minecraft-ten";
        case FontKind::Seven:
            return "minecraft-seven";
        case FontKind::Five:
            return "minecraft-five";
        default:
            return "minecraft";
        }
    }
    inline constexpr float FontEm(FontKind kind) {
        return kind == FontKind::Ten ? 10.0f : 8.0f;
    }
    inline FontKind ParseFontKind(std::string_view type) {
        std::string normalized;
        for (unsigned char c : type)
            if (c != '_' && c != ' ' && c != '-')
                normalized += static_cast<char>(std::tolower(c));
        if (normalized == "minecraftten")
            return FontKind::Ten;
        if (normalized == "minecraftseven")
            return FontKind::Seven;
        if (normalized == "minecraftfive" || normalized == "minecraftfiveregular")
            return FontKind::Five;
        return FontKind::Bitmap;
    }
}
