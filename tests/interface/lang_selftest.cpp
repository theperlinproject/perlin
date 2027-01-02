#include "client/screen/screens/inventory/InventoryBindings.hpp"
#include "client/systems/i18n/Lang.hpp"
#include "client/systems/text/ChatFormat.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include "client/ui/ItemTooltip.hpp"
#include "util/FileIo.hpp"
#include "../support/TempDirectory.hpp"
#include "../support/TestData.hpp"

#include <gtest/gtest.h>
#include <cstdio>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <string>
#include <unordered_map>

namespace {
    using perlin::i18n::Lang;

}

TEST(Lang, ChatFormatting) {
    using perlin::ui::FormatRawText;
    using perlin::ui::FormatTextPacket;

    Lang::Get().LoadFromText("chat.type.text=<%s> %s\n"
                             "commands.message.display.incoming=%2$s from %1$s\n"
                             "chat.type.announcement=[%s] %s\n"
                             "perlin.chat.server=Server\n"
                             "status=%2$s %% %s %d\n"
                             "name=Player\n"
                             "changed=%s has changed their skin.\n");

    // Exercise the wire values independently of the generated enum.
    EXPECT_EQ(FormatTextPacket(1, true, "", "%name", {}), "%name");
    EXPECT_EQ(FormatTextPacket(1, false, "A", "B", {}), "<A> B");
    EXPECT_EQ(FormatTextPacket(2, false, "", "status", {"%name", "B"}), "B % Player %d");
    EXPECT_EQ(FormatTextPacket(7, false, "A", "B", {}), "B from A");
    EXPECT_EQ(FormatTextPacket(8, false, "", "B", {}), "[Server] B");
    const std::string raw = R"({"rawtext":["prefix ",{"translate":"status","with":{"rawtext":["A","B"]}}]})";
    for (int type : {9, 10, 11})
        EXPECT_EQ(FormatTextPacket(type, false, "", raw, {}), "prefix B % A %d");
    EXPECT_EQ(FormatTextPacket(257, false, "A", "B", {}), "B");
    EXPECT_EQ(FormatTextPacket(-1, true, "", "%name", {}), "Player");
    EXPECT_EQ(FormatTextPacket(2, true, "",
                               "\xC2\xA7"
                               "e%changed\xC2\xA7r",
                               {"A"}),
              "\xC2\xA7"
              "eA has changed their skin.\xC2\xA7r")
        << "the colour around a message is not part of its key";
    EXPECT_EQ(FormatRawText("[invalid"), "[invalid");
    EXPECT_EQ(FormatRawText(R"({"text":"A","score":{"name":"B"},"selector":"C"})"), "ABC");
}

TEST(Lang, InventoryLayout) {
    using perlin::ui::InventoryLayout;
    using perlin::ui::InventoryLayoutFlag;

    EXPECT_EQ(InventoryLayoutFlag("#is_survival_layout", InventoryLayout::Survival), true);
    EXPECT_EQ(InventoryLayoutFlag("#is_creative_layout", InventoryLayout::Survival), false);
    EXPECT_EQ(InventoryLayoutFlag("#is_recipe_book_layout", InventoryLayout::Survival), false);
    EXPECT_EQ(InventoryLayoutFlag("#is_recipe_book_layout", InventoryLayout::RecipeBook), true);
    EXPECT_EQ(InventoryLayoutFlag("#is_creative_layout", InventoryLayout::RecipeBook), false);
    EXPECT_FALSE(InventoryLayoutFlag("#unknown", InventoryLayout::Survival).has_value());
}

