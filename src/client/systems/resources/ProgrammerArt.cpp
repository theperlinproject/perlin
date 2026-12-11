#include "client/systems/resources/ProgrammerArt.hpp"
#include "util/FileIo.hpp"
#include <openssl/evp.h>

namespace perlin::programmerart {
    bool Verify(const Asset& asset, std::string_view bytes) {
        if (bytes.size() != asset.size || bytes.size() < 22 || bytes.size() > kMaxSize ||
            !bytes.starts_with("PK\x03\x04"))
            return false;
        unsigned char digest[EVP_MAX_MD_SIZE];
        unsigned int len = 0;
        if (EVP_Digest(bytes.data(), bytes.size(), digest, &len, EVP_sha1(), nullptr) != 1 || len != 20)
            return false;
        constexpr char hex[] = "0123456789abcdef";
        std::string hash;
        for (unsigned int i = 0; i < len; ++i) {
            hash += hex[digest[i] >> 4];
            hash += hex[digest[i] & 15];
        }
        return hash == asset.hash;
    }

    bool Install(const std::string& dataDir, const Asset& asset, std::string_view bytes) {
        if (!Verify(asset, bytes))
            return false;
        const auto path = Path(dataDir);
        if (Available(dataDir))
            return true;
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec)
            return false;
        const auto part = path.string() + ".part";
        // A failed download is never visible to the pack scanner.
        if (file::Write(part, bytes)) {
            // On Windows rename cannot overwrite a corrupt existing archive.
            // The verified temporary file is complete before replacing it.
            if (!Available(dataDir)) {
                std::filesystem::remove(path, ec);
                ec.clear();
            }
            std::filesystem::rename(part, path, ec);
            if (!ec)
                return true;
        }
        std::filesystem::remove(part, ec);
        return false;
    }
}
