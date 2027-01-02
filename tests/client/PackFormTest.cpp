#include "TestEnvironment.hpp"
#include "client/screen/screens/forms/FormValues.hpp"
#include "client/screen/screens/forms/FormScreen.hpp"
#include "client/systems/multiplayer/bedrock/GameSession.hpp"
#include "network/Stream.hpp"
#include "util/FileIo.hpp"

#include <gtest/gtest.h>
#include <algorithm>
#include <filesystem>

namespace {
    using namespace perlin;

    constexpr const char* definitions = R"UI({
        "namespace": "server_form",
        "third_party_server_screen": {"type": "screen", "controls": [{"server_form_factory": {"type": "factory",
            "control_ids": {"long_form": "@server_form.menu"}}}]},
        "custom_form": {"type": "panel", "controls": [
            {"fields": {"type": "stack_panel", "size": [100, "100%c"], "collection_name": "custom_form",
                "factory": {"name": "buttons", "control_ids": {"toggle": "@server_form.field",
                    "dropdown": "@server_form.picker", "label": "@server_form.notes",
                    "input": "@server_form.answer", "step_slider": "@server_form.choice"}}}},
            {"submit": {"type": "button", "size": [100, 20], "button_mappings": [
                {"to_button_id": "button.submit_custom_form", "mapping_type": "pressed"}]}}]},
        "field": {"type": "stack_panel", "size": [100, "100%c"], "collection_name": "artwork",
            "property_bag": {"#collection_length": ["switch"]},
            "factory": {"name": "artwork_factory", "control_ids": {"switch": "@server_form.switch"}}},
        "switch": {"type": "toggle", "size": [30, 18], "toggle_name": "custom_toggle",
            "bindings": [{"binding_type": "collection", "binding_collection_name": "custom_form",
                "binding_name": "#custom_toggle_state", "binding_name_override": "#toggle_state"}]},
        "picker": {"type": "stack_panel", "size": [100, "100%c"], "controls": [
            {"open": {"type": "toggle", "size": [30, 18], "toggle_name": "pack_list"}},
            {"list": {"type": "label", "text": "Pick a player", "localize": false, "bindings": [
                {"binding_type": "view", "source_control_name": "open", "resolve_sibling_scope": true,
                 "source_property_name": "#toggle_state", "target_property_name": "#visible"}]}},
            {"options": {"type": "stack_panel", "size": [100, "100%c"], "collection_name": "custom_dropdown",
                "factory": {"name": "buttons", "control_name": "server_form.option"},
                "bindings": [{"binding_type": "collection", "binding_collection_name": "custom_form",
                    "binding_name": "#custom_dropdown_length",
                    "binding_name_override": "#collection_length"}]}}]},
        "option": {"type": "toggle", "size": [100, 16], "toggle_name": "custom_dropdown_radio_toggle",
            "radio_toggle_group": true, "checked_control": "chosen", "controls": [
                {"chosen": {"type": "image", "texture": "textures/chosen", "size": [4, 4]}},
                {"name": {"type": "label", "text": "#custom_radio_text", "localize": false, "bindings": [
                    {"binding_type": "collection", "binding_collection_name": "custom_dropdown",
                     "binding_name": "#custom_radio_text"}]}}],
            "bindings": [{"binding_type": "collection", "binding_collection_name": "custom_dropdown",
                "binding_name": "#custom_radio_toggled", "binding_name_override": "#toggle_state"}]},
        "tab": {"type": "toggle", "size": [30, 18], "toggle_name": "pack_tabs", "radio_toggle_group": true,
            "checked_control": "on", "controls": [
                {"on": {"type": "image", "texture": "$shown", "size": [4, 4]}}]},
        "notes": {"type": "stack_panel", "size": [100, "100%c"], "controls": [
            {"first@server_form.tab": {"$shown": "textures/first"}},
            {"second@server_form.tab": {"$shown": "textures/second"}},
            {"search": {"type": "edit_box", "size": [100, 20], "text_box_name": "pack_search",
                "text_control": "typed", "controls": [{"typed": {"type": "label", "text": "#item_name",
                    "localize": false, "property_bag": {"#property_field": "#item_name"}}}]}}]},
        "answer": {"type": "edit_box", "size": [100, 20], "text_box_name": "custom_input",
            "text_control": "typed", "controls": [{"typed": {"type": "label", "text": "#item_name",
                "localize": false}}]},
        "choice": {"type": "dropdown", "size": [30, 18], "toggle_name": "pack_choice",
            "dropdown_name": "pack_choice"},
        "menu": {"type": "panel", "controls": [
            {"close": {"type": "button", "size": [10, 10], "anchor_from": "top_right", "anchor_to": "top_right",
                "button_mappings": [{"to_button_id": "button.menu_exit", "mapping_type": "pressed"}]}},
            {"help@server_form.help": {}}, {"friends@server_form.friends": {}}, {"shop@server_form.shop": {}},
            {"chest@server_form.chest": {}}, {"store@server_form.store": {}}]},
        "titled": {"type": "panel", "$is|default": "", "bindings": [{"binding_name": "#title_text"},
            {"binding_type": "view", "source_property_name": "(#title_text = $is)",
             "target_property_name": "#visible"}]},
        "help@server_form.titled": {"$is": "Help", "controls": [
            {"text": {"type": "label", "text": "Written by the pack", "localize": false}}]},
        "friends@server_form.titled": {"$is": "Friends", "controls": [
            {"search": {"type": "edit_box", "size": [100, 20], "text_control": "typed", "max_length": 4,
                "controls": [{"typed": {"type": "label", "text": "#item_name", "localize": false,
                    "property_bag": {"#property_field": "#item_name"}}}]}},
            {"rows": {"type": "stack_panel", "size": [100, "100%c"], "collection_name": "form_buttons",
                "factory": {"name": "buttons", "control_ids": {"button": "@server_form.friend"}}}}]},
        "row_button": {"type": "button", "size": [100, 20], "button_mappings": [
            {"to_button_id": "button.form_button_click", "mapping_type": "pressed"}]},
        "store@server_form.titled": {"$is": "Store", "controls": [
            {"sections": {"type": "stack_panel", "size": [100, "100%c"], "collection_name": "form_buttons",
                "property_bag": {"#collection_length": 2},
                "factory": {"name": "button_list_factory", "control_name": "server_form.section"}}}]},
        "section": {"type": "stack_panel", "size": [100, "100%c"], "collection_name": "lazy",
            "property_bag": {"#collection_length": ["entry"]},
            "factory": {"name": "lazy_factory", "control_ids": {"entry": "@server_form.entry"}}},
        "entry": {"type": "stack_panel", "size": [100, "100%c"], "controls": [
            {"open@server_form.row_button": {"bindings": [
                {"binding_type": "collection_details", "binding_collection_name": "form_buttons"}]}},
            {"wishlist@server_form.row_button": {"bindings": [
                {"binding_type": "collection_details", "binding_collection_name": "form_buttons"},
                {"binding_type": "view", "source_property_name": "(#index + 2)",
                 "target_property_name": "#collection_index"}]}}]},
        "friend@server_form.row_button": {"bindings": [
            {"binding_type": "collection", "binding_collection_name": "form_buttons",
             "binding_name": "#form_button_text"},
            {"binding_type": "view", "source_control_name": "typed", "source_property_name": "#item_name",
             "target_property_name": "#filter"},
            {"binding_type": "view", "target_property_name": "#visible", "source_property_name":
             "((#filter = '') or not ((#form_button_text - #filter) = #form_button_text))"}]},
        "shop@server_form.titled": {"$is": "Shop", "controls": [
            {"offer@server_form.row_button": {"collection_index": 0, "bindings": [
                {"binding_type": "collection_details", "binding_collection_name": "form_buttons"}],
                "controls": [{"icon": {"type": "custom", "renderer": "inventory_item_renderer", "size": [16, 16],
                    "bindings": [{"binding_type": "collection", "binding_collection_name": "form_buttons",
                        "binding_name": "#form_button_texture"},
                        {"binding_type": "view", "source_property_name": "(('~' + #form_button_texture) - '~')",
                         "target_property_name": "#item_id_aux"}]}}]}}]},
        "chest@server_form.titled": {"$is": "Chest", "controls": [
            {"slot@server_form.row_button": {"collection_index": 0, "bindings": [
                {"binding_type": "collection_details", "binding_collection_name": "form_buttons"}],
                "controls": [{"icon": {"type": "custom", "renderer": "inventory_item_renderer", "size": [16, 16],
                    "bindings": [{"binding_type": "collection", "binding_collection_name": "form_buttons",
                        "binding_name": "#form_button_texture"},
                        {"binding_type": "view", "source_property_name":
                         "((#form_button_texture - (#form_button_texture % 65536)) / 65536)",
                         "target_property_name": "#item_id_aux"}]}}]}}]}
    })UI";

    class PackForm : public testing::Test {
    protected:
        void SetUp() override {
            const auto pack = data.Path() / "pack";
            std::filesystem::create_directories(pack / "ui");
            ASSERT_TRUE(file::Write(pack / "ui" / "server_form.json", definitions));
            ui.Warm({pack.string()});
            ASSERT_TRUE(ui.WaitReady(10000)) << ui.Problem();
        }

        void Open(const char* title, std::vector<ui::FormButton> buttons) {
            form = {};
            form.title = title;
            form.buttons = std::move(buttons);
            ui.BeginForm();
        }
        bool Build() {
            float content = 0, view = 0;
            return ui.Build(form, 320, 180, 0, scene, content, view);
        }

        test::TempDataDir data;
        ui::FormUi ui;
        ui::FormModel form;
        ui::SceneDoc scene;
    };

    std::string WidgetIn(const std::vector<ui::SceneNode>& nodes) {
        for (const auto& node : nodes) {
            if (node.id.starts_with("widget:")) {
                return node.id;
            }
            if (auto found = WidgetIn(node.children); !found.empty()) {
                return found;
            }
        }
        return {};
    }

    const ui::SceneNode* ItemIn(const std::vector<ui::SceneNode>& nodes) {
        for (const auto& node : nodes) {
            if (node.kind == ui::SceneNode::Item) {
                return &node;
            }
            if (const auto* found = ItemIn(node.children)) {
                return found;
            }
        }
        return nullptr;
    }
}

