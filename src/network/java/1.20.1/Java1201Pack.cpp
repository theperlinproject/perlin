#include "network/java/1.20.1/Java1201Pack.hpp"

#include "util/JsonValue.hpp"
#include "util/Strings.hpp"

#include <charconv>
#include <miniz.h>

namespace perlin::java::v763 {
    bool ReadPackOffer(Reader& in, PackOffer& offer) {
        PackOffer next;
        next.url = in.String();
        next.hash = in.String(40 * 4);
        next.required = in.U8() != 0;
        if (in.U8())
            next.prompt = in.String(262144 * 4);

        if (!in.ok || in.Remaining() || Utf16Length(next.url) > 32767 || Utf16Length(next.hash) > 40 ||
            Utf16Length(next.prompt) > 262144)
            return false;

        next.hash = str::Lower(next.hash);
        if (next.hash.size() != 40 || next.hash.find_first_not_of("0123456789abcdef") != std::string::npos)
            next.hash.clear();

        offer = std::move(next);
        return true;
    }

    Writer PackResponse(PackStatus status) {
        Writer packet;
        packet.Var(static_cast<uint32_t>(status));
        return packet;
    }

    bool ParsePackUrl(std::string_view url, PackUrl& target) {
        for (unsigned char ch : url) {
            if (ch <= 32 || ch == 127 || ch == '\\')
                return false;
        }

        const auto separator = url.find("://");
        if (separator == std::string_view::npos)
            return false;

        const auto scheme = str::Lower(std::string(url.substr(0, separator)));
        if (scheme != "http" && scheme != "https")
            return false;

        url.remove_prefix(separator + 3);
        url = url.substr(0, url.find('#'));
        auto host = url.substr(0, url.find_first_of("/?"));
        if (host.empty() || host.contains('@'))
            return false;

        PackUrl next;
        next.tls = scheme == "https";
        next.port = next.tls ? 443 : 80;
        next.path = url.substr(host.size());
        if (!next.path.starts_with('/'))
            next.path.insert(0, "/");

        const bool bracketed = host.starts_with('[');
        const auto end = bracketed ? host.find(']') : host.find(':');
        if (bracketed && end == std::string_view::npos)
            return false;

        const auto port = bracketed ? end + 1 : end;
        if (port < host.size()) {
            if (host[port] != ':')
                return false;

            const auto digits = host.substr(port + 1);
            const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(), next.port);
            if (parsed.ec != std::errc{} || parsed.ptr != digits.data() + digits.size() || !next.port)
                return false;

            host = host.substr(0, port);
        }
        if (bracketed)
            host = host.substr(1, host.size() - 2);

        if (host.empty() || host.find_first_of("[]") != std::string_view::npos)
            return false;

        next.host = host;
        target = std::move(next);
        return true;
    }

    std::string PackDigest(std::string_view data) {
        return Sha1Hex({reinterpret_cast<const uint8_t*>(data.data()), data.size()});
    }

    namespace {
        bool ReadPackMetadata(mz_zip_archive& zip, std::string& metadata) {
            const int index =
                mz_zip_reader_locate_file(&zip, "pack.mcmeta", nullptr, MZ_ZIP_FLAG_CASE_SENSITIVE);
            mz_zip_archive_file_stat stat{};
            if (index < 0 || !mz_zip_reader_file_stat(&zip, index, &stat) || !stat.m_uncomp_size ||
                stat.m_uncomp_size > 1024 * 1024)
                return false;

            metadata.resize(static_cast<size_t>(stat.m_uncomp_size));
            return mz_zip_reader_extract_to_mem(&zip, index, metadata.data(), metadata.size(), 0);
        }
    }

    bool ValidatePack(std::string_view archive, const std::string& hash) {
        if (archive.empty() || archive.size() > kPackLimit || (!hash.empty() && PackDigest(archive) != hash))
            return false;

        mz_zip_archive zip{};
        if (!mz_zip_reader_init_mem(&zip, archive.data(), archive.size(), 0))
            return false;

        std::string metadata;
        const bool extracted = ReadPackMetadata(zip, metadata);
        mz_zip_reader_end(&zip);

        json::Value root;
        std::string error;
        if (!extracted || !json::Value::Parse(metadata, root, error))
            return false;

        const auto* pack = root.Find("pack");
        if (!pack || !pack->IsObject())
            return false;

        const auto* format = pack->Find("pack_format");
        const auto* description = pack->Find("description");
        return format && format->IsNumber() && description && !description->IsNull();
    }
}
