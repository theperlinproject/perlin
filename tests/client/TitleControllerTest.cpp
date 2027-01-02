#include "client/screen/screens/title/TitleController.hpp"
#include "client/screen/screens/title/AccountPanel.hpp"
#include "ScreenFixture.hpp"
#include <gtest/gtest.h>
#include <filesystem>
#include <fstream>
#include "client/systems/storage/LegacyWorld.hpp"
#include "client/screen/screens/title/TitleSupport.hpp"
#include "SelfTestGlobals.hpp"
#include "TestEnvironment.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include "client/systems/resources/TexturePack.hpp"
#include "util/Paths.hpp"

#include <algorithm>
#include <thread>

namespace {
    using namespace perlin;
    using screen::TitlePorts;

    class FakePorts final : public TitlePorts {
    public:
        std::vector<std::string> calls;
        TitlePorts::AccountSnapshot snapshot;
        bool updateAvailable = false;
        bool installing = false;
        bool pollAccounts = false;
        bool setActiveResult = true;
        std::vector<std::string> pinged;
        std::string joinedAddress;
        long long joinedRealm = -1;
        std::string lastMessage = "unset";

        void Note(const std::string& s) {
            calls.push_back(s);
        }
        int Count(const std::string& s) const {
            return static_cast<int>(std::count(calls.begin(), calls.end(), s));
        }

        bool PollAccounts() override {
            return pollAccounts;
        }
        SignInInfo SignInProgress() override {
            return {"https://sign.in", "CODE", "waiting"};
        }
        AccountSnapshot Accounts() override {
            return snapshot;
        }
        bool AccountsEmpty() override {
            return snapshot.entries.empty();
        }
        void AddPreviewAccounts() override {
            Note("AddPreviewAccounts");
        }
        void BackfillGamertags(std::chrono::steady_clock::time_point) override {
            Note("BackfillGamertags");
        }
        void BeginSignIn() override {
            Note("BeginSignIn");
        }
        void CancelSignIn() override {
            Note("CancelSignIn");
        }
        void RemoveAccount(const std::string& id) override {
            Note("RemoveAccount:" + id);
        }
        bool SetActiveAccount(const std::string& id) override {
            Note("SetActiveAccount:" + id);
            return setActiveResult;
        }
        void AddOfflineAccount(const std::string& name) override {
            Note("AddOfflineAccount:" + name);
        }
        void ApplyActiveAccount() override {
            Note("ApplyActiveAccount");
        }
        void JoinServer(const std::string& address) override {
            joinedAddress = address;
            Note("JoinServer:" + address);
        }
        void AddRealm(const std::string& code) override {
            Note("AddRealm:" + code);
        }
        void JoinRealm(long long id) override {
            joinedRealm = id;
            Note("JoinRealm");
        }
        void JoinFriend(const ui::ServerEntry& e) override {
            Note("JoinFriend:" + e.name);
        }
        void JoinLanGame(const ui::ServerEntry& e) override {
            Note("JoinLanGame:" + e.name);
        }
        void ForgetPing(const std::string& address) override {
            Note("ForgetPing:" + address);
        }
        void Ping(const std::vector<std::string>& addresses) override {
            pinged = addresses;
            Note("Ping");
        }
        void RefreshFeatured(bool force) override {
            Note(force ? "RefreshFeatured:force" : "RefreshFeatured");
        }
        void RefreshTab(ui::ServerTab tab) override {
            Note("RefreshTab:" + std::to_string(static_cast<int>(tab)));
        }
        void PollServers(ui::TitleModel&) override {
            Note("PollServers");
        }
        bool TakeFeaturedPing() override {
            return false;
        }
        ui::ServerEntry PingResult(const std::string&) override {
            return {};
        }
        void SetJoinMessage(const std::string& m) override {
            lastMessage = m;
            Note("SetJoinMessage");
        }
        void JoinSingleplayer() override {
            Note("JoinSingleplayer");
        }
        void ReleaseIdleServerPacks() override {
            Note("ReleaseIdleServerPacks");
        }
        bool UpdateAssetScreen(ui::Hud&, int, int) override {
            return false;
        }
        std::vector<std::string> ServerPackDirectories() override {
            return {};
        }
        std::string BuildLabel() override {
            return "test";
        }
        UpdateInfo UpdateStatus() override {
            return {updateAvailable, "update"};
        }
        bool InstallPending() override {
            return installing;
        }
        bool ActOnUpdate() override {
            Note("ActOnUpdate");
            return updateAvailable;
        }
        void Quit() override {
            Note("Quit");
        }
    };