TEST_F(PackForm, ShowsAPageThatReplacesTheButtons) {
    Open("Help", {{"Accept"}});
    EXPECT_TRUE(Build()) << ui.Problem();
    EXPECT_FALSE(ui::SceneHasId(scene, "fb:", true));
}

TEST_F(PackForm, AnActionMenuOverrideKeepsTheSettingsForm) {
    Open("Help", {{"Settings"}});
    ASSERT_TRUE(Build()) << ui.Problem();
    Open("Settings", {});
    form.type = ui::FormModel::Type::Custom;
    ASSERT_TRUE(Build()) << ui.Problem();
    EXPECT_TRUE(ui::SceneHasId(scene, "submit"));
}

TEST_F(PackForm, StoreSectionsKeepTheirRowsAndCanRedirectAnAction) {
    Open("Store", {{"First"}, {"Second"}, {"Save first"}, {"Save second"}});
    ASSERT_TRUE(Build()) << ui.Problem();
    for (int i = 0; i < 4; ++i) {
        const auto id = "fb:" + std::to_string(i);
        EXPECT_TRUE(ui::SceneHasId(scene, id)) << id;
        std::string answer;
        EXPECT_TRUE(ui::FormClick(form, id, answer));
        EXPECT_EQ(answer, std::to_string(i));
    }
}

