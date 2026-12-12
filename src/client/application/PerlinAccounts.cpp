#include "client/application/LaunchOverrides.hpp"
#include "util/Log.hpp"
#include "client/application/Perlin.hpp"
#include "client/application/PerlinInternal.hpp"
#include "client/services/account/XboxLogin.hpp"
#include "client/services/account/JavaLogin.hpp"
#include "network/java/JavaTarget.hpp"
#include <filesystem>
#include <fstream>
#include <iterator>

namespace perlin {
    void Perlin::LoadJavaWardrobe(std::shared_ptr<screen::JavaWardrobe> java, std::string path,
                                  std::string dir) {
        const bool accepted = tasks.Run([java, path, dir] {
            services::JavaLogin login(path);
            std::string error;
            std::vector<perlin::java::OwnedCape> owned;
            if (!login.SignInSaved(error) || !perlin::java::FetchCapes(login.Profile(), owned, error)) {
                std::lock_guard lock(java->mutex);
                java->error = error;
                return;
            }
            std::error_code ec;
            std::filesystem::create_directories(dir, ec);
            std::vector<screen::JavaWardrobe::Cape> capes;
            std::string active;
            for (const auto& c : owned) {
                std::string file = dir + "/" + c.id + ".png";
                if (!std::filesystem::exists(file, ec)) {
                    std::vector<uint8_t> png;
                    if (perlin::java::DownloadTexture(c.texture, png))
                        std::ofstream(file, std::ios::binary)
                            .write(reinterpret_cast<const char*>(png.data()),
                                   static_cast<std::streamsize>(png.size()));
                }
                if (!std::filesystem::exists(file, ec))
                    continue;
                capes.push_back({file, c.id, (c.alias.empty() ? std::string("Cape") : c.alias) + " (Java)"});
                if (c.active)
                    active = c.id;
            }
            std::lock_guard lock(java->mutex);
            java->capes = std::move(capes);
            java->activeId = active;
            java->ready = true;
        });
        if (!accepted) {
            std::lock_guard lock(java->mutex);
            java->error = "Unable to load Java wardrobe";
        }
    }

    void Perlin::ApplyJavaWardrobe(std::shared_ptr<screen::JavaWardrobe> java, std::string authPath,
                                   screen::JavaWardrobeChange change) {
        const bool accepted = tasks.Run([java, authPath, change = std::move(change)] {
            services::JavaLogin login(authPath);
            std::string error;
            if (!login.SignInSaved(error)) {
                Log("wardrobe", "Java profile: {}", error);
                return;
            }
            const auto profile = login.Profile();
            if (change.uploadSkin && change.skinPath.empty()) {
                if (!perlin::java::ResetSkin(profile, error))
                    Log("wardrobe", "{}", error);
            } else if (change.uploadSkin) {
                std::ifstream file(change.skinPath, std::ios::binary);
                std::vector<uint8_t> png((std::istreambuf_iterator<char>(file)), {});
                if (png.empty() || !perlin::java::UploadSkin(profile, png, change.slim, error))
                    Log("wardrobe", "{}", error);
                else
                    Log("wardrobe", "Java skin uploaded; servers show it from your next join");
            }
            if (change.capeChanged && (change.javaCape || change.hideCape)) {
                if (!perlin::java::SetActiveCape(profile, change.capeId, error))
                    Log("wardrobe", "{}", error);
                else {
                    std::lock_guard lock(java->mutex);
                    java->activeId = change.capeId;
                }
            }
        });
        if (!accepted)
            Log("wardrobe", "Unable to start Java wardrobe update");
    }

    void Perlin::LoadAccounts() {
        if (ApplyLaunchOverrides(options, args).signOut) {
            xbox::Account::SignOut(paths::DataDir() + "/auth.json");
            Log("auth", "saved Microsoft login removed");
        }
        services::AccountService::Config config;
        config.dataDir = paths::DataDir();
        config.onlineLogin = options.onlineLogin;
        config.playerName = options.playerName;
        config.openLogin = [](const std::string& path) -> std::shared_ptr<services::AccountService::Login> {
            if (services::JavaLogin::IsPath(path))
                return std::make_shared<services::JavaLogin>(path);
            return std::make_shared<services::XboxLogin>(path);
        };
        config.forgetLogin = [](const std::string& path) {
            xbox::Account::SignOut(path);
        };
        config.submit = [this](std::function<void()> job) {
            return tasks.Run(std::move(job));
        };
        services::AccountService::Hooks hooks;
        hooks.showSignInCode = [this](const std::string& url, const std::string& code) {
            platform->ShowSignInCode(url, code);
        };
        hooks.log = [](const std::string& message) {
            Log("auth", "{}", message);
        };
        hooks.signInEnded = [this] {
            platform->CloseSignIn();
        };
        appServices.accounts =
            std::make_unique<services::AccountService>(std::move(config), std::move(hooks));
        if (args.playerName.empty() && !args.login && !args.logout)
            ApplyActiveAccount();
        onlineThisRun = options.onlineLogin && !args.offline;
    }

    void Perlin::ApplyActiveAccount() {
        const services::AccountEntry* a = Accounts().Active();
        if (!a)
            return;
        options.onlineLogin = a->microsoft && !a->IsJava();
        if (!a->microsoft || a->IsJava())
            options.playerName = a->name;
        onlineThisRun = options.onlineLogin && !args.offline;
        if (a->skinKnown && (a->skin != options.skin || a->cape != options.cape)) {
            options.skin = a->skin;
            options.cape = a->cape;
            SkinConfig cfg = MakeSkinConfig(options.skin, options.cape, options.skinSlim);
            LoadedSkin loaded;
            std::string err;
            if (LoadSkinConfig(cfg, loaded, err))
                options.slimArms = loaded.slimArms;
            else
                Log("accounts", "skin: {}", err);
            pause.wardrobe.init = false;
        } else if (!a->skinKnown) {
            Accounts().SetSkin(a->id, options.skin, options.cape);
        }
        options.Save();
        PrewarmSignIn();
    }

    void Perlin::PrewarmSignIn() {
        if (!onlineThisRun || PERLIN_ENV("PERLIN_PREVIEW"))
            return;
        const auto* active = Accounts().Active();
        if (active && active->IsJava() && !Accounts().HasBedrockAccount())
            return;
        const std::string path =
            Accounts().HasBedrockAccount() ? Accounts().BedrockAuthPath() : Accounts().ActiveAuthPath();
        const std::shared_ptr<services::AccountService::Login> login = Accounts().OpenLogin(path);
        if (login->HasSavedLogin())
            bedrock::Session::PrewarmLogin(login->Native(), path);
    }
}
