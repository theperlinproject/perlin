#pragma once
#include "client/systems/replay/Ffmpeg.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace perlin::replay::ffmpeg {
    inline std::string FilterNumber(double v) {
        // FFmpeg expressions require a decimal point regardless of app locale.
        const auto micro = static_cast<long long>(std::llround(std::max(0.0, v) * 1000000.0));
        char s[32];
        std::snprintf(s, sizeof s, "%lld.%06lld", micro / 1000000, micro % 1000000);
        return s;
    }
    inline std::string MediaGraph(const Settings& s, const std::string& baseFilters,
                                  const std::string& finalFilters, bool& hasAudio) {
        std::string graph = "[0:v]" + baseFilters + "[base0]";
        std::string video = "[base0]";
        std::vector<std::string> audio;
        for (size_t i = 0; i < s.media.size(); ++i) {
            const auto& c = s.media[i];
            const std::string n = std::to_string(i + 1 + (!s.audioPath.empty() ? 1 : 0));
            const std::string tag = std::to_string(i + 1);
            const double duration = std::max(0.000001, c.end - c.start);
            const std::string start = FilterNumber(c.start), end = FilterNumber(c.end),
                              offset = FilterNumber(c.offset), length = FilterNumber(duration);
            if (c.kind != MediaInput::Kind::Audio) {
                const int w = std::clamp(static_cast<int>(std::lround(c.width * s.width)), 1, s.width);
                const int h = std::clamp(static_cast<int>(std::lround(c.height * s.height)), 1, s.height);
                const int x = std::clamp(static_cast<int>(std::lround(c.x * s.width)), 0, s.width - w);
                const int y = std::clamp(static_cast<int>(std::lround(c.y * s.height)), 0, s.height - h);
                const bool image = c.kind == MediaInput::Kind::Image;
                graph += ";[" + n + ":v]";
                if (!image)
                    graph += "trim=start=" + offset + ":duration=" + length + ",";
                graph += "setpts=PTS-STARTPTS+" + start + "/TB,scale=" + std::to_string(w) + ":" +
                         std::to_string(h) +
                         ":force_original_aspect_ratio=decrease,format=rgba,pad=" + std::to_string(w) + ":" +
                         std::to_string(h) + ":(ow-iw)/2:(oh-ih)/2:color=black@0,setsar=1[clip" + tag + "]";
                graph += ";" + video + "[clip" + tag + "]overlay=x=" + std::to_string(x) +
                         ":y=" + std::to_string(y) +
                         (image ? ":eof_action=repeat:repeatlast=1" : ":eof_action=pass:repeatlast=0") +
                         ":enable='gte(t," + start + ")*lt(t," + end + ")'[base" + tag + "]";
                video = "[base" + tag + "]";
            }
            if (c.kind == MediaInput::Kind::Audio || c.hasAudio) {
                const std::string a = "[audio" + tag + "]";
                graph += ";[" + n + ":a]atrim=start=" + offset + ":duration=" + length +
                         ",asetpts=PTS-STARTPTS,aresample=48000,volume=" +
                         FilterNumber(std::clamp(c.volume, 0.0f, 2.0f)) +
                         ",adelay=" + std::to_string(static_cast<long long>(std::llround(c.start * 1000))) +
                         ":all=1,apad" + a;
                audio.push_back(a);
            }
        }
        graph += ";" + video + (finalFilters.empty() ? "null" : finalFilters) + "[vout]";
        if (!s.audioPath.empty()) {
            graph += ";[1:a]asetpts=PTS-STARTPTS,aresample=48000,apad[originalAudio]";
            audio.push_back("[originalAudio]");
        }
        hasAudio = !audio.empty();
        if (hasAudio) {
            graph += ";";
            for (const auto& a : audio)
                graph += a;
            graph += "amix=inputs=" + std::to_string(audio.size()) +
                     ":normalize=0,alimiter=limit=0.95:level=0,atrim=duration=" + FilterNumber(s.duration) +
                     "[aout]";
        }
        return graph;
    }
}