TEST_F(PackForm, NestedSwitchesEditTheCorrectSetting) {
    ASSERT_TRUE(ui::ParseForm(18, R"({"type":"custom_form","title":"Social","content":[
        {"type":"toggle","text":"Appear Offline","default":false},
        {"type":"label","text":"Invites"},
        {"type":"toggle","text":"Friend Invites","default":true}]})",
                              form));
    ui.BeginForm();
    ASSERT_TRUE(Build()) << ui.Problem();
    EXPECT_TRUE(ui::SceneHasId(scene, "t:0"));
    EXPECT_TRUE(ui::SceneHasId(scene, "t:2"));
    EXPECT_TRUE(ui::SceneHasId(scene, "submit"));
    std::string answer;
    EXPECT_FALSE(ui::FormClick(form, "t:2", answer));
    ASSERT_TRUE(Build()) << ui.Problem();
    ASSERT_TRUE(ui::FormClick(form, "submit", answer));
    EXPECT_EQ(answer, "[false,null,false]");
}

TEST(ServerForm, SocialSettingsAndStoreChoicesReachTheWire) {
    std::vector<proto::ModalFormResponsePacket> replies;
    bedrock::GameSession session;
    session.BeginReplayMode("forms", 7, kBedrockProtocol);
    session.Observers().SetSentTap([&](uint32_t id, const std::vector<uint8_t>& bytes) {
        if (id != proto::ModalFormResponsePacket::kId)
            return;
        net::ReadStream stream(bytes.data(), bytes.size());
        ASSERT_TRUE(proto::Read(stream, replies.emplace_back()));
        EXPECT_EQ(stream.remaining(), 0u);
    });
    ui::FormModel model;
    std::string answer;
    ASSERT_TRUE(ui::ParseForm(18, R"({
        "type":"custom_form","title":"Social","content":[
            {"type":"toggle","text":"Appear Offline","default":false},
            {"type":"label","text":"Invites"},
            {"type":"toggle","text":"Friend Invites","default":true},
            {"type":"new_control","default":7},
            {"type":"toggle","text":"Party Invites","default":1},
            {"type":"multiselect","options":["A","B","C"],"default":[2,0]}]})",
                              model));
    EXPECT_FALSE(ui::FormClick(model, "t:0", answer));
    EXPECT_FALSE(ui::FormClick(model, "t:2", answer));
    EXPECT_FALSE(ui::FormClick(model, "d:5", answer));
    EXPECT_FALSE(ui::FormClick(model, "r:1", answer));
    EXPECT_FALSE(ui::FormClick(model, "r:2", answer));
    EXPECT_FALSE(ui::FormDismissDropdown(model, "submit"));
    ASSERT_TRUE(ui::FormClick(model, "submit", answer));
    EXPECT_TRUE(session.SendFormResponse(model.id, &answer, false));

    ASSERT_TRUE(ui::ParseForm(19, R"({"type":"form","buttons":[
        {"text":"First","type":"label"},{"text":"Second"}]})",
                              model));
    ASSERT_TRUE(ui::FormClick(model, "fb:1", answer));
    EXPECT_TRUE(session.SendFormResponse(model.id, &answer, false));
    ASSERT_TRUE(ui::ParseForm(20, R"({"type":"form","elements":[
        {"text":"Title","type":"header"},{"text":"First","type":"button"}]})",
                              model));
    EXPECT_FALSE(ui::FormClick(model, "fb:0", answer));
    ASSERT_TRUE(ui::FormClick(model, "fb:1", answer));
    answer += '\n';
    EXPECT_TRUE(session.SendFormResponse(model.id, &answer, false));
    EXPECT_TRUE(session.SendFormResponse(21, nullptr, false));
    session.Observers().SetSentTap({});

    ASSERT_EQ(replies.size(), 4u);
    EXPECT_EQ(replies[0].formId, 18u);
    EXPECT_EQ(replies[0].data, "[true,null,false,7,true,[0,1]]\n");
    EXPECT_EQ(replies[1].data, "1\n");
    EXPECT_EQ(replies[2].data, "0\n");
    EXPECT_FALSE(replies[3].data);
    EXPECT_TRUE(replies[3].hasCancelReason);
    EXPECT_EQ(replies[3].cancelReason, proto::ModalFormResponsePacketCancelReason::Closed);
}