TEST(Lang, BedrockTooltipsTranslateRawLoreWithoutChangingJavaText) {
    Lang::Get().LoadFromText("menu.add=§eAjouter des pièces\n");
    perlin::ui::HudItem item{.name = "minecraft:paper", .count = 1, .customName = "Menu"};
    item.lore = {R"({"rawtext":[{"text":"§r"},{"translate":"menu.add","with":[]}]})", R"({"text":"literal"})",
                 "{unfinished"};
    const auto lines = perlin::ui::BuildItemTooltip(item, false);
    ASSERT_GE(lines.size(), 4u);
    EXPECT_EQ(lines[1].text, "§r§eAjouter des pièces");
    EXPECT_FALSE(lines[1].italic);
    EXPECT_EQ(lines[2].text, item.lore[1]);
    EXPECT_EQ(lines[3].text, item.lore[2]);
    const auto java = perlin::ui::BuildItemTooltip(item, false, {}, true);
    ASSERT_GE(java.size(), 4u);
    EXPECT_EQ(java[1].text, item.lore[0]);
}

TEST(Lang, BedrockTellsWhatAnItemIsFor) {
    Lang::Get().LoadFromText("tile.storage.tooltip=Storage\n"
                             "tile.copper_chest.tooltip=Storage & sorting\n"
                             "tile.piston.tooltip=Push blocks\n"
                             "tile.redstone.tag.powered=Redstone powered\n"
                             "tile.redstone.tag.conductor=Redstone conductor\n"
                             "item.ominous_bottle.tooltip=Causes an event~LINEBREAK~near a village\n"
                             "potion.infested.tooltip=Spawns silverfish\n");
    const auto texts = [](std::string name, int aux = 0) {
        std::vector<std::string> out;
        for (const auto& line : perlin::ui::ItemHints({.name = std::move(name), .count = 1, .aux = aux}))
            out.push_back(line.text);
        return out;
    };
    using List = std::vector<std::string>;
    EXPECT_EQ(texts("minecraft:chest"), List{"Storage"});
    EXPECT_EQ(texts("minecraft:light_blue_shulker_box"), List{"Storage"});
    EXPECT_EQ(texts("minecraft:waxed_oxidized_copper_chest"), List{"Storage & sorting"});
    EXPECT_EQ(texts("minecraft:piston"), (List{"Push blocks", "Redstone powered"}));
    EXPECT_EQ(texts("minecraft:redstone"), List{"Redstone conductor"}) << "a part without a text of its own";
    EXPECT_EQ(texts("minecraft:ominous_bottle"), List{"Causes an event\nnear a village"});
    EXPECT_EQ(texts("minecraft:potion", 46), List{"Spawns silverfish"});
    EXPECT_TRUE(texts("minecraft:stone").empty());
    EXPECT_TRUE(texts("server:chest").empty()) << "the chest of a server is not the one of the game";

    const perlin::ui::HudItem piston{.name = "minecraft:piston", .count = 1};
    const auto lines = perlin::ui::BuildItemTooltip(piston, false);
    ASSERT_EQ(lines.size(), 3u);
    EXPECT_EQ(lines[1].color, 0xAAAAAAu);
    EXPECT_EQ(perlin::ui::BuildItemTooltip(piston, false, {}, true).size(), 1u) << "Java has no such text";
    EXPECT_EQ(perlin::ui::InventoryHoverText(piston, "Piston"),
              "§fPiston§r\n§7Push blocks§r\n§mRedstone powered§r");
}

