#include "client/systems/mods/ModManager.hpp"
#include "../support/TempDirectory.hpp"
#include "../support/TestData.hpp"
#include "client/screen/screens/pause/ScriptEditor.hpp"
#include <algorithm>
#include <fstream>
#include <gtest/gtest.h>

namespace perlin::mods {
    TEST(ModManager, LuauReloadAndDisable) {
        const test::TempDirectory dir;
        const auto file = dir.Path() / "edit.lua";
        ModManager manager;
        manager.Start(dir.Path().string());
        const auto scan = [&] {
            manager.SetDisabled({});
            manager.Update();
            const auto mods = manager.List();
            return mods.empty() ? ModInfo{} : mods.front();
        };
        std::ofstream(file) << R"(
            local api = papi.ApiInfo()
            assert(api.revision == papi.ApiRevision)
            assert(papi.Clock() > 0)
            papi.on("ChatSending", function(e) return e.text == "blocked" end)
        )";
        auto first = scan();
        ASSERT_EQ(first.state, "running") << first.error;
        EXPECT_EQ(first.arch, "Luau");
        EXPECT_TRUE(std::filesystem::exists(file));
        EXPECT_TRUE(manager.Dispatch<abi::Event::ChatSending>({"blocked"}));
        EXPECT_FALSE(manager.Dispatch<abi::Event::ChatSending>({"ok"}));
        std::ofstream(file) << "local x = ";
        EXPECT_FALSE(scan().error.empty());
        std::ofstream(file) << "papi.on('Tick', function(t) assert(t.dt > 0) end)";
        auto next = scan();
        EXPECT_EQ(next.state, "running") << next.error;
        EXPECT_EQ(next.loads, 2);
        EXPECT_FALSE(manager.WantsEvent(abi::Event::ChatSending));
        EXPECT_TRUE(manager.WantsEvent(abi::Event::Tick));
        manager.Dispatch<abi::Event::Tick>({});
        manager.SetDisabled({"edit"});
        manager.Update();
        EXPECT_FALSE(manager.WantsEvent(abi::Event::Tick));
        EXPECT_EQ(scan().loads, 3);
        manager.ReloadMod("edit");
        EXPECT_EQ(scan().loads, 4);
        std::filesystem::remove(file);
        scan();
        EXPECT_TRUE(manager.List().empty());
    }

    TEST(ModManager, DeletesAModAndKeepsWhatItSaved) {
        namespace fs = std::filesystem;
        const test::TempDirectory dir;
        for (const char* folder : {"packed", "packed.data", "packed2"})
            fs::create_directory(dir.Path() / folder);
        const auto script = "papi.on('Tick', function() end)";
        std::ofstream(dir.Path() / "packed" / "main.luau") << script;
        std::ofstream(dir.Path() / "packed.data" / "saved.txt") << "1";
        std::ofstream(dir.Path() / "packed2" / "main.luau") << script;
        std::ofstream(dir.Path() / "single.luau") << script;
        std::ofstream(dir.Path() / "single.json") << "{}";
        ModManager manager;
        manager.Start(dir.Path().string());
        manager.Update();
        ASSERT_EQ(manager.List().size(), 3u);
        std::string error;
        EXPECT_TRUE(manager.RemoveMod("packed", error)) << error;
        EXPECT_TRUE(manager.RemoveMod("single", error)) << error;
        EXPECT_FALSE(manager.RemoveMod("nothing", error));
        EXPECT_FALSE(error.empty());
        manager.Update();
        const auto left = manager.List();
        ASSERT_EQ(left.size(), 1u);
        EXPECT_EQ(left.front().name, "packed2");
        EXPECT_EQ(left.front().state, "running") << left.front().error;
        EXPECT_FALSE(fs::exists(dir.Path() / "packed"));
        EXPECT_FALSE(fs::exists(dir.Path() / "single.luau"));
        EXPECT_FALSE(fs::exists(dir.Path() / "single.json"));
        EXPECT_FALSE(fs::exists(dir.Path() / ".removed"));
        EXPECT_TRUE(fs::exists(dir.Path() / "packed.data" / "saved.txt"));
    }

    TEST(ModManager, LuauReloadTellsOnlyTheNewInstance) {
        const test::TempDirectory dir;
        const auto file = dir.Path() / "again.luau";
        ModManager manager;
        manager.Start(dir.Path().string());
        const auto scan = [&] {
            manager.SetDisabled({});
            manager.Update();
        };
        std::ofstream(file) << "papi.on('Tick', function() end)";
        std::ofstream(dir.Path() / "other.luau") << "papi.on('Tick', function() end)";
        scan();
        EXPECT_EQ(manager.TakeArrived(), (std::vector<std::string>{"again", "other"}));
        scan();
        EXPECT_TRUE(manager.TakeArrived().empty());
        // The script that starts later hears that all mods are there.
        std::ofstream(file) << "papi.on('ModsLoaded', function() papi.on('Frame', function() end) end)";
        scan();
        EXPECT_EQ(manager.TakeArrived(), std::vector<std::string>{"again"});
        EXPECT_TRUE(std::ranges::contains(manager.List().front().hooks, "frame"));
    }

    TEST(ModManager, LuauWaitsForAFileThatIsStillEmpty) {
        const test::TempDirectory dir;
        const auto file = dir.Path() / "late.luau";
        std::ofstream(file).close();
        ModManager manager;
        manager.Start(dir.Path().string());
        manager.Update();
        const auto stamp = std::filesystem::last_write_time(file);
        EXPECT_EQ(manager.List().front().state, "error");
        std::ofstream(file) << "papi.on('Tick', function() end)";
        std::filesystem::last_write_time(file, stamp);
        manager.SetDisabled({});
        manager.Update();
        EXPECT_EQ(manager.List().front().state, "running");
    }

    TEST(ModManager, LuauEditorProtectsExternalEdits) {
        const test::TempDirectory dir;
        const auto file = dir.Path() / "editable.luau";
        std::ofstream(file) << "local x = 1";
        screen::mod_panel::ScriptEditor editor;
        ASSERT_TRUE(editor.Open("editable", file.string()));
        editor.text = "local x = 2\nlocal y = 3";
        editor.Index();
        editor.Vertical(1);
        EXPECT_EQ(editor.Row(), 1);
        ASSERT_TRUE(editor.Save());
        std::ofstream(file) << "local x = 4";
        editor.text = "local x = 5";
        EXPECT_FALSE(editor.Save());
        std::string actual;
        std::getline(std::ifstream(file), actual);
        EXPECT_EQ(actual, "local x = 4");
    }

    TEST(ModManager, LuauFolderPermissionsAndManualReload) {
        const test::TempDirectory dir;
        const auto folder = dir.Path() / "quiet";
        std::filesystem::create_directories(folder);
        const auto script = folder / "main.luau";
        std::ofstream(script) << "papi.on('Tick',function() end)";
        std::ofstream(folder / "manifest.json") << R"({"main":"main.luau","permissions":["control"]})";
        ModManager manager;
        manager.Start(dir.Path().string());
        manager.Update();
        ASSERT_EQ(manager.List().size(), 1u);
        EXPECT_TRUE(manager.List().front().needsApproval);
        EXPECT_FALSE(manager.WantsEvent(abi::Event::Tick));
        manager.SetApproved({"quiet=" + std::to_string(static_cast<uint32_t>(abi::Permission::Control))});
        manager.Update();
        EXPECT_TRUE(manager.WantsEvent(abi::Event::Tick));
        manager.SetAutoReload(false);
        std::ofstream(script) << "papi.on('Frame',function() end)";
        manager.SetDisabled({});
        manager.Update();
        EXPECT_TRUE(manager.WantsEvent(abi::Event::Tick));
        manager.ReloadMod("quiet");
        manager.Update();
        EXPECT_FALSE(manager.WantsEvent(abi::Event::Tick));
        EXPECT_TRUE(manager.WantsEvent(abi::Event::Frame));
    }

    TEST(ModManager, LuauAndWasmCoexist) {
        const test::TempDirectory dir;
        std::filesystem::copy_file(test::sourcePath("examples/luau/Coordinates.luau"),
                                   dir.Path() / "Coordinates.luau");
        std::filesystem::copy_file(test::testData("mods/data/plugins/hello32.wasm"),
                                   dir.Path() / "hello.wasm");
        ModManager manager;
        manager.Start(dir.Path().string());
        manager.Update();
        const auto mods = manager.List();
        ASSERT_EQ(mods.size(), 2u);
        for (const auto& mod : mods)
            EXPECT_EQ(mod.state, "running") << mod.error;
        ASSERT_EQ(manager.Keys().size(), 1u);
        const auto keys = manager.Keys();
        EXPECT_EQ(keys.front().id, "where");
        manager.SetDisabled({"Coordinates"});
        manager.Update();
        EXPECT_TRUE(manager.Keys().empty());
        EXPECT_TRUE(manager.WantsEvent(abi::Event::Tick));
    }
}
