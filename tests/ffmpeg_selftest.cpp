#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string_view>
#include <vector>
#include "client/systems/replay/Ffmpeg.hpp"
using namespace perlin::replay::ffmpeg;
namespace {
    // CI uses the same static SDK as Perlin; never shell out for this smoke test.
    int EmbeddedSmoke(const std::filesystem::path& dir) {
        const Catalog cat = QueryPreferred();
        if (!cat.available || !cat.builtin) {
            std::puts("FAIL: embedded FFmpeg was not selected");
            return 1;
        }
        std::filesystem::create_directories(dir);
        struct Case {
            const char* container;
            const char* codec;
            const char* ext;
        };
        for (const Case c :
             {Case{"mp4", "mpeg4", "mp4"}, Case{"mkv", "ffv1", "mkv"}, Case{"mov", "prores", "mov"}}) {
            Settings s;
            s.container = c.container;
            s.codec = c.codec;
            s.width = 64;
            s.height = 48;
            s.inputWidth = 128;
            s.inputHeight = 96;
            s.fps = 240;
            s.outputPath = (dir / (std::string(c.codec) + "." + c.ext)).string();
            std::filesystem::remove(s.outputPath);
            Encoder e;
            std::string error;
            if (!e.Start(s, cat, error)) {
                std::printf("FAIL embedded %s start: %s\n", c.codec, error.c_str());
                return 1;
            }
            std::vector<uint8_t> pixels(128 * 96 * 4, 255);
            for (int frame = 0; frame < 12; ++frame) {
                for (size_t i = 0; i < pixels.size(); i += 4) {
                    pixels[i] = static_cast<uint8_t>(frame * 17);
                    pixels[i + 1] = static_cast<uint8_t>((i / 4) % 128);
                    pixels[i + 2] = static_cast<uint8_t>((i / 4) / 128);
                }
                if (!e.WriteFrame(pixels.data(), pixels.size())) {
                    std::printf("FAIL embedded %s frame %d\n", c.codec, frame);
                    return 1;
                }
            }
            if (!e.Finish(error)) {
                std::printf("FAIL embedded %s finish: %s\n", c.codec, error.c_str());
                return 1;
            }
            std::ifstream file(s.outputPath, std::ios::binary);
            char header[12]{};
            if (!file.read(header, sizeof header) ||
                std::filesystem::file_size(s.outputPath) <= sizeof header) {
                std::printf("FAIL embedded %s output\n", c.codec);
                return 1;
            }
            if (std::string_view(c.container) == "mkv" && (static_cast<unsigned char>(header[0]) != 0x1a ||
                                                           static_cast<unsigned char>(header[1]) != 0x45 ||
                                                           static_cast<unsigned char>(header[2]) != 0xdf ||
                                                           static_cast<unsigned char>(header[3]) != 0xa3)) {
                std::puts("FAIL embedded Matroska header");
                return 1;
            }
            if (std::string_view(c.container) != "mkv" && std::string_view(header + 4, 4) != "ftyp") {
                std::puts("FAIL embedded MP4/MOV header");
                return 1;
            }
            std::printf("PASS embedded %s at 240 FPS\n", c.codec);
        }
        return 0;
    }
}

