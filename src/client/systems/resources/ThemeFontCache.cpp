#include "client/systems/resources/ThemeFontCache.hpp"
#include "network/Http.hpp"
#include "util/FileIo.hpp"
#include "util/Log.hpp"

#include <mutex>

namespace perlin::themefonts {
    namespace fs = std::filesystem;
    bool Cached(const fs::path& path) {
        std::error_code ec;
        const auto size = fs::file_size(path, ec);
        if (ec || size < 64 || size > kMaxFontBytes)
            return false;
        std::string bytes;
        return file::Read(path, bytes) && ValidTrueType(bytes);
    }

    void Ensure(const fs::path& data, const std::function<void()>& onReady) {
        // The asset-download retry button can submit another job before the first finishes.
        static std::mutex mutex;
        std::unique_lock lock(mutex, std::try_to_lock);
        if (!lock.owns_lock())
            return;
        for (const ui::FontKind kind : ui::kThemeFonts) {
            const auto target = CachePath(data, kind);
            if (Cached(target))
                continue;
            const auto response = http::GetUrl(std::string(kSource) + ui::ThemeFontFile(kind), {}, 10);
            if (response.status != 200 || !ValidTrueType(response.body)) {
                Log("fonts", "{} unavailable from Mojang (HTTP {}); retaining local/bitmap fallback",
                    ui::ThemeFontFile(kind), response.status);
                continue;
            }
            const auto part = fs::path(target.string() + ".part");
            std::error_code ec;
            if (file::Write(part, response.body) && Cached(part)) {
                // Windows rename cannot replace an existing file. Only an invalid cache entry is removed.
                if (!Cached(target)) {
                    fs::remove(target, ec);
                    ec.clear();
                    fs::rename(part, target, ec);
                    if (!ec) {
                        Log("fonts", "cached {} from Mojang web-theme-bootstrap", ui::ThemeFontFile(kind));
                        if (onReady)
                            onReady();
                        continue;
                    }
                }
            }
            fs::remove(part, ec);
            Log("fonts", "could not cache {}", ui::ThemeFontFile(kind));
        }
    }
}
