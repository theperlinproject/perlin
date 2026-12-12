#pragma once
#include "util/JsonValue.hpp"
#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>
namespace perlin::ui {
    struct AsepriteFrame {
        int x = 0, y = 0, w = 0, h = 0;
        double seconds = 0;
    };
    struct AsepriteAnimation {
        std::vector<AsepriteFrame> frames;
        double duration = 0;
        const AsepriteFrame* Sample(double time, bool loop = true) const {
            if (frames.empty() || duration <= 0 || !std::isfinite(time))
                return nullptr;
            time = std::max(0.0, time);
            if (loop)
                time = std::fmod(time, duration);
            else if (time >= duration)
                return &frames.back();
            for (const auto& frame : frames) {
                if (time < frame.seconds)
                    return &frame;
                time -= frame.seconds;
            }
            return &frames.back();
        }
    };
    struct TextureSidecar {
        bool present = false;
        bool nine = false;
        float slice[4] = {0, 0, 0, 0};
        int baseW = 0, baseH = 0;
        std::shared_ptr<const AsepriteAnimation> animation;
    };

    inline bool ReadNineSlice(const json::Value* value, float (&slice)[4]) {
        if (!value)
            return false;
        if (value->IsNumber()) {
            for (float& v : slice)
                v = static_cast<float>(value->number);
        } else if (value->IsArray() && value->array.size() == 2) {
            slice[0] = slice[2] = static_cast<float>(value->array[0].NumberOr(0));
            slice[1] = slice[3] = static_cast<float>(value->array[1].NumberOr(0));
        } else if (value->IsArray() && value->array.size() == 4) {
            for (int i = 0; i < 4; ++i)
                slice[i] = static_cast<float>(value->array[i].NumberOr(0));
        } else
            return false;
        bool any = false;
        for (float& v : slice) {
            v = std::isfinite(v) ? std::max(0.0f, v) : 0.0f;
            any |= v > 0;
        }
        return any;
    }
    inline TextureSidecar ParseTextureSidecar(const json::Value& value) {
        TextureSidecar out;
        if (!value.IsObject())
            return out;
        out.present = true;
        out.nine = ReadNineSlice(value.Find("nineslice_size"), out.slice);
        if (const auto* size = value.Find("base_size"); size && size->IsArray() && size->array.size() == 2) {
            auto dim = [](double v) {
                return std::isfinite(v) && v > 0 && v <= 1048576 ? static_cast<int>(v) : 0;
            };
            out.baseW = dim(size->array[0].NumberOr(0));
            out.baseH = dim(size->array[1].NumberOr(0));
        }
        if (const auto* frames = value.Find("frames"); frames && frames->IsArray()) {
            auto animation = std::make_shared<AsepriteAnimation>();
            for (const auto& entry : frames->array) {
                if (animation->frames.size() >= 16384)
                    break;
                const auto* frame = entry.Find("frame");
                const auto* duration = entry.Find("duration");
                if (!frame || !frame->IsObject() || !duration || !duration->IsNumber())
                    continue;
                const auto number = [&](const char* key, int fallback) {
                    const auto* v = frame->Find(key);
                    const double d = v ? v->NumberOr(fallback) : fallback;
                    return std::isfinite(d) && d >= 0 && d <= 1048576 ? static_cast<int>(d) : fallback;
                };
                AsepriteFrame f{number("x", -1), number("y", -1), number("w", 0), number("h", 0),
                                duration->number / 1000.0};
                if (f.x < 0 || f.y < 0 || f.w <= 0 || f.h <= 0 || !std::isfinite(f.seconds) || f.seconds <= 0)
                    continue;
                animation->frames.push_back(f);
                animation->duration += f.seconds;
            }
            if (!animation->frames.empty())
                out.animation = std::move(animation);
        }
        return out;
    }
}