TEST_F(PackForm, OpensTheListOfAPackInASettingsForm) {
    ASSERT_TRUE(ui::ParseForm(19, R"({"type":"custom_form","title":"Invite","content":[
        {"type":"dropdown","text":"Someone online","options":["-","Alex"],"default":1},
        {"type":"toggle","text":"Public","default":false}]})",
                              form));
    ui.BeginForm();
    const auto shown = [&] {
        return ui::DumpScene(scene).contains("Pick a player");
    };
    ASSERT_TRUE(Build()) << ui.Problem();
    EXPECT_FALSE(shown());
    EXPECT_TRUE(ui::SceneHasId(scene, "t:1")) << "the game keeps the settings it knows";
    const std::string open = WidgetIn(scene.scene.nodes);
    ASSERT_TRUE(ui.PressWidget(open, form));
    ASSERT_TRUE(Build());
    EXPECT_TRUE(shown());
    ASSERT_TRUE(ui.PressWidget(open, form));
    ASSERT_TRUE(Build());
    EXPECT_FALSE(shown());
    std::string answer;
    ASSERT_TRUE(ui::FormClick(form, "submit", answer));
    EXPECT_EQ(answer, "[1,false]") << "the pack's own switch is no answer";
}

TEST_F(PackForm, ThePackListOffersTheOptionsOfItsRow) {
    ASSERT_TRUE(ui::ParseForm(20, R"({"type":"custom_form","title":"Invite","content":[
        {"type":"dropdown","text":"Someone online","options":["-","Alex","Noor"],"default":0},
        {"type":"dropdown","text":"Map","options":["Castle","Harbour"],"default":1}]})",
                              form));
    ui.BeginForm();
    ASSERT_TRUE(Build()) << ui.Problem();
    EXPECT_FALSE(ui::SceneHasId(scene, "r:", true));
    std::vector<std::string> lists;
    const auto collect = [&](const auto& self, const std::vector<ui::SceneNode>& nodes) -> void {
        for (const auto& node : nodes) {
            if (node.id.starts_with("widget:"))
                lists.push_back(node.id);
            self(self, node.children);
        }
    };
    collect(collect, scene.scene.nodes);
    ASSERT_EQ(lists.size(), 2u);

    std::string answer;
    ASSERT_TRUE(ui.PressWidget(lists[0], form));
    ASSERT_TRUE(Build());
    EXPECT_TRUE(ui::SceneHasText(scene, "Noor"));
    EXPECT_FALSE(ui::SceneHasText(scene, "Harbour"));
    EXPECT_FALSE(ui::FormDismissDropdown(form, "")) << "a click elsewhere leaves the pack's list open";
    EXPECT_FALSE(ui::FormClick(form, "r:2", answer));
    ASSERT_TRUE(Build());
    EXPECT_TRUE(ui::SceneHasText(scene, "Alex")) << "choosing leaves the pack's list open";

    ASSERT_TRUE(ui.PressWidget(lists[1], form));
    ASSERT_TRUE(Build());
    EXPECT_TRUE(ui::SceneHasText(scene, "Harbour"));
    EXPECT_FALSE(ui::SceneHasText(scene, "Alex"));
    EXPECT_FALSE(ui::FormClick(form, "r:0", answer));
    ASSERT_TRUE(ui.PressWidget(lists[1], form));
    ASSERT_TRUE(Build());
    EXPECT_FALSE(ui::SceneHasId(scene, "r:", true));
    ASSERT_TRUE(ui::FormClick(form, "submit", answer));
    EXPECT_EQ(answer, "[2,0]");
}

