#include "client/features/packs/PackManager.hpp"
#include "client/screen/screens/pause/options/PausePackOptions.hpp"
#include "client/ui/Hud.hpp"
#include "SelfTestGlobals.hpp"
#include "TestEnvironment.hpp"
#include "util/FileIo.hpp"
#include "util/Paths.hpp"

#include <gtest/gtest.h>
#include <miniz.h>
#include <openssl/evp.h>

#include <chrono>
#include <fstream>
#include <initializer_list>
#include <string_view>
#include <thread>

namespace {
    using namespace perlin;

    struct Rig {
        Options options;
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
        int stopHeld = 0, reloaded = 0, levelScreensReset = 0;
        std::vector<std::string> modPacks;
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
                                                            [this] {
                                                                stopHeld++;
                                                            },
                                                            [this] {
                                                                return modPacks;
                                                            },
                                                            [this] {
                                                                reloaded++;
                                                            },
                                                            [this] {
                                                                levelScreensReset++;
                                                            }}};
    };

    void Pause(int ms) {
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    }

    std::string MakeZip(const std::string& path,
                        std::initializer_list<std::pair<const char*, std::string_view>> entries = {}) {
        std::filesystem::create_directories(std::filesystem::path(path).parent_path());
        mz_zip_archive zip{};
        mz_zip_writer_init_file(&zip, path.c_str(), 0);
        const std::string manifest = "{}";
        mz_zip_writer_add_mem(&zip, "manifest.json", manifest.data(), manifest.size(), MZ_DEFAULT_LEVEL);
        mz_zip_writer_add_mem(&zip, "textures/probe.txt", "x", 1, MZ_DEFAULT_LEVEL);
        for (const auto& [name, data] : entries)
            mz_zip_writer_add_mem(&zip, name, data.data(), data.size(), MZ_DEFAULT_LEVEL);
        mz_zip_writer_finalize_archive(&zip);
        mz_zip_writer_end(&zip);
        return path;
    }

    std::string Encrypted(const std::string& key, const std::string& text) {
        const auto* secret = reinterpret_cast<const unsigned char*>(key.data());
        std::string out(text.size(), 0);
        int length = 0;
        EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
        EXPECT_EQ(EVP_EncryptInit_ex(ctx, EVP_aes_256_cfb8(), nullptr, secret, secret), 1);
        EXPECT_EQ(EVP_EncryptUpdate(ctx, reinterpret_cast<unsigned char*>(out.data()), &length,
                                    reinterpret_cast<const unsigned char*>(text.data()),
                                    static_cast<int>(text.size())),
                  1);
        EVP_CIPHER_CTX_free(ctx);
        return out;
    }

    void Write(const std::string& path, const std::string& body) {
        std::filesystem::create_directories(std::filesystem::path(path).parent_path());
        std::ofstream(path, std::ios::binary) << body;
    }

    void PlayerRigAssets(const std::string& directory) {
        const auto base = directory + "/stock";
        const auto player = [](std::string_view texture) {
            return std::string(R"({"minecraft:client_entity":{"description":{"identifier":"minecraft:player",
                "geometry":{"default":"geometry.humanoid.custom"},"materials":{"default":"test_player"},
                "render_controllers":["controller.render.test_player"],"textures":{"default":")") +
                   std::string(texture) + R"("}}}})";
        };
        const auto stockPlayer = player("stock"), packPlayer = player("pack");
        const std::string geometryPath = "models/entity/test.geo.json";
        const char* stockGeometry =
            R"({"geometry.humanoid.custom":{"bones":[{"name":"rightarm","pivot":[5,22,0]}]},
            "geometry.humanoid.customSlim":{"bones":[{"name":"rightarm","pivot":[4,22,0]}]},
            "geometry.elytra":{"bones":[{"name":"left_wing","pivot":[5,23,2]}]}})";
        const char* packGeometry =
            R"({"geometry.humanoid.custom":{"bones":[{"name":"rightarm","pivot":[15,22,0]}]},
            "geometry.humanoid.customSlim":{"bones":[{"name":"rightarm","pivot":[14,22,0]}]},
            "geometry.elytra":{"bones":[{"name":"left_wing","pivot":[15,23,2]}]}})";
        const char* stockController = R"({"render_controllers":{"controller.render.test_player":
            {"geometry":"Geometry.default","textures":["Texture.default"]}}})";
        const char* packController = R"({"render_controllers":{"controller.render.test_player":
            {"geometry":"Geometry.default","textures":["Texture.default"],"part_visibility":[{"rightarm":false}]}}})";
        const char* stockArmor = R"({"minecraft:attachable":{"description":{"identifier":"minecraft:elytra",
            "geometry":{"default":"geometry.elytra"},"textures":{"default":"stock_elytra"}}}})";
        const char* packArmor = R"({"minecraft:attachable":{"description":{"identifier":"minecraft:elytra",
            "geometry":{"default":"geometry.humanoid.custom"},"textures":{"default":"pack_elytra"}}}})";
        Write(base + "/entity/player.json", stockPlayer);
        Write(base + "/" + geometryPath, stockGeometry);
        Write(base + "/render_controllers/test.json", stockController);
        Write(base + "/attachables/elytra.json", stockArmor);
        auto& overlays = test::G().serverPacks;
        overlays.Clear();
        entity::EntityAssets sync(overlays, test::G().materials);
        sync.Configure(base);
        const auto overlay = MakeZip(
            directory + "/rig.mcpack",
            {{"entity/player.json", packPlayer},
             {geometryPath.c_str(), packGeometry},
             {"render_controllers/test.json", packController},
             {"attachables/elytra.json", packArmor},
             {"materials/entity.material",
              R"({"materials":{"test_player:entity_alphatest":{"+states":["Blending"],"blendSrc":"SourceAlpha","blendDst":"One"}}})"}});
        overlays.SetRoot(directory + "/mounted");
        overlays.Replace({{overlay, "player-rig-test", ""}});
        sync.SyncOverlays();
        entity::EntityAssets async(overlays, test::G().materials);
        for (int i = 0; i < 500 && !async.ConfigureAsync(base); ++i)
            Pause(10);
        EXPECT_TRUE(async.Current()) << "the background asset load publishes the mounted stack";
        for (const auto* assets : {&sync, &async}) {
            for (const bool native : {false, true}) {
                const auto* definition = assets->Entity("minecraft:player", native);
                const auto* controller = assets->RenderController("controller.render.test_player", native);
                const auto* geometry = assets->Geometry("geometry.humanoid.custom", native);
                const auto* slim = assets->Geometry("geometry.humanoid.customSlim", native);
                const auto* wings = assets->Geometry("geometry.elytra", native);
                ASSERT_TRUE(definition) << "player definition follows the selected animation mode";
                EXPECT_EQ(definition->textures.at("default"), (native ? "stock" : "pack"));
                ASSERT_TRUE(controller) << "a pack's visibility rules only affect the pack rig";
                EXPECT_EQ(controller->parts.empty(), native);
                ASSERT_TRUE(geometry) << "the selected rig controls the arm, slim arm and wing pivots";
                ASSERT_FALSE(geometry->bones.empty());
                EXPECT_EQ(geometry->bones.front().pivot.x, (native ? 5 : 15));
                ASSERT_TRUE(slim);
                ASSERT_FALSE(slim->bones.empty());
                EXPECT_EQ(slim->bones.front().pivot.x, (native ? 4 : 14));
                ASSERT_TRUE(wings);
                ASSERT_FALSE(wings->bones.empty());
                EXPECT_EQ(wings->bones.front().pivot.x, (native ? 5 : 15));
                using Blend = entity::MaterialInfo::Blend;
                EXPECT_EQ(assets->Material("test_player", native).blend,
                          (native ? Blend::AlphaTest : Blend::Additive))
                    << "a pack cannot replace the stock rig's material";
            }
        }
        attachable::Attachables attachables([](const std::string&, Texture&) {
            return false;
        });
        attachables.Configure(base);
        std::string geometry, texture;
        entity::ExprPtr parentSetup;
        EXPECT_TRUE(attachables.ArmorInfo("minecraft:elytra", geometry, texture, parentSetup))
            << "the classic armor lookup includes the mounted pack";
        EXPECT_EQ(texture, "pack_elytra");
        EXPECT_TRUE(attachables.ArmorInfo("minecraft:elytra", geometry, texture, parentSetup, true))
            << "the stock wing binding does not reuse the pack's cached armor entry";
        EXPECT_EQ(geometry, "geometry.elytra");
        EXPECT_EQ(texture, "stock_elytra");
        overlays.Clear();
        sync.SyncOverlays();
        const auto* restored = sync.Entity("minecraft:player");
        ASSERT_TRUE(restored) << "the classic rig reverts to the stock definition on pack removal";
        EXPECT_EQ(restored->textures.at("default"), "stock");
    }
}