    struct Rig {
        perlin::Options options;
        perlin::Input input;
        perlin::InputManager inputManager{input, options};
        std::unique_ptr<RenderContext> noRenderer;
        ui::PanoramaBackdrop panorama{options, noRenderer, test::G().uiAssets, test::G().texturePack,
                                      test::G().serverPacks};
        screen::Manager screens;
        ui::ChatLog chat;
        ui::TitleModel title;
        screen::TitleScreen& titleScreen =
            screens.Emplace<screen::TitleScreen>(screen::Id::Title, screen::Traits{true});
        screen::ReplayLibrary replayLibrary{screen::ReplayLibrary::Deps{
            title, [] {}, [](const std::string&) {}, [](const std::string&) {}, [](const std::string&) {}}};
        std::vector<screen::WorldLaunch> launched;
        screen::WorldLibrary worldLibrary{screen::WorldLibrary::Deps{title, [] {}, [](const std::string&) {},
                                                                     [this](const screen::WorldLaunch& w) {
                                                                         launched.push_back(w);
                                                                     },
                                                                     [] {
                                                                         return paths::DataDir() +
                                                                                "/singleplayer/worlds";
                                                                     },
                                                                     [] {
                                                                         return paths::DataDir() + "/backups";
                                                                     },
                                                                     [] {}}};
        FakePorts ports;
        screen::TitleController controller{screen::TitleController::Deps{
            titleScreen, title, options, input, inputManager, panorama, screens, chat, replayLibrary,
            worldLibrary, test::G().uiAssets, test::G().jsonScreens, ports}};
        std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();

        void Click(const std::string& element) {
            controller.Activate(element, now);
        }
    };
}

namespace perlin::test {
    class TitleControllerTest : public testing::Test {
    protected:
        TempDataDir data;
    };

