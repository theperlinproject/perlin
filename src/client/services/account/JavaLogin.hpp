#pragma once
#include "client/services/account/AccountService.hpp"
#include "network/java/JavaTextures.hpp"
#include <atomic>
#include <mutex>
#include <vector>

namespace perlin::java {
    struct Profile {
        std::string name, uuid, accessToken;
        Textures textures;
        bool Valid() const {
            return !name.empty() && uuid.size() == 32 && !accessToken.empty();
        }
    };
    bool JoinServer(const Profile& profile, const std::string& hash, std::string& error);
    // Minecraft services profile API: the account's real skin and cape, as every Java client
    // and server sees them.
    struct OwnedCape {
        std::string id, alias, texture;
        bool active = false;
    };
    bool FetchCapes(const Profile& profile, std::vector<OwnedCape>& out, std::string& error);
    bool UploadSkin(const Profile& profile, const std::vector<uint8_t>& png, bool slim, std::string& error);
    bool ResetSkin(const Profile& profile, std::string& error);
    // An empty id hides the cape.
    bool SetActiveCape(const Profile& profile, const std::string& capeId, std::string& error);
    bool DownloadTexture(const std::string& texturePath, std::vector<uint8_t>& out);
}
namespace perlin::services {
    class JavaLogin final : public AccountService::Login {
    public:
        explicit JavaLogin(std::string path) : path(std::move(path)) {}
        bool HasSavedLogin() const override;
        void Cancel() override {
            cancelled = true;
        }
        bool SignIn(const AccountService::Prompt& prompt, std::string& error) override;
        bool SignInSaved(std::string& error) override;
        bool FetchGamertag(std::string& name, std::string& error) override;
        std::shared_ptr<xbox::Account> Native() const override {
            return {};
        }
        java::Profile Profile() const {
            std::lock_guard lock(mutex);
            return profile;
        }
        static bool IsPath(const std::string& path);

    private:
        bool Exchange(const std::string& msa, std::string& error);
        bool DeviceLogin(const AccountService::Prompt& prompt, std::string& error);
        bool UseTokenResponse(const std::string& body, std::string& error);
        std::string path;
        std::atomic<bool> cancelled{false};
        mutable std::mutex mutex;
        java::Profile profile;
    };
}
