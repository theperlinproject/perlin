#include "client/application/TitlePortsImpl.hpp"
#include "SelfTestGlobals.hpp"
#include "TestEnvironment.hpp"

#include <gtest/gtest.h>
#include <algorithm>
#include <deque>
#include <memory>

namespace {
    using namespace perlin;

    class NoLogin final : public services::AccountService::Login {
    public:
        bool HasSavedLogin() const override {
            return false;
        }
        void Cancel() override {}
        bool SignIn(const services::AccountService::Prompt&, std::string& error) override {
            error = "unavailable";
            return false;
        }
        bool SignInSaved(std::string& error) override {
            error = "unavailable";
            return false;
        }
        bool FetchGamertag(std::string&, std::string& error) override {
            error = "unavailable";
            return false;
        }
        std::shared_ptr<xbox::Account> Native() const override {
            return nullptr;
        }
    };

    struct Rig {
        Options options;
        TaskGroup tasks;
        bool microsoft = false;
        int hidden = 0, connected = 0;
        servers::ServerBrowser browser{
            servers::ServerBrowser::Deps{options,
                                         test::G().uiAssets,
                                         tasks,
                                         [this] {
                                             return microsoft;
                                         },
                                         [] {
                                             return std::string("/nonexistent/perlin_selftest_auth.json");
                                         },
                                         [](const std::string&) {},
                                         [this] {
                                             hidden++;
                                         },
                                         [this] {
                                             connected++;
                                         },
                                         {}}};

        std::unique_ptr<RenderContext> renderer;
        std::unique_ptr<LevelRenderer> levelRenderer;
        std::unique_ptr<ui::Hud> hud;
        std::unique_ptr<ThreadPool> worldWorkers;
        ui::HudState hudState;
        HandRenderer handRenderer;
        entity::EntityRenderer entityRenderer{test::G().uiAssets, test::G().mcFont, test::G().blockRegistry,
                                              test::G().serverPacks, test::G().materials};
        audio::AudioEngine audioEngine;
        audio::SoundSystem sounds{audioEngine};
        ui::ChatLog chat;
        uint64_t ticks = 0;
        ShaderPackCache shaderPackCache;
        packs::PackManager manager{packs::PackManager::Deps{options,
                                                            test::G().uiAssets,
                                                            test::G().texturePack,
                                                            test::G().serverPacks,
                                                            test::G().serverBlocks,
                                                            test::G().jsonScreens,
                                                            test::G().shaderPack,
                                                            test::G().blockRegistry,
                                                            test::G().lightRegistry,
                                                            renderer,
                                                            levelRenderer,
                                                            worldWorkers,
                                                            hud,
                                                            entityRenderer,
                                                            handRenderer,
                                                            hudState,
                                                            audioEngine,
                                                            sounds,
                                                            chat,
                                                            ticks,
                                                            shaderPackCache,
                                                            [] {},
                                                            [] {
                                                                return std::vector<std::string>{};
                                                            },
                                                            [] {},
                                                            [] {}}};

        AppServices services;
        std::deque<std::function<void()>> queue;
        std::atomic<int> connectsInFlight{0};
        int applied = 0, singleplayer = 0, quit = 0;
        std::pair<int, int> assetSize{0, 0};
        bool assetResult = false;
        std::unique_ptr<TitlePortsImpl> ports;

        Rig() {
            services::AccountService::Config c;
            c.dataDir = std::filesystem::temp_directory_path().string() + "/perlin_titleports_" +
                        std::to_string(std::random_device{}());
            std::filesystem::create_directories(c.dataDir);
            dataDir = c.dataDir;
            c.openLogin = [](const std::string&) -> std::shared_ptr<services::AccountService::Login> {
                return std::make_shared<NoLogin>();
            };
            c.submit = [this](std::function<void()> job) {
                queue.push_back(std::move(job));
                return true;
            };
            services.accounts =
                std::make_unique<services::AccountService>(std::move(c), services::AccountService::Hooks{});
            ports = std::make_unique<TitlePortsImpl>(
                TitlePortsImpl::Deps{browser, services, manager, connectsInFlight, test::G().serverPacks,
                                     [this] {
                                         applied++;
                                     },
                                     [this] {
                                         singleplayer++;
                                     },
                                     [this](ui::Hud&, int w, int h) {
                                         assetSize = {w, h};
                                         return assetResult;
                                     },
                                     [this] {
                                         quit++;
                                     }});
        }
        ~Rig() {
            services.Stop();
            ports.reset();
            services.accounts.reset();
            std::error_code ec;
            std::filesystem::remove_all(dataDir, ec);
        }
        std::string dataDir;
    };
}

namespace perlin::test {
    class TitlePortsTest : public testing::Test {
    protected:
        TempDataDir data;
    };