    TEST_F(TitleControllerTest, PanoramaWaitsForEveryFaceAndKeepsThePreviousSetOnFailure) {
        struct PanoramaRenderer : UiRenderer {
            std::vector<UiTextureStatus> status;
            std::vector<uint32_t> draws;
            uint32_t UiCreateTexture(int, int, const uint8_t*, bool, bool) override {
                status.push_back(UiTextureStatus::Pending);
                return static_cast<uint32_t>(status.size());
            }
            UiTextureStatus UiTextureState(uint32_t id) override {
                return id ? status.at(id - 1) : UiTextureStatus::Missing;
            }
            void UiDestroyTexture(uint32_t id) override {
                status.at(id - 1) = UiTextureStatus::Missing;
            }
            void UiSubmit(UiLayer, const UiDraw& draw) override {
                draws.push_back(draw.texture);
            }
        };
        auto renderer = std::make_unique<PanoramaRenderer>();
        auto& gpu = *renderer;
        std::unique_ptr<RenderContext> context = std::move(renderer);
        Options options;
        options.menuBlur = 0;
        ui::UiAssets assets;
        const auto makeFaces = [&](const char* name) {
            const auto root = data.Path() / name;
            const auto path = root / "textures/ui";
            std::filesystem::create_directories(path);
            // Uncompressed one-pixel TGA.
            const char pixel[] = {0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 0, 24, 0, 64, 32, 16};
            for (int i = 0; i < 6; ++i) {
                std::ofstream file(path / ("panorama_" + std::to_string(i) + ".tga"), std::ios::binary);
                file.write(pixel, sizeof(pixel));
            }
            assets.Configure(root.string(), nullptr);
        };
        makeFaces("first");
        ui::PanoramaBackdrop backdrop(options, context, assets, G().texturePack, G().serverPacks);
        using Status = RenderContext::UiTextureStatus;
        EXPECT_FALSE(backdrop.Draw(320, 240));
        ASSERT_EQ(gpu.status.size(), 6u);
        std::fill_n(gpu.status.begin(), 5, Status::Ready);
        EXPECT_FALSE(backdrop.Draw(320, 240));
        EXPECT_TRUE(gpu.draws.empty());
        gpu.status[5] = Status::Ready;
        ASSERT_TRUE(backdrop.Draw(320, 240));

        makeFaces("replacement");
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (gpu.status.size() == 6 && std::chrono::steady_clock::now() < deadline) {
            backdrop.Draw(320, 240);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ASSERT_EQ(gpu.status.size(), 12u);
        std::fill(gpu.status.begin() + 6, gpu.status.end(), Status::Ready);
        gpu.status[7] = Status::Missing;
        gpu.draws.clear();
        ASSERT_TRUE(backdrop.Draw(320, 240));
        EXPECT_TRUE(std::ranges::all_of(gpu.draws, [](uint32_t id) {
            return id > 0 && id <= 6;
        }));
        EXPECT_TRUE(std::ranges::all_of(gpu.status.begin() + 6, gpu.status.end(), [](Status status) {
            return status == Status::Missing;
        }));
    }

    TEST_F(TitleControllerTest, InactiveTitle) {
        Rig r;
        ui::Hud hud;
        r.titleScreen.active = false;
        EXPECT_FALSE(r.controller.Update(hud, 800, 600)) << "inactive title does not take the frame";
        EXPECT_TRUE(r.ports.calls.empty()) << "inactive title makes no port calls";
    }

    TEST_F(TitleControllerTest, PendingInstallBlocksUpdates) {
        Rig r;
        r.ports.installing = true;
        r.ports.updateAvailable = true;
        r.Click(ui::kTitleUpdate);
        EXPECT_EQ(r.ports.Count("ActOnUpdate"), 0) << "pending installation prevents duplicate installs";
        r.Click(ui::kTitleReplays);
        EXPECT_EQ(r.title.page, ui::TitlePage::Replays) << "pending installation allows replays";
    }

    TEST_F(TitleControllerTest, PendingInstallAllowsMultiplayer) {
        Rig r;
        r.ports.installing = true;
        r.Click(ui::kTitleMulti);
        EXPECT_EQ(r.title.page, ui::TitlePage::Servers) << "pending installation allows multiplayer";
    }

    TEST_F(TitleControllerTest, PendingInstallAllowsSingleplayer) {
        Rig r;
        r.ports.installing = true;
        r.Click(ui::kTitleSingle);
        EXPECT_EQ(r.title.page, ui::TitlePage::CreateWorld) << "pending installation allows singleplayer";
    }

    TEST(TitleText, OnlyBoxesOpenTheKeyboardOfAPhone) {
        for (const char* box : {ui::kCreateName, ui::kCreateSeed, ui::kEditAddress, ui::kWorldSearch})
            EXPECT_TRUE(screen::title::IsTextBox(box)) << box;
        for (const char* other : {"", ui::kCreateMode, ui::kCreateDone, ui::kTitleSingle})
            EXPECT_FALSE(screen::title::IsTextBox(other)) << other;
    }

    TEST_F(TitleControllerTest, CreatesAWorld) {
        Rig r;
        r.Click(ui::kTitleSingle);
        EXPECT_EQ(r.title.page, ui::TitlePage::CreateWorld)
            << "singleplayer with no worlds opens Create New World";
        r.Click(ui::kCreateMode); // Hardcore
        r.Click(ui::kCreateMode); // Creative
        EXPECT_EQ(r.title.createMode, 1) << "creative starts with cheats";
        EXPECT_TRUE(r.title.createCheats);
        r.Click(ui::kCreateBonus);
        r.Click(ui::kCreateDone);
        ASSERT_EQ(r.launched.size(), 1) << "Create New World starts a new world with the chosen settings";
        EXPECT_TRUE(r.launched[0].fresh);
        EXPECT_EQ(r.launched[0].folder, "New World");
        EXPECT_TRUE(r.launched[0].bonusChest);
        r.title.page = ui::TitlePage::Main;
        r.Click(ui::kTitleQuit);
        EXPECT_EQ(r.ports.Count("Quit"), 1) << "quit button quits";
        r.Click(ui::kTitleUpdate);
        EXPECT_EQ(r.ports.Count("Quit"), 1) << "update without pending action does not quit";
        r.ports.updateAvailable = true;
        r.Click(ui::kTitleUpdate);
        EXPECT_EQ(r.ports.Count("Quit"), 2) << "update that needs restart quits";
    }

    TEST_F(TitleControllerTest, ExternalSavesAreKept) {
        namespace fs = std::filesystem;
        const auto root = fs::path(paths::DataDir()) / "singleplayer" / "worlds";
        fs::create_directories(root / "OldExternal");
        fs::create_directories(root / "Local");
        std::ofstream(root / "OldExternal" / "level.dat").put('x');
        std::ofstream(root / "OldExternal" / ".perlin-software") << "BDS\n";
        std::ofstream(root / "Local" / "level.dat").put('y');
        Rig r;
        r.Click(ui::kTitleSingle);
        for (size_t i = 0; i < r.title.worlds.size(); ++i)
            r.Click(std::string(ui::kWorldPlayPrefix) + std::to_string(i));
        ASSERT_EQ(r.launched.size(), 1) << "only Perlite saves launch";
        EXPECT_EQ(r.launched[0].folder, "Local");
        EXPECT_TRUE(fs::exists(root / "OldExternal" / "level.dat")) << "external save preserved";
        fs::remove_all(root);
    }

    TEST_F(TitleControllerTest, MultiplayerTabs) {
        Rig r;
        r.Click(ui::kTitleMulti);
        EXPECT_EQ(r.title.page, ui::TitlePage::Servers) << "multiplayer opens the server page";
        EXPECT_EQ(r.title.tab, ui::ServerTab::Lan) << "multiplayer starts on the LAN tab";
        EXPECT_EQ(r.ports.Count("RefreshTab:1"), 1) << "opening the tab refreshes it";
        EXPECT_TRUE(r.ports.lastMessage.empty()) << "opening a tab clears the join message";
        r.Click(std::string(ui::kServerTabPrefix) + "2");
        EXPECT_EQ(r.title.tab, ui::ServerTab::Realms) << "tab prefix selects realms";
        EXPECT_EQ(r.ports.Count("RefreshTab:2"), 1) << "realms tab refresh requested";
        r.Click(std::string(ui::kServerTabPrefix) + "9");
        EXPECT_EQ(r.title.tab, ui::ServerTab::Realms) << "out-of-range tab ignored";
        r.Click(ui::kServerRefresh);
        EXPECT_EQ(r.ports.Count("RefreshTab:2"), 2) << "refresh on a non-saved tab refreshes that tab";
    }

    TEST_F(TitleControllerTest, SavedTabRefresh) {
        Rig r;
        r.options.server = "play.example.net:19132";
        r.Click(ui::kTitleMulti);
        r.Click(std::string(ui::kServerTabPrefix) + "0");
        EXPECT_EQ(r.title.tab, ui::ServerTab::Saved) << "saved tab selected";
        r.title.servers = {{.name = "A", .address = "a.example:1"}, {.name = "B", .address = "b.example:2"}};
        r.Click(ui::kServerRefresh);
        EXPECT_EQ(r.ports.Count("RefreshFeatured:force"), 1) << "saved refresh forces featured refresh";
        EXPECT_EQ(r.title.servers.size(), size_t{1}) << "saved refresh reloads the persisted list";
        EXPECT_EQ(r.title.selected, -1) << "saved refresh clears selection";
        EXPECT_EQ(r.ports.pinged.size(), r.title.servers.size()) << "every reloaded server is pinged";
    }

    TEST_F(TitleControllerTest, EditsSavedServers) {
        Rig r;
        r.title.page = ui::TitlePage::Servers;
        r.title.tab = ui::ServerTab::Saved;
        r.title.servers = {{.name = "A", .address = "a.example:1"}};
        r.title.selected = 0;
        r.Click(ui::kServerEdit);
        EXPECT_EQ(r.title.page, ui::TitlePage::Edit) << "edit opens the edit page";
        EXPECT_FALSE(r.title.adding);
        EXPECT_EQ(r.title.name, "A") << "edit page preloads the selection";
        EXPECT_EQ(r.title.address, "a.example:1");
        r.title.name = "Renamed";
        r.title.address = "c.example:3";
        r.Click(ui::kEditDone);
        EXPECT_EQ(r.title.page, ui::TitlePage::Servers) << "commit returns to saved servers";
        EXPECT_EQ(r.title.tab, ui::ServerTab::Saved);
        ASSERT_EQ(r.title.servers.size(), 1) << "commit replaces the edited entry";
        EXPECT_EQ(r.title.servers[0].name, "Renamed");
        EXPECT_EQ(r.title.servers[0].address, "c.example:3");
        EXPECT_EQ(r.ports.Count("ForgetPing:c.example:3"), 1) << "commit forgets stale ping";
        EXPECT_EQ(r.ports.Count("Ping"), 1) << "commit pings the new address";

        r.Click(ui::kServerAdd);
        EXPECT_TRUE(r.title.adding) << "add starts from defaults";
        EXPECT_TRUE(r.title.address.empty());
        EXPECT_EQ(r.title.name, "Minecraft Server");
        r.title.address = "d.example:4";
        r.Click(ui::kEditDone);
        EXPECT_EQ(r.title.servers.size(), size_t{2}) << "add appends an entry";
        EXPECT_EQ(r.title.selected, 1) << "added entry is selected";

        r.Click(ui::kServerDelete);
        EXPECT_EQ(r.title.servers.size(), size_t{1}) << "delete removes the selected entry";
        EXPECT_EQ(r.title.selected, -1) << "delete clears selection";

        ui::TitleModel reread;
        std::vector<ui::ServerEntry> persisted;
        screen::title::LoadServers(persisted, "");
        ASSERT_EQ(persisted.size(), 1) << "changes persisted to disk";
        EXPECT_EQ(persisted[0].address, "c.example:3");
    }

    TEST_F(TitleControllerTest, VersionIsSavedPerServer) {
        Rig r;
        r.title.page = ui::TitlePage::Servers;
        r.title.tab = ui::ServerTab::Saved;
        r.title.servers = {{.name = "Legacy", .address = "java://old.example:25565"}};
        r.title.selected = 0;
        r.Click(ui::kServerAdd);
        r.title.address = "new.example:25565";
        r.Click(ui::kProtocolDropdown);
        r.Click(ui::kProtocolJava1122);
        r.Click(ui::kEditDone);
        ASSERT_EQ(r.title.servers.size(), 2) << "version saved per server";
        EXPECT_EQ(r.title.servers[0].address, "java://old.example:25565");
        EXPECT_EQ(r.title.servers[1].address, "java+340://new.example:25565");
        std::vector<ui::ServerEntry> persisted;
        screen::title::LoadServers(persisted, "");
        ASSERT_EQ(persisted.size(), 2) << "version persists";
        EXPECT_EQ(persisted[1].address, "java+340://new.example:25565");
        r.Click(ui::kServerEdit);
        EXPECT_EQ(r.title.serverProtocol, java::TargetProtocol::Java1122) << "edit restores protocol 340";
    }

    TEST_F(TitleControllerTest, EmptyAddressIsRefused) {
        Rig r;
        r.title.page = ui::TitlePage::Edit;
        r.title.address.clear();
        r.Click(ui::kEditDone);
        EXPECT_EQ(r.title.page, ui::TitlePage::Edit) << "commit with empty address stays on the edit page";
        EXPECT_TRUE(r.title.servers.empty()) << "empty address creates no entry";
    }

    TEST_F(TitleControllerTest, DirectConnect) {
        Rig r;
        r.options.server = "keep.example:19132";
        r.Click(ui::kServerDirect);
        EXPECT_EQ(r.title.page, ui::TitlePage::Direct) << "direct connect page opened";
        EXPECT_EQ(r.title.address, "keep.example:19132") << "direct connect preloads the last server";
        r.title.address = "direct.example:19132";
        r.Click(ui::kEditDone);
        EXPECT_EQ(r.ports.joinedAddress, std::string("direct.example:19132"))
            << "direct commit joins the address";
    }

    TEST_F(TitleControllerTest, AddRealm) {
        Rig r;
        r.Click(ui::kServerAddRealm);
        EXPECT_EQ(r.title.page, ui::TitlePage::AddRealm) << "add realm page opened";
        EXPECT_TRUE(r.title.address.empty());
        r.title.address = "REALMCODE";
        r.Click(ui::kEditDone);
        EXPECT_EQ(r.ports.Count("AddRealm:REALMCODE"), 1) << "realm commit submits the invite code";
    }

    TEST_F(TitleControllerTest, ServerRows) {
        Rig r;
        r.title.page = ui::TitlePage::Servers;
        r.title.tab = ui::ServerTab::Lan;
        ui::ServerEntry lan{.name = "Lan", .address = "1.2.3.4:19132", .kind = ui::ServerEntry::Kind::Lan};
        lan.xuid = "lan:abc";
        ui::ServerEntry bds{
            .name = "BDS", .address = "http://192.168.1.2:19132", .kind = ui::ServerEntry::Kind::Lan};
        ui::ServerEntry realm{
            .name = "Realm", .address = "", .kind = ui::ServerEntry::Kind::Realm, .realmId = 42};
        ui::ServerEntry header{.name = "Header", .kind = ui::ServerEntry::Kind::Header};
        header.realmId = 2;
        r.title.lan = {lan, bds, realm, header};
        r.Click(std::string(ui::kServerJoinPrefix) + "0");
        EXPECT_EQ(r.ports.Count("JoinLanGame:Lan"), 1) << "lan entry with lan xuid joins via lan path";
        r.Click(std::string(ui::kServerJoinPrefix) + "1");
        EXPECT_EQ(r.ports.joinedAddress, bds.address)
            << "a direct LAN server uses its advertised signaling route";
        r.Click(std::string(ui::kServerJoinPrefix) + "2");
        EXPECT_EQ(r.ports.joinedRealm, 42) << "realm entry joins by realm id";
        const int before = static_cast<int>(r.ports.calls.size());
        r.Click(std::string(ui::kServerJoinPrefix) + "3");
        EXPECT_EQ(static_cast<int>(r.ports.calls.size()), before) << "header rows are not joinable";
        r.Click(std::string(ui::kServerJoinPrefix) + "99");
        EXPECT_EQ(static_cast<int>(r.ports.calls.size()), before) << "out-of-range row ignored";

        const bool openBefore = r.title.friendsOpen[2];
        r.Click(std::string(ui::kServerRowPrefix) + "3");
        EXPECT_NE(r.title.friendsOpen[2], openBefore) << "clicking a header toggles its section";

        const std::string row = std::string(ui::kServerRowPrefix) + "1";
        const std::string join = "JoinServer:" + bds.address;
        const int joinsBefore = r.ports.Count(join);
        r.now += std::chrono::milliseconds(500);
        r.Click(row);
        EXPECT_EQ(r.title.selected, 1) << "row click selects";
        EXPECT_EQ(r.ports.Count(join), joinsBefore) << "single click does not join again";
        r.now += std::chrono::milliseconds(100);
        r.Click(row);
        EXPECT_EQ(r.ports.Count(join), joinsBefore + 1) << "double click joins the row";
        r.now += std::chrono::milliseconds(100);
        r.Click(row);
        EXPECT_EQ(r.ports.Count(join), joinsBefore + 1) << "third click does not join a second time";
        r.Click(std::string(ui::kServerRowPrefix) + "3");
        r.Click(row);
        EXPECT_EQ(r.ports.Count(join), joinsBefore + 1) << "header click interrupts a double click";
        r.now += std::chrono::milliseconds(400);
        r.Click(row);
        EXPECT_EQ(r.ports.Count(join), joinsBefore + 1) << "expired double click does not join";
        r.now += std::chrono::milliseconds(100);
        r.Click(row);
        EXPECT_EQ(r.ports.Count(join), joinsBefore + 2) << "new double click joins after expiration";
    }

    TEST_F(TitleControllerTest, Accounts) {
        namespace panel = ui::account_panel;
        Rig r;
        r.Click(ui::kTitleAccounts);
        EXPECT_EQ(r.title.page, ui::TitlePage::Accounts) << "accounts page opened";
        r.Click(panel::kAdd);
        EXPECT_EQ(r.ports.Count("BeginSignIn"), 1) << "microsoft sign-in begins";
        EXPECT_EQ(r.title.page, ui::TitlePage::AccountSignIn) << "sign-in page shown";
        r.Click(ui::kAccountCancel);
        EXPECT_EQ(r.ports.Count("CancelSignIn"), 1) << "cancel from sign-in cancels the flow";
        EXPECT_EQ(r.title.page, screen::title::ParentPage(ui::TitlePage::AccountSignIn))
            << "cancel returns to the parent page";

        r.Click(panel::kEditions);
        r.Click(panel::kOptions[2]);
        r.Click(panel::kAdd);
        EXPECT_EQ(r.title.page, ui::TitlePage::AccountName) << "offline account name page cleared";
        EXPECT_TRUE(r.title.accountName.empty());
        r.Click(ui::kAccountNameDone);
        EXPECT_EQ(r.ports.Count("AddOfflineAccount:"), 0) << "empty name rejected";
        r.title.accountName = "Steve   ";
        r.Click(ui::kAccountNameDone);
        EXPECT_EQ(r.ports.Count("AddOfflineAccount:Steve"), 1) << "name trimmed before adding";
        EXPECT_EQ(r.title.page, ui::TitlePage::Accounts) << "adding returns to accounts";
        EXPECT_GE(r.ports.Count("ApplyActiveAccount"), 1) << "new account applied";

        r.title.accounts = {{"id0", "Alex", false, false, ""}, {"id1", "Sam", true, true, ""}};
        r.Click(std::string(ui::kAccountRowPrefix) + "1");
        EXPECT_EQ(r.ports.Count("SetActiveAccount:id1"), 1) << "row click activates the account";
        const int applied = r.ports.Count("ApplyActiveAccount");
        r.ports.setActiveResult = false;
        r.Click(std::string(ui::kAccountRowPrefix) + "0");
        EXPECT_EQ(r.ports.Count("ApplyActiveAccount"), applied)
            << "failed activation does not apply the account";
        r.Click(std::string(ui::kAccountRemovePrefix) + "0");
        EXPECT_EQ(r.ports.Count("RemoveAccount:id0"), 0) << "removing asks first";
        r.Click(panel::kConfirm);
        EXPECT_EQ(r.ports.Count("RemoveAccount:id0"), 1) << "confirming removes the account";
        r.Click(std::string(ui::kAccountRemovePrefix) + "7");
        EXPECT_EQ(r.ports.Count("RemoveAccount:id0"), 1) << "out-of-range remove ignored";
        r.Click(ui::kAccountDone);
        EXPECT_EQ(r.title.page, ui::TitlePage::Main) << "done returns to main menu";
    }

    TEST_F(TitleControllerTest, MainMenuButtons) {
        Rig r;
        r.Click(ui::kTitleOptions);
        EXPECT_TRUE(r.titleScreen.options) << "options button opens options view 1";
        EXPECT_EQ(r.titleScreen.openView, 1);
        r.Click(ui::kTitleMods);
        EXPECT_EQ(r.titleScreen.openView, 4) << "mods button opens view 4";
        r.Click(ui::kTitleWardrobe);
        EXPECT_EQ(r.titleScreen.openView, 5) << "wardrobe button opens view 5";
    }

    TEST_F(TitleControllerTest, EditFocus) {
        Rig r;
        r.title.page = ui::TitlePage::Edit;
        r.Click(ui::kEditName);
        EXPECT_EQ(r.title.focus, 0) << "name field focus";
        r.Click(ui::kEditAddress);
        EXPECT_EQ(r.title.focus, 1) << "address field focus";
        r.Click("not_an_element");
        EXPECT_EQ(r.title.focus, 1) << "unknown element ignored";
    }
}