TEST(Lang, InventoryHoverText) {
    Lang::Get().LoadFromText("name=Player\n");
    using perlin::ui::HudItem;
    using perlin::ui::InventoryHoverText;

    HudItem item;
    item.name = "minecraft:stick";
    EXPECT_TRUE(InventoryHoverText(item, "Stick").empty());
    item.count = 1;
    EXPECT_EQ(InventoryHoverText(item, "Stick"), "§fStick§r");
    item.customName = "§6Wand";
    item.lore = {"§rFirst", "", R"({"rawtext":[{"translate":"name"},{"text":"!"}]})"};
    EXPECT_EQ(InventoryHoverText(item, "Stick"), "§o§f§6Wand§r\n§5§o§rFirst\n§5§o\n§5§oPlayer!");
    item.enchants = {{9, 5}};
    EXPECT_TRUE(
        InventoryHoverText(item, "Stick").starts_with("§o§b§6Wand§r\n§r§7Sharpness V§r\n§5§o§rFirst"));
    item.enchants.clear();
    item.lore = {"{not JSON", R"({"text":"literal"})"};
    EXPECT_EQ(InventoryHoverText(item, "Stick"), "§o§f§6Wand§r\n§5§o{not JSON\n§5§o{\"text\":\"literal\"}");

    HudItem other = item;
    other.lore[0] = "{new data";
    EXPECT_NE(item, other);
    other = item;
    other.customName = "§6Book";
    EXPECT_NE(item, other);
    item.lore = {"ab", "c"};
    other = item;
    other.lore = {"a", "bc"};
    EXPECT_NE(item, other);
}

TEST(Lang, FormatsArguments) {
    EXPECT_EQ(Lang::Format("%s joined the game", {"Steve"}), "Steve joined the game");
    EXPECT_EQ(Lang::Format("%2$s then %1$s", {"a", "b"}), "b then a");
    EXPECT_EQ(Lang::Format("Downloading packs %1", {"1/2"}), "Downloading packs 1/2");
    EXPECT_EQ(Lang::Format("%1 of %3", {"a"}), "a of %3");
    EXPECT_EQ(Lang::Format("100%% of %d", {"5"}), "100% of 5");
    EXPECT_EQ(Lang::Format("%s and %s", {"x"}), "x and ");
}

TEST(Lang, ParsesLangFiles) {
    std::unordered_map<std::string, std::string> map;
    Lang::Parse("\xEF\xBB\xBF## comment\r\na.b=Hello\t# note\r\nc=d=e\r\n", map);
    EXPECT_EQ(map["a.b"], "Hello");
    EXPECT_EQ(map["c"], "d=e");
}

TEST(Lang, FallsBackToEnglish) {
    Lang& lang = Lang::Get();
    lang.LoadFromText("hello=Hallo\n", "hello=Hello\nonly.english=Only\n");
    EXPECT_EQ(lang.Tr("hello"), "Hallo");
    EXPECT_EQ(lang.Tr("only.english"), "Only");
    EXPECT_EQ(lang.Tr("missing.key"), "missing.key");
    EXPECT_TRUE(lang.Has("hello"));
    EXPECT_FALSE(lang.Has("missing.key"));
}

TEST(Lang, ShippedEnglish) {
    const std::string contents =
        perlin::file::Read(perlin::test::sourcePath("resources/localization/en_US.json"));
    ASSERT_FALSE(contents.empty());
    std::unordered_map<std::string, std::string> shipped;
    EXPECT_TRUE(Lang::ParseJson(contents, shipped));
    EXPECT_GE(shipped.size(), 341);
    EXPECT_FALSE(Lang::ParseJson(R"({"menu.game":"changed","bad":42})", shipped));
    EXPECT_EQ(shipped.at("menu.game"), "Game Menu");
    EXPECT_FALSE(Lang::ParseJson("[]", shipped));
    EXPECT_FALSE(Lang::ParseJson("{", shipped));
    for (const auto& [key, text] : shipped)
        EXPECT_FALSE(text.empty()) << key;

    Lang& lang = Lang::Get();
    lang.Configure("", "", "en_US");
    EXPECT_EQ(perlin::i18n::TrHeading("options.language", "Language"), "Language");
    EXPECT_EQ(lang.Tr("options.language"), "Language...");
    EXPECT_EQ(lang.Tr("perlin.shaders.applyChanges"), "Apply Changes");
    EXPECT_EQ(lang.Tr("perlin.options.fieldOfView"), "Field of View");
    EXPECT_EQ(lang.Tr("perlin.debug.block", {"1", "2", "3"}), "Block: 1 2 3");
    EXPECT_EQ(lang.Tr("perlin.debug.memory", {"50", "10", "20"}), "RAM: 50% 10/20MB");
    EXPECT_EQ(lang.Tr("perlin.debug.vram", {"300", "200", "100"}),
              "VRAM: 300MB (200MB dedicated, 100MB shared)");
    EXPECT_EQ(lang.Tr("perlin.title.fps", {"60"}), "60 FPS");
    EXPECT_EQ(lang.Tr("perlin.disconnect.lost"), "Connection Lost");
    EXPECT_EQ(lang.Tr("perlin.disconnect.lost_reason"), "The connection to the server was lost.");
    EXPECT_EQ(lang.Tr("perlin.disconnect.rejoin"), "Rejoin");
}