TEST_F(PackForm, TabsAndSearchOfThePackAreNoSettings) {
    ASSERT_TRUE(ui::ParseForm(21, R"({"type":"custom_form","title":"Invite","content":[
        {"type":"label","text":"Players"},
        {"type":"input","text":"Name","placeholder":"","default":"Alex"},
        {"type":"dropdown","text":"Map","options":["Castle","Harbour"],"default":1}]})",
                              form));
    ui.BeginForm();
    const auto draws = [&](const char* texture) {
        return ui::DumpScene(scene).contains(texture);
    };
    ASSERT_TRUE(Build()) << ui.Problem();
    EXPECT_TRUE(draws("textures/first"));
    EXPECT_FALSE(draws("textures/second"));
    ASSERT_TRUE(ui.SelectTab("radio:1:pack_tabs"));
    ASSERT_TRUE(Build());
    EXPECT_FALSE(draws("textures/first"));
    EXPECT_TRUE(draws("textures/second"));

    EXPECT_TRUE(ui::SceneHasId(scene, "i:1")) << "the game keeps the text box of its setting";
    const std::string search = WidgetIn(scene.scene.nodes);
    ASSERT_TRUE(search.contains("/search")) << search;
    ASSERT_TRUE(ui.PressWidget(search, form));
    EXPECT_TRUE(ui.Type({.character = true, .key = 'N'}));
    ASSERT_TRUE(Build());
    EXPECT_TRUE(ui::DumpScene(scene).contains("N_"));
    std::string answer;
    ASSERT_TRUE(ui::FormClick(form, "submit", answer));
    EXPECT_EQ(answer, R"([null,"Alex",1])");
}