int main(int argc, char** argv) {
    if (argc > 2 && std::string_view(argv[1]) == "--embedded")
        return EmbeddedSmoke(argv[2]);
    std::string path = argc > 1 ? argv[1] : FindExecutable();
    Catalog cat = Query(path);
    if (!cat.available) {
        std::puts("no ffmpeg; skipped");
        return 0;
    }
    std::printf("%s | %zu encoders %zu muxers\n", cat.version.c_str(), cat.encoders.size(),
                cat.muxers.size());
    std::string dir = argc > 2 ? argv[2] : "/tmp/ffout";
    std::filesystem::create_directories(dir);
    int ok = 0, fail = 0, skip = 0;
    {
        Settings s;
        s.ffmpegPath = path;
        s.container = "mp4";
        s.codec = "h264";
        s.width = 64;
        s.height = 48;
        s.inputWidth = 128;
        s.inputHeight = 96;
        s.fps = 23.976;
        s.outputPath = dir + "/ssaa.mp4";
        std::string err;
        Encoder e;
        if (!e.Start(s, cat, err)) {
            std::printf("FAIL ssaa start: %s\n", err.c_str());
            return 1;
        }
        std::vector<uint8_t> f(128 * 96 * 4, 200);
        for (int i = 0; i < 10; i++)
            e.WriteFrame(f.data(), f.size());
        if (!e.Finish(err)) {
            std::printf("FAIL ssaa: %s\n", err.c_str());
            return 1;
        }
        std::printf("ssaa ok\n");
        if (!WritePngBgra(dir + "/p.png", 128, 96, f.data(), 128 * 4, false, false)) {
            std::puts("FAIL png");
            return 1;
        }
        std::printf("png ok\n");
        {
            Settings b;
            b.container = "builtin";
            b.width = 64;
            b.height = 48;
            b.inputWidth = 128;
            b.inputHeight = 96;
            b.fps = 30;
            b.outputPath = dir + "/builtin.avi";
            Encoder be;
            std::string e2;
            if (!be.Start(b, cat, e2)) {
                std::printf("FAIL builtin: %s\n", e2.c_str());
                return 1;
            }
            for (int i = 0; i < 5; i++)
                if (!be.WriteFrame(f.data(), f.size())) {
                    std::puts("FAIL builtin write");
                    return 1;
                }
            if (!be.Finish(e2)) {
                std::printf("FAIL builtin finish: %s\n", e2.c_str());
                return 1;
            }
            std::printf("builtin ok\n");
        }
        std::vector<uint8_t> d = DownscaleBgra(f.data(), 128, 96, 128 * 4, false, 64, 48);
        if (d.size() != 64 * 48 * 4 || d[0] != 200) {
            std::puts("FAIL downscale");
            return 1;
        }
        if (argc > 3)
            return 0;
    }
    const int W = 130, H = 74;
    for (const Container& c : Containers()) {
        if (c.id == "custom")
            continue;
        std::vector<std::string> codecs = c.codecs;
        if (c.imageSequence)
            codecs = {""};
        for (const std::string& cid : codecs) {
            Settings s;
            s.ffmpegPath = path;
            s.container = c.id;
            s.codec = cid;
            s.width = W;
            s.height = H;
            s.fps = 30;
            s.crf = 23;
            std::string name = dir + "/t_" + c.id + "_" + cid;
            if (c.imageSequence) {
                std::filesystem::create_directories(name);
                s.outputPath = name + "/f_%05d." + c.ext;
            } else
                s.outputPath = name + "." + c.ext;
            std::string err;
            std::vector<std::string> a;
            if (!BuildArgs(s, cat, a, err)) {
                std::printf("SKIP %s/%s: %s\n", c.id.c_str(), cid.c_str(), err.c_str());
                skip++;
                continue;
            }
            Encoder e;
            if (!e.Start(s, cat, err)) {
                std::printf("FAIL start %s/%s: %s\n", c.id.c_str(), cid.c_str(), err.c_str());
                fail++;
                continue;
            }
            std::vector<uint8_t> f(W * H * 4);
            for (int i = 0; i < 20; i++) {
                for (int p = 0; p < W * H; p++) {
                    f[p * 4] = i * 12;
                    f[p * 4 + 1] = p % W * 2;
                    f[p * 4 + 2] = p / W * 3;
                    f[p * 4 + 3] = 255;
                }
                if (!e.WriteFrame(f.data(), f.size()))
                    break;
            }
            if (!e.Finish(err)) {
                std::printf("FAIL %s/%s: %s\n", c.id.c_str(), cid.c_str(), err.c_str());
                fail++;
            } else {
                ok++;
            }
        }
    }
    std::printf("ok=%d fail=%d skip=%d\n", ok, fail, skip);
    return 0;
}