TEST(Lang, UserFilesOverrideThePackAndTheClient) {
    const std::string fixtures = perlin::test::sourcePath("tests/interface/data/localization");
    Lang& lang = Lang::Get();
    lang.Configure(fixtures, fixtures, "xx_TEST");
    EXPECT_EQ(lang.Tr("menu.game"), "Native menu");
    EXPECT_EQ(lang.Tr("perlin.chat.server"), "Local server");
    EXPECT_EQ(lang.Tr("perlin.chat.preview_player"), "User player");
    EXPECT_EQ(lang.Tr("perlin.disconnect.rejoin"), "Rejoin");
    const auto available = lang.Languages();
    EXPECT_EQ(std::ranges::count(available, "xx_TEST", &perlin::i18n::LanguageInfo::code), 1);
    const auto version = lang.Version();
    lang.Configure(fixtures, fixtures, "xx_TEST");
    EXPECT_EQ(lang.Version(), version);
    lang.Configure(fixtures, fixtures, "../invalid");
    EXPECT_EQ(lang.Language(), "en_US");
    EXPECT_EQ(lang.Tr("perlin.chat.server"), "Server");
}

TEST(Lang, ServerPacksReplaceTheTextsWhileTheyAreMounted) {
    namespace fs = std::filesystem;
    using perlin::file::Write;
    const perlin::test::TempDirectory sandbox;
    const fs::path game = sandbox.Path() / "game", data = sandbox.Path() / "data",
                   pack = sandbox.Path() / "pack";
    Write(game / "texts" / "en_US.lang", "a=Game\nb=Game\nc=Game\n");
    Write(game / "texts" / "xx_TEST.lang", "b=Localized\n");
    Write(data / "lang" / "xx_TEST.lang", "c=User\n");
    Write(pack / "texts" / "en_US.lang", "a=Pack\nb=Pack\nnew=Pack\n");
    Write(pack / "texts" / "xx_TEST.lang", "c=Pack\n");

    Lang& lang = Lang::Get();
    auto& packs = perlin::ServerPacks::Instance();
    const auto configure = [&] {
        lang.Configure(game.string(), data.string(), "xx_TEST");
    };
    configure();
    EXPECT_EQ(lang.Tr("a"), "Game");
    EXPECT_FALSE(lang.Has("new"));

    packs.AddDirectory(pack.string());
    configure();
    EXPECT_EQ(lang.Tr("a"), "Pack");
    EXPECT_EQ(lang.Tr("b"), "Localized");
    EXPECT_EQ(lang.Tr("c"), "User");
    EXPECT_EQ(lang.Tr("new"), "Pack");

    fs::remove_all(pack);
    packs.AddDirectory(pack.string());
    configure();
    EXPECT_EQ(lang.Tr("a"), "Game");
    EXPECT_FALSE(lang.Has("new"));

    // A file of the game that changed on disk is read again with the packs.
    const auto written = fs::last_write_time(game / "texts" / "en_US.lang");
    Write(game / "texts" / "en_US.lang", "a=Updated\n");
    fs::last_write_time(game / "texts" / "en_US.lang", written + std::chrono::hours(1));
    packs.AddDirectory(pack.string());
    configure();
    EXPECT_EQ(lang.Tr("a"), "Updated");
}