TEST_F(PackForm, AListUnderAnotherNameStillOpens) {
    ASSERT_TRUE(ui::ParseForm(22, R"({"type":"custom_form","title":"Map","content":[
        {"type":"step_slider","text":"Map","steps":["Castle","Harbour"],"default":1}]})",
                              form));
    ui.BeginForm();
    ASSERT_TRUE(Build()) << ui.Problem();
    EXPECT_TRUE(ui::SceneHasId(scene, "d:0"));
    std::string answer;
    EXPECT_FALSE(ui::FormClick(form, "d:0", answer));
    EXPECT_EQ(form.openDropdown, 0);
    EXPECT_TRUE(ui::FormDismissDropdown(form, ""));
}

TEST_F(PackForm, FiltersItsRowsWithTheTypedText) {
    Open("Friends", {{"Alex"}, {"Noor"}});
    ASSERT_TRUE(Build()) << ui.Problem();
    EXPECT_TRUE(ui::SceneHasId(scene, "fb:0"));
    EXPECT_TRUE(ui::SceneHasId(scene, "fb:1"));

    ASSERT_TRUE(ui.PressWidget(WidgetIn(scene.scene.nodes), form));
    for (const char c : {'N', 'o', 'o', 'r', 'x'}) {
        InputManager::Typed typed;
        typed.character = true;
        typed.key = c;
        EXPECT_TRUE(ui.Type(typed));
    }
    ASSERT_TRUE(Build());
    EXPECT_FALSE(ui::SceneHasId(scene, "fb:0"));
    EXPECT_TRUE(ui::SceneHasId(scene, "fb:1")) << "the box takes four characters";

    EXPECT_TRUE(ui.StopEditing());
    EXPECT_FALSE(ui.Type({})) << "a box without the keyboard types nothing";
    Open("Friends", {{"Alex"}, {"Noor"}});
    ASSERT_TRUE(Build());
    EXPECT_TRUE(ui::SceneHasId(scene, "fb:0")) << "the next form starts with an empty box";
}

TEST(DataDrivenForm, ReadsButtonsThatCountTheirClicks) {
    perlin::json::Value root;
    std::string error;
    ASSERT_TRUE(
        perlin::json::Value::Parse(R"({"title":"T","top_close_button_visible":true,"layout":{"length":2,
        "0":{"button_visible":true,"visible":true,"label":"Claim","onClick":3},
        "1":{"row_visible":true,"visible":true,"layout":{"length":2,
            "0":{"button_visible":true,"visible":true,"label":"One","onClick":0},
            "1":{"button_visible":true,"visible":true,"label":"Two","onClick":0,"disabled":true}}}},
        "closeButton":{"button_visible":true,"visible":true,"label":"Close","onClick":0}})",
                                   root, error));
    perlin::ui::FormModel model;
    ASSERT_TRUE(perlin::ui::ParseDdui({"minecraft:custom_form", 1, std::nullopt}, root, model));
    ASSERT_EQ(model.elements.size(), 4);
    EXPECT_EQ(model.elements[0].text, "Claim");
    EXPECT_EQ(perlin::ui::DduiClickValue(model.elements[0]).NumberOr(), 4);
    EXPECT_FALSE(model.elements[1].disabled);
    EXPECT_EQ(model.elements[1].wirePath, "layout[1].layout[0].onClick");
    EXPECT_TRUE(model.elements[2].disabled);
    EXPECT_EQ(model.elements[3].text, "Close");
}

