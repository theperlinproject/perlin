#include "client/systems/storage/CacheStorage.hpp"
#include <algorithm>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace perlin::storage {
    // Only direct children of these four application-owned cache roots may be
    // removed. No arbitrary path, root deletion, traversal, or shell command.
    bool ValidKey(std::string_view key) {
        const auto slash = key.find('/');
        if (slash == std::string_view::npos || key.size() > 512 ||
            std::ranges::find(kRoots, key.substr(0, slash)) == std::end(kRoots))
            return false;
        const auto name = key.substr(slash + 1);
        if (name.empty() || name == "." || name == ".." || name.back() == '.' || name.back() == ' ')
            return false;
        for (unsigned char c : name)
            if (c < 32 || c == 127 || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' ||
                c == '<' || c == '>' || c == '|')
                return false;
        return true;
    }
    static bool LinkLike(const fs::path& p, const fs::file_status& st) {
        if (fs::is_symlink(st))
            return true;
#ifdef _WIN32
        WIN32_FILE_ATTRIBUTE_DATA attributes{};
        return !GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &attributes) ||
               (attributes.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
        (void)p;
        return false;
#endif
    }
    static bool InspectTree(const fs::path& p, uint64_t& bytes, unsigned depth = 0) {
        std::error_code ec;
        const auto st = fs::symlink_status(p, ec);
        if (ec || LinkLike(p, st) || depth > 128)
            return false;
        if (fs::is_regular_file(st)) {
            const auto n = fs::file_size(p, ec);
            if (ec || n > std::numeric_limits<uint64_t>::max() - bytes)
                return false;
            bytes += n;
            return true;
        }
        if (!fs::is_directory(st))
            return false;
        fs::directory_iterator i(p, ec), end;
        if (ec)
            return false;
        for (; i != end; i.increment(ec)) {
            if (ec || !InspectTree(i->path(), bytes, depth + 1))
                return false;
        }
        return !ec;
    }
    static bool SafeRoot(const fs::path& p) {
        std::error_code ec;
        const auto st = fs::symlink_status(p, ec);
        return !ec && fs::is_directory(st) && !LinkLike(p, st);
    }
    Inventory Scan(const fs::path& data) {
        Inventory result;
        for (std::string_view root : kRoots) {
            const auto dir = data / root;
            std::error_code ec;
            auto st = fs::symlink_status(dir, ec);
            if (st.type() == fs::file_type::not_found)
                continue;
            if (ec || !SafeRoot(dir)) {
                result.incomplete = true;
                continue;
            }
            fs::directory_iterator i(dir, ec), end;
            for (; !ec && i != end; i.increment(ec)) {
                Entry e;
                // Use UTF-8 on all platforms, including Windows paths with non-ASCII names.
                const auto u8 = i->path().filename().u8string();
                e.name.assign(u8.begin(), u8.end());
                e.key = std::string(root) + "/" + e.name;
                e.category = root == "server_packs"             ? "Downloaded server pack"
                             : root == "server_packs_extracted" ? "Extracted server pack"
                             : root == "featured"               ? "Featured server cache"
                                                                : "Generated cache";
                if (!ValidKey(e.key) || !InspectTree(i->path(), e.bytes)) {
                    result.incomplete = true;
                    continue;
                }
                result.entries.push_back(std::move(e));
            }
            if (ec)
                result.incomplete = true;
        }
        std::ranges::sort(result.entries, [](const Entry& a, const Entry& b) {
            return a.category != b.category ? a.category < b.category
                   : a.bytes != b.bytes     ? a.bytes > b.bytes
                                            : a.key < b.key;
        });
        return result;
    }
    std::set<std::string> ReadPending(const fs::path& data) {
        std::set<std::string> keys;
        const auto p = data / kPending;
        std::error_code ec;
        auto st = fs::symlink_status(p, ec);
        if (ec || !fs::is_regular_file(st) || LinkLike(p, st) || fs::file_size(p, ec) > 16 * 1024 * 1024 ||
            ec)
            return keys;
        std::ifstream in(p, std::ios::binary);
        for (std::string s; std::getline(in, s);)
            if (ValidKey(s))
                keys.insert(std::move(s));
        return keys;
    }
    bool WritePending(const fs::path& data, const std::set<std::string>& keys) {
        for (const auto& k : keys)
            if (!ValidKey(k))
                return false;
        std::error_code ec;
        fs::create_directories(data, ec);
        if (ec)
            return false;
        const auto p = data / kPending, tmp = data / "storage-cleanup.tmp";
        if (keys.empty()) {
            fs::remove(p, ec);
            return !ec;
        }
        // Refuse an existing link for the temporary journal rather than opening it.
        auto st = fs::symlink_status(tmp, ec);
        if (st.type() != fs::file_type::not_found && (ec || !fs::is_regular_file(st) || LinkLike(tmp, st)))
            return false;
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            for (const auto& k : keys)
                out << k << '\n';
            out.close();
            if (!out)
                return false;
        }
        ec.clear();
        fs::rename(tmp, p, ec);
        return !ec;
    }
    CleanupResult ApplyPending(const fs::path& data) {
        CleanupResult result;
        const auto keys = ReadPending(data);
        if (keys.empty())
            return result;
        std::set<std::string> failed;
        for (const auto& key : keys) {
            const auto split = key.find('/');
            const auto root = data / key.substr(0, split);
            const auto path = root / fs::path(std::u8string(key.begin() + split + 1, key.end()));
            std::error_code ec;
            // A link/reparse point is never an approved cache root or tree.
            auto rootStatus = fs::symlink_status(root, ec);
            if (rootStatus.type() == fs::file_type::not_found)
                continue;
            if (!SafeRoot(root)) {
                failed.insert(key);
                continue;
            }
            ec.clear();
            auto st = fs::symlink_status(path, ec);
            if (st.type() == fs::file_type::not_found)
                continue;
            uint64_t ignored = 0;
            if (ec || !InspectTree(path, ignored)) {
                failed.insert(key);
                continue;
            }
            fs::remove_all(path, ec);
            if (ec)
                failed.insert(key);
            else
                ++result.removed;
        }
        result.failed = failed.size();
        // Retain failed items so the user can cancel or retry on another launch.
        result.journalSaved = WritePending(data, failed);
        return result;
    }
    std::string Size(uint64_t n) {
        if (n < 1024)
            return std::to_string(n) + " B";
        static constexpr const char* units[] = {"KiB", "MiB", "GiB", "TiB", "PiB", "EiB"};
        double v = static_cast<double>(n) / 1024.0;
        size_t i = 0;
        while (v >= 1024.0 && i + 1 < std::size(units)) {
            v /= 1024.0;
            ++i;
        }
        std::ostringstream out;
        out << std::fixed << std::setprecision(v < 10.0 ? 1 : 0) << v << ' ' << units[i];
        return out.str();
    }
}
