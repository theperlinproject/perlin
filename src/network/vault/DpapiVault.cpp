#include "network/SecretVault.hpp"

#ifdef _WIN32
#include "network/AtomicFile.hpp"
#include "util/FileIo.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wincrypt.h>

#include <filesystem>
#ifdef PERLIN_UWP
#include <future>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Security.Cryptography.h>
#include <winrt/Windows.Security.Cryptography.DataProtection.h>
#include <winrt/Windows.Storage.Streams.h>
#endif
#endif

namespace perlin::auth::vault {
#if defined(PERLIN_UWP)
    namespace {
        // WinRT async protection may not be synchronously awaited on the UI STA.
        // Only account-key operations use this worker, never the render loop.
        std::string TransformKey(const std::string& input, bool protect) {
            try {
                return std::async(
                           std::launch::async,
                           [&input, protect] {
                               winrt::init_apartment(winrt::apartment_type::multi_threaded);
                               struct Apartment {
                                   ~Apartment() {
                                       winrt::uninit_apartment();
                                   }
                               } apartment;
                               using namespace winrt::Windows::Security::Cryptography;
                               using DataProtection::DataProtectionProvider;
                               const auto* data = reinterpret_cast<const uint8_t*>(input.data());
                               auto buffer =
                                   CryptographicBuffer::CreateFromByteArray({data, data + input.size()});
                               auto provider =
                                   protect ? DataProtectionProvider(L"LOCAL=user") : DataProtectionProvider();
                               auto result = protect ? provider.ProtectAsync(buffer).get()
                                                     : provider.UnprotectAsync(buffer).get();
                               winrt::com_array<uint8_t> bytes;
                               CryptographicBuffer::CopyToByteArray(result, bytes);
                               std::string out(reinterpret_cast<const char*>(bytes.data()), bytes.size());
                               if (!protect && bytes.size())
                                   SecureZeroMemory(bytes.data(), bytes.size());
                               return out;
                           })
                    .get();
            } catch (...) {
                return {};
            }
        }
        class UwpVault final : public SecretVault {
        public:
            const char* Name() const override {
                return "UWP DataProtectionProvider";
            }
            bool Available() override {
                return true;
            }
            Result Load(const std::string& id, std::string& secret) override {
                std::string encrypted;
                if (!file::Read(id + ".key", encrypted))
                    return Result::Missing;
                auto plain = TransformKey(encrypted, false);
                if (plain.size() != 32)
                    return Result::Unavailable;
                secret = std::move(plain);
                return Result::Ok;
            }
            bool Store(const std::string& id, const std::string& secret) override {
                if (secret.size() != 32)
                    return false;
                const auto encrypted = TransformKey(secret, true);
                return !encrypted.empty() && WriteFileAtomic(id + ".key", encrypted);
            }
            void Erase(const std::string& id) override {
                std::error_code ec;
                std::filesystem::remove(id + ".key", ec);
            }
        };
    }
    std::shared_ptr<SecretVault> MakeDpapi() {
        return std::make_shared<UwpVault>();
    }
#elif defined(_WIN32)
    namespace {
        class DpapiVault final : public SecretVault {
        public:
            const char* Name() const override {
                return "Windows DPAPI";
            }
            bool Available() override {
                return true;
            }

            Result Load(const std::string& id, std::string& secret) override {
                std::string blob;
                if (!file::Read(id + ".key", blob))
                    return Result::Missing;
                DATA_BLOB in{static_cast<DWORD>(blob.size()), reinterpret_cast<BYTE*>(blob.data())};
                DATA_BLOB out{};
                if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, 0, &out))
                    return Result::Unavailable;
                secret.assign(reinterpret_cast<char*>(out.pbData), out.cbData);
                SecureZeroMemory(out.pbData, out.cbData);
                LocalFree(out.pbData);
                return Result::Ok;
            }

            bool Store(const std::string& id, const std::string& secret) override {
                DATA_BLOB in{static_cast<DWORD>(secret.size()),
                             reinterpret_cast<BYTE*>(const_cast<char*>(secret.data()))};
                DATA_BLOB out{};
                if (!CryptProtectData(&in, L"Perlin Xbox login key", nullptr, nullptr, nullptr, 0, &out))
                    return false;
                const std::string blob(reinterpret_cast<char*>(out.pbData), out.cbData);
                LocalFree(out.pbData);
                return WriteFileAtomic(id + ".key", blob);
            }

            void Erase(const std::string& id) override {
                std::error_code ec;
                std::filesystem::remove(id + ".key", ec);
            }
        };
    }

    std::shared_ptr<SecretVault> MakeDpapi() {
        return std::make_shared<DpapiVault>();
    }
#else
    std::shared_ptr<SecretVault> MakeDpapi() {
        return nullptr;
    }
#endif
}