    TEST_F(TitlePortsTest, OfflineAccounts) {
        Rig r;
        EXPECT_TRUE(r.ports->AccountsEmpty()) << "fresh service has no accounts";
        EXPECT_FALSE(r.ports->Accounts().hasActive) << "empty snapshot has no active account";
        r.ports->AddOfflineAccount("Alex");
        r.ports->AddOfflineAccount("Bob");
        const auto snapshot = r.ports->Accounts();
        EXPECT_EQ(snapshot.entries.size(), static_cast<size_t>(2)) << "both offline accounts are listed";
        EXPECT_FALSE(r.ports->AccountsEmpty()) << "accounts no longer empty";
        EXPECT_TRUE(snapshot.hasActive) << "one account is active";
        EXPECT_FALSE(snapshot.activeName.empty());
        const auto bob = std::find_if(snapshot.entries.begin(), snapshot.entries.end(), [](const auto& e) {
            return e.name == "Bob";
        });
        EXPECT_NE(bob, snapshot.entries.end()) << "offline entry is not marked microsoft";
        EXPECT_FALSE(bob->microsoft);
        if (bob != snapshot.entries.end()) {
            EXPECT_TRUE(r.ports->SetActiveAccount(bob->id)) << "switching to a known account succeeds";
            const auto after = r.ports->Accounts();
            EXPECT_EQ(after.activeName, std::string("Bob")) << "snapshot follows the switch";
            EXPECT_EQ(std::count_if(after.entries.begin(), after.entries.end(),
                                    [](const auto& e) {
                                        return e.active;
                                    }),
                      1)
                << "exactly one entry is flagged active";
            r.ports->RemoveAccount(bob->id);
            EXPECT_EQ(r.ports->Accounts().entries.size(), static_cast<size_t>(1))
                << "removal drops the entry";
        }
        EXPECT_FALSE(r.ports->SetActiveAccount("no-such-id")) << "unknown account id is rejected";
    }

    TEST_F(TitlePortsTest, SampleAccounts) {
        Rig r;
        r.ports->AddPreviewAccounts();
        const auto snapshot = r.ports->Accounts();
        EXPECT_EQ(snapshot.entries.size(), static_cast<size_t>(3)) << "preview adds three accounts";
        EXPECT_TRUE(std::any_of(snapshot.entries.begin(), snapshot.entries.end(), [](const auto& e) {
            return e.microsoft;
        })) << "preview includes a microsoft account";
    }

    TEST_F(TitlePortsTest, ForwardsCallbacks) {
        Rig r;
        r.ports->ApplyActiveAccount();
        r.ports->ApplyActiveAccount();
        EXPECT_EQ(r.applied, 2) << "apply callback runs per call";
        r.ports->JoinSingleplayer();
        EXPECT_EQ(r.singleplayer, 1) << "singleplayer callback forwarded";
        r.ports->Quit();
        EXPECT_EQ(r.quit, 1) << "quit callback forwarded";
        r.assetResult = true;
        ui::Hud hud;
        EXPECT_TRUE(r.ports->UpdateAssetScreen(hud, 640, 480)) << "asset screen result is forwarded";
        EXPECT_EQ(r.assetSize, std::make_pair(640, 480)) << "asset screen receives the framebuffer size";
        r.assetResult = false;
        EXPECT_FALSE(r.ports->UpdateAssetScreen(hud, 1, 2)) << "false asset screen result is forwarded";
    }

    TEST_F(TitlePortsTest, JoiningAServer) {
        Rig r;
        r.ports->JoinServer("play.example.net:19132");
        EXPECT_EQ(r.options.server, std::string("play.example.net:19132")) << "join forwards the address";
        EXPECT_EQ(r.connected, 1) << "join connects once";
        ui::TitleModel title;
        r.ports->SetJoinMessage("note");
        r.ports->PollServers(title);
        EXPECT_EQ(title.joinMessage, std::string("note")) << "join message forwarded to the title model";
        r.ports->SetJoinMessage({});
        r.ports->PollServers(title);
        EXPECT_TRUE(title.joinMessage.empty()) << "cleared join message forwarded";
        EXPECT_FALSE(r.ports->TakeFeaturedPing()) << "no featured ping pending";
        EXPECT_TRUE(r.ports->PingResult("unknown:1").address.empty() ||
                    r.ports->PingResult("unknown:1").address == "unknown:1");
    }

    TEST_F(TitlePortsTest, ServerPacksAndUpdates) {
        Rig r;
        EXPECT_FALSE(r.ports->BuildLabel().empty());
        EXPECT_TRUE(r.ports->ServerPackDirectories().empty())
            << "no server pack directories without server packs";
        const auto update = r.ports->UpdateStatus();
        EXPECT_TRUE(!update.action || !update.text.empty()) << "an actionable update always carries text";
        r.connectsInFlight = 1;
        r.ports->ReleaseIdleServerPacks();
        r.connectsInFlight = 0;
        r.ports->ReleaseIdleServerPacks();
    }
}
