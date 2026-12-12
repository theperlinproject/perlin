#include "client/platform/sdl/MobileImport.hpp"
#include "util/Strings.hpp"

#include <SDL3/SDL.h>
#include <array>
#include <chrono>
#include <cstdio>
#include <memory>
#include <utility>

namespace perlin::platform {
    std::filesystem::path StageMobileImport(const std::filesystem::path& directory, const char* source,
                                            std::string_view kind, std::string extension) {
        namespace fs = std::filesystem;
        std::unique_ptr<SDL_IOStream, decltype(&SDL_CloseIO)> input(SDL_IOFromFile(source, "rb"),
                                                                    SDL_CloseIO);
        if (!input)
            return {};

        // Content providers can return non-seekable streams. Keep memory bounded
        // even for videos and large packs on 32-bit phones.
        std::array<unsigned char, 65536> buffer;
        size_t count = SDL_ReadIO(input.get(), buffer.data(), buffer.size());
        if (!count)
            return {};
        extension = str::Lower(std::move(extension));
        if (kind == "replay_media") {
            if (extension.size() < 2 || extension.size() > 8 || extension.front() != '.' ||
                extension.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789", 1) != std::string::npos)
                return {};
        } else if (extension != ".perlinmod" && extension != ".perlinreplay" && extension != ".mcpack" &&
                   extension != ".zip" && extension != ".png" && extension != ".wasm") {
            if (count >= 4 && buffer[0] == 'P' && buffer[1] == 'K')
                extension = ".zip";
            else if (count >= 4 && buffer[0] == 0 && buffer[1] == 'a' && buffer[2] == 's' && buffer[3] == 'm')
                extension = ".wasm";
            else if (count >= 4 && buffer[0] == 137 && buffer[1] == 'P' && buffer[2] == 'N' &&
                     buffer[3] == 'G')
                extension = ".png";
            else
                return {};
        }

        const std::string prefix = kind == "cape" ? "cape_" : kind == "skin" ? "skin_" : "import_";
        const auto stamp = std::chrono::duration_cast<std::chrono::microseconds>(
                               std::chrono::system_clock::now().time_since_epoch())
                               .count();
        const auto path = directory / (prefix + std::to_string(stamp) + extension);
        FILE* out = std::fopen(path.string().c_str(), "wbx");
        if (!out)
            return {};
        bool complete = false;
        while (count) {
            if (std::fwrite(buffer.data(), 1, count, out) != count)
                break;
            const auto status = SDL_GetIOStatus(input.get());
            if (status != SDL_IO_STATUS_READY) {
                complete = status == SDL_IO_STATUS_EOF;
                break;
            }
            count = SDL_ReadIO(input.get(), buffer.data(), buffer.size());
            if (!count)
                complete = SDL_GetIOStatus(input.get()) == SDL_IO_STATUS_EOF;
        }
        if (std::fclose(out) != 0 || !complete) {
            std::error_code ec;
            fs::remove(path, ec);
            return {};
        }
        return path;
    }
}