namespace perlin::test {
    class PackManagerTest : public testing::Test {
    protected:
        PackManagerTest() {

            PlayerRigAssets(data.Path().string() + "/player-rig");
        }
        TempDataDir data;
        const std::string packs = paths::DataDir() + "/texturepacks";
        const std::string shaders = paths::DataDir() + "/shaderpacks";
    };

    TEST_F(PackManagerTest, CommittingAChangedStackReloads) {
        Rig r;
        r.options.texturePacks = {"a"};
        r.manager.CommitTexturePacks({"a"});
        EXPECT_EQ(r.reloaded, 0) << "committing an unchanged stack reloads nothing";

        r.manager.CommitTexturePacks({"a", "b"});
        EXPECT_EQ(r.reloaded, 1) << "committing a changed stack reloads resources once";
        EXPECT_EQ(r.options.texturePacks, std::vector<std::string>({"a", "b"}))
            << "options record the new stack";

        r.manager.CommitTexturePacks({});
        EXPECT_EQ(r.reloaded, 2) << "clearing the stack reloads again";
        EXPECT_TRUE(r.options.texturePacks.empty()) << "options record the empty stack";
    }

    TEST_F(PackManagerTest, RegisteredUiFilesBuildInPackPriorityOrder) {
        MakeZip(packs + "/base.mcpack",
                {{"ui/_ui_defs.json", R"({"ui_defs":["ui/hud_screen.json","uidx/hotbar.uidx",
                    "./uidx/hotbar.uidx","extras/xp.json","ui/slot.uidx","../bad","/bad",false]})"},
                 {"ui/hud_screen.json", R"({"namespace":"hud","hud_screen":{"type":"panel","controls":[
                    {"bar@custom.hotbar":{}},{"xp@custom.xp":{}},{"slot@custom.slot":{}}]}})"},
                 {"uidx/hotbar.uidx", R"({"namespace":"custom","hotbar":{"type":"label","text":"base"}})"},
                 {"extras/xp.json", R"({"namespace":"custom","xp":{"type":"panel"}})"},
                 {"ui/slot.uidx", R"({"namespace":"custom","slot":{"type":"image"}})"},
                 {"uidx/unused.uidx", R"({"namespace":"unused","extra":{"type":"panel"}})"}});
        MakeZip(packs + "/top.mcpack", {{"uidx/Hotbar.uidx", R"({"hotbar":{"text":"top"}})"}});
        auto& pack = G().texturePack;
        std::string error;
        ASSERT_TRUE(pack.OpenStack(packs, {"top.mcpack", "base.mcpack"}, error)) << error;
        ui::UiLibrary library;
        library.SetRoots(ui::ExtractPackUi(data.Path().string(), "pack_ui_test"));
        pack.Close();
        ASSERT_TRUE(library.Scan());
        EXPECT_FALSE(library.Has("unused"));
        ui::BuildReport report;
        const auto tree = ui::BuildTree(library, "hud.hud_screen", {}, report);
        ASSERT_TRUE(tree);
        EXPECT_TRUE(report.missingControls.empty());
        ASSERT_EQ(tree->children.size(), 3u);
        const auto* label = tree->children.front()->props.Find("text");
        ASSERT_TRUE(label);
        EXPECT_EQ(label->StringOrEmpty(), "top");
    }

    TEST_F(PackManagerTest, EncryptedServerPacksAreReadable) {
        const std::string packKey = "0123456789abcdef0123456789ABCDEF",
                          fileKey = "fedcba9876543210FEDCBA9876543210";
        std::string text;
        for (int i = 0; i < 900; i++)
            text += static_cast<char>(i * 7);
        const std::string list = R"({"content": [{"path": "long.bin", "key": ")" + fileKey +
                                 R"("}, {"path": "short.bin", "key": ")" + fileKey +
                                 R"("}, {"path": "open.txt"}]})";
        std::string header(0x100, 0);
        header.replace(4, 4, "\xfc\xb9\xcf\x9b");
        const std::string contents = header + Encrypted(packKey, list), longFile = Encrypted(fileKey, text),
                          shortFile = Encrypted(fileKey, "abc");
        const std::string zip = MakeZip(data.Path().string() + "/encrypted.zip", {{"contents.json", contents},
                                                                                  {"long.bin", longFile},
                                                                                  {"short.bin", shortFile},
                                                                                  {"open.txt", "open"}});
        auto& server = test::G().serverPacks;
        server.SetRoot(data.Path().string() + "/encrypted-packs");
        ASSERT_TRUE(server.Mount(zip, "encrypted-pack-test", packKey));
        const std::string folder = server.Directories().back();
        EXPECT_EQ(file::Read(folder + "/long.bin"), text);
        EXPECT_EQ(file::Read(folder + "/short.bin"), "abc");
        EXPECT_EQ(file::Read(folder + "/open.txt"), "open");
        server.Clear();
    }

    TEST_F(PackManagerTest, SettingsOfAPackReachItsModels) {
        const std::string pack = packs + "/Box";
        Write(pack + "/manifest.json", R"({"header": {"name": "Box", "uuid": "box"}, "settings": [
            {"type": "label", "text": "pack.about"},
            {"type": "slider", "text": "Color", "name": "test:color", "min": 0, "max": 4, "step": 1, "default": 1},
            {"type": "toggle", "text": "First line\nSecond line", "name": "test:glow", "default": false},
            {"type": "dropdown", "text": "Shape", "name": "test:shape", "default": "a",
             "options": [{"name": "a", "text": "Round"}, {"name": "b", "text": "Square"}]}],
            "subpacks": [{"folder_name": "low", "name": "Low"}, {"folder_name": "high", "name": "High"}]})");
        Write(pack + "/texts/en_US.lang", "pack.about=About the box\n");
        Write(pack + "/entity/pig.entity.json", "{}");
        Write(pack + "/subpacks/low/ui/hud.json", "low");
        Write(pack + "/subpacks/high/ui/hud.json", "high");
        Rig r;
        r.manager.PollPlayerPacks();
        EXPECT_TRUE(test::G().serverPacks.Overlays().empty());
        r.manager.CommitTexturePacks({"Box"});
        r.manager.PollPlayerPacks();
        ASSERT_EQ(test::G().serverPacks.Overlays().size(), 1u);
        const auto color = [&] {
            return r.entityRenderer.Resources().settings->Number("test:color");
        };
        EXPECT_EQ(color(), 1);

        const PackMeta meta = ReadPackMeta(pack);
        int reopened = 0;
        const auto page = [&] {
            screen::OptionsModel m;
            screen::AddPackSettings(m, meta, r.manager.Choices(), test::G().mcFont, UINT64_MAX,
                                    [&](bool reopen) {
                                        reopened += reopen;
                                        r.manager.PackSettingsChanged(reopen);
                                    });
            return m;
        };
        const auto labels = [&] {
            std::vector<std::string> out;
            for (const auto& row : page().rows)
                out.push_back(row.value.empty() ? row.label : row.label + ": " + row.value);
            return out;
        };
        EXPECT_EQ(labels(),
                  (std::vector<std::string>{"Variant: High", "About the box", "Color: 1", "First line",
                                            "Second line", "OFF", "Shape: Round", "Reset to Defaults"}));
        page().rows[2].apply(0.8f, false);
        EXPECT_EQ(color(), 3);
        page().rows[5].apply(0, true);
        EXPECT_TRUE(r.entityRenderer.Resources().settings->Enabled("test:glow"));
        page().rows[6].apply(0, true);
        EXPECT_TRUE(r.entityRenderer.Resources().settings->Selected("test:shape", "b"));
        EXPECT_EQ(reopened, 0) << "the packs stay open for a setting";
        page().rows[0].apply(0, false);
        EXPECT_EQ(reopened, 1);
        EXPECT_EQ(test::G().texturePack.ReadTextLayers("ui/hud.json"), std::vector<std::string>{"low"});

        page().rows[7].apply(0, true);
        EXPECT_EQ(color(), 1);
        EXPECT_EQ(labels()[0], "Variant: High");
        r.manager.CommitTexturePacks({});
        r.manager.PollPlayerPacks();
        EXPECT_TRUE(test::G().serverPacks.Overlays().empty());
        EXPECT_EQ(color(), 0) << "a pack that is off has no settings";
    }

    TEST_F(PackManagerTest, MissingPacksStillReload) {
        Rig r;
        r.options.texturePacks = {"missing_pack_that_does_not_exist"};
        r.manager.ApplyTexturePacks();
        EXPECT_EQ(r.reloaded, 1) << "a missing pack still completes the reload with default textures";
        EXPECT_FALSE(test::G().texturePack.Active()) << "missing pack leaves no active layer";

        Write(packs + "/real/pack.mcmeta", "{}");
        Write(packs + "/real/assets/minecraft/textures/block/probe.png", "x");
        r.options.texturePacks = {"real"};
        r.modPacks = {"also_missing"};
        r.manager.ApplyTexturePacks();
        EXPECT_EQ(r.reloaded, 2) << "mod packs are appended to the stack without breaking the reload";
    }

    TEST_F(PackManagerTest, JavaShadersWaitForTheBlocks) {
        Rig r;
        r.options.shaderPack = "does_not_exist";
        r.manager.ApplyShaderPack();
        EXPECT_TRUE(r.manager.JavaPackPending().empty()) << "a missing shader pack leaves nothing pending";

        Write(shaders + "/javapack/shaders/final.fsh", "void main(){}");
        r.options.shaderPack = "javapack";
        r.manager.ApplyShaderPack();
        EXPECT_EQ(r.manager.JavaPackPending(), shaders + "/javapack")
            << "a java shader pack is deferred until blocks load";

        r.options.shaderPack.clear();
        r.manager.ApplyShaderPack();
        EXPECT_TRUE(r.manager.JavaPackPending().empty())
            << "clearing the shader pack clears the pending pack";
    }

    TEST_F(PackManagerTest, PollingWithoutARenderer) {
        Rig r;
        Write(shaders + "/startuppack/shaders/final.fsh", "void main(){}");
        r.options.shaderPack = "startuppack";
        r.manager.PollJavaPack(nullptr);
        EXPECT_TRUE(r.manager.JavaPackPending().empty()) << "polling without a renderer does nothing";
        EXPECT_EQ(r.manager.ShaderPackState(), packs::PackManager::ShaderState::Loading)
            << "the shader pack is not ready before anything can draw";
    }

    TEST_F(PackManagerTest, ServerPackUnload) {
        Rig r;
        EXPECT_FALSE(r.manager.TakeLevelUnloadPending()) << "no unload pending initially";
        r.manager.RequestLevelUnload();
        EXPECT_TRUE(r.manager.TakeLevelUnloadPending()) << "requested unload is reported";
        EXPECT_FALSE(r.manager.TakeLevelUnloadPending()) << "unload request is consumed once";

        test::G().serverPacks.Clear();
        r.manager.UnloadServerPacks(false);
        EXPECT_FALSE(r.manager.TakeLevelUnloadPending()) << "no server packs means no deferred unload";
        test::G().serverPacks.SetRoot(paths::DataDir() + "/serverpacks");
        test::G().serverPacks.Replace(
            {{MakeZip(paths::DataDir() + "/zips/server.zip"), "serverpack", "key"}});
        EXPECT_TRUE(test::G().serverPacks.HasServerPacks()) << "a server pack is mounted";
        r.manager.UnloadServerPacks(false);
        EXPECT_TRUE(r.manager.TakeLevelUnloadPending())
            << "server packs defer the unload to the level boundary";

        r.hudState.health = 5;
        r.manager.UnloadServerPacks(true);
        EXPECT_EQ(r.levelScreensReset, 1) << "leaving resets level screens";
        EXPECT_EQ(r.stopHeld, 1) << "leaving stops held-build";
        EXPECT_FALSE(test::G().serverPacks.HasServerPacks()) << "leaving clears mounted server packs";
        EXPECT_NE(r.hudState.health, 5) << "leaving resets the hud state";
        EXPECT_FALSE(r.levelRenderer) << "leaving without a renderer does not recreate a level renderer";
    }

    TEST_F(PackManagerTest, LeavingAWorldKeepsTheGameFont) {
        Rig r;
        constexpr int side = 128;
        const std::vector<uint8_t> white(side * side * 4, 255);
        size_t bytes = 0;
        const std::unique_ptr<void, decltype(&mz_free)> png(
            tdefl_write_image_to_png_file_in_memory(white.data(), side, side, 4, &bytes), &mz_free);
        ASSERT_TRUE(png);
        Write(paths::DataDir() + "/font/ascii.png", {static_cast<const char*>(png.get()), bytes});
        auto& font = test::G().mcFont;
        test::G().uiAssets.LoadFont(paths::DataDir());
        ASSERT_FALSE(font.Builtin());
        font.AddGlyphPage(0xe0, std::vector<uint8_t>(256 * 256 * 4, 255), 256, 256);
        ASSERT_EQ(font.Get(0xe000).width, 16);

        r.manager.UnloadServerPacks(true);
        EXPECT_FALSE(font.Builtin()) << "the server list is drawn right after leaving";
        const auto serial = font.AtlasSerial(), version = font.Version();
        font.Get(0x00e9);
        r.manager.UnloadServerPacks(true);
        test::G().uiAssets.LoadFont(paths::DataDir());
        EXPECT_EQ(font.AtlasSerial(), serial) << "the same font is not loaded again";
        EXPECT_EQ(font.Version(), version);
        EXPECT_EQ(font.Get('A').width, 8);
        EXPECT_EQ(font.Get(0xe000).width, font.Get('?').width) << "the glyphs of the server are gone";
        font.UseBuiltin();
    }

    TEST_F(PackManagerTest, HotReload) {
        Rig r;
        r.options.hotReload = false;
        r.options.texturePacks = {"hot"};
        Write(packs + "/hot/a.txt", "one");
        for (int i = 0; i < 3; i++) {
            r.manager.PollHotReload();
            Pause(600);
        }
        EXPECT_EQ(r.reloaded, 0) << "hot reload off never reloads";

        r.options.hotReload = true;
        r.manager.PollHotReload();
        Pause(600);
        r.manager.PollHotReload();
        Pause(600);
        r.manager.PollHotReload();
        Pause(600);
        r.manager.PollHotReload();
        Pause(600);
        EXPECT_EQ(r.reloaded, 0) << "first stamp and an unchanged tree do not reload";

        Write(packs + "/hot/a.txt", "two, now longer");
        for (int i = 0; i < 4; i++) {
            r.manager.PollHotReload();
            Pause(600);
        }
        EXPECT_GE(r.reloaded, 1) << "a changed pack tree triggers a reload";
        const int after = r.reloaded;
        for (int i = 0; i < 4; i++) {
            r.manager.PollHotReload();
            Pause(600);
        }
        EXPECT_EQ(r.reloaded, after) << "no further reloads after the change settles";
    }
}