TEST(FormPictures, ListsEachTextureFileOnce) {
    ui::SceneDoc doc;
    ui::SceneNode panel, title, head;
    panel.src = "textures/ui/background";
    title.src = "textures/ui/title";
    head.src = "mchead:player";
    panel.children = {title, head, title};
    doc.scene.nodes = {panel};
    doc.scene.lists["rows"] = {title, head};
    EXPECT_EQ(ui::PicturesOf(doc),
              (std::vector<std::string>{"textures/ui/background", "textures/ui/title"}));
}

TEST(FormNumbers, SliderLabelsPrintThePlainNumber) {
    EXPECT_EQ(perlin::ui::FormSliderText(4), "4");
    EXPECT_EQ(perlin::ui::FormSliderText(0.1), "0.1");
    EXPECT_EQ(perlin::ui::FormatFormNumber(4), "4.0");
}

TEST_F(PackForm, DrawsTheItemBehindANumber) {
    constexpr int emerald = 512, data = 3;
    Open("Shop",
         {{"Buy", "path", std::to_string(emerald * 65536 + data)}, {"Picture", "path", "textures/a"}});
    int lookups = 0;
    ui::NameFormItems(form, [&](int id) {
        ++lookups;
        return id == emerald ? std::string("minecraft:emerald") : std::string();
    });
    EXPECT_EQ(lookups, 1) << "only numbers are items";
    ASSERT_TRUE(Build()) << ui.Problem();
    const auto* item = ItemIn(scene.scene.nodes);
    ASSERT_NE(item, nullptr);
    EXPECT_EQ(item->key, "minecraft:emerald;3");
}

TEST_F(PackForm, DrawsTheItemOfAChestForm) {
    // The packed number, as the Chest-UI script sends it: 65536 times the item, 32768 for the glint.
    struct Case {
        int packed, id;
        const char *key, *glint;
    };
    for (const auto& c : {Case{259 * 65536, 259, "minecraft:item;0", ""},
                          Case{259 * 65536 + 32768, 259, "minecraft:item;0", "1"},
                          Case{35 * 65536 + 14, 35, "minecraft:item;14", ""},
                          Case{-1281 * 65536, -1281, "minecraft:item;0", ""},
                          Case{-1281 * 65536 + 32768, -1281, "minecraft:item;0", "1"}}) {
        Open("Chest", {{"Slot", "path", std::to_string(c.packed)}});
        ui::NameFormItems(form, [&](int id) {
            return id == c.id ? std::string("minecraft:item") : std::string();
        });
        ASSERT_TRUE(Build()) << ui.Problem();
        const auto* item = ItemIn(scene.scene.nodes);
        ASSERT_NE(item, nullptr) << c.packed;
        EXPECT_EQ(item->key, c.key) << c.packed;
        EXPECT_EQ(item->glint, c.glint) << c.packed;
    }
}

TEST_F(PackForm, LeavesAnEmptyChestSlotEmpty) {
    Open("Chest", {{"Slot", "path", std::to_string(65536)}, {"", "", ""}});
    const auto stone = [](int id) {
        return id == 1 ? std::string("minecraft:stone") : std::string();
    };
    ui::NameFormItems(form, stone);
    form.buttons[0] = {"", "", ""};
    ASSERT_TRUE(Build()) << ui.Problem();
    EXPECT_EQ(ItemIn(scene.scene.nodes), nullptr);
}
