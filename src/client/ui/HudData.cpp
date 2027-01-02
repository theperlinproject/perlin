#include "client/ui/HudData.hpp"
#include "client/ui/BackdropPolicy.hpp"
#include "client/ui/HudRenderers.hpp"
#include "client/systems/i18n/Lang.hpp"
#include "client/ui/UiExpr.hpp"
#include "client/ui/UiPatches.hpp"
#include "network/Transport.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <initializer_list>
#include <cmath>
#include <cstring>
#include <ranges>
#include <span>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace perlin::ui {
    using namespace std::string_view_literals;
    namespace {
        json::Value B(bool v) {
            return json::Value(v);
        }
        json::Value N(double v) {
            return json::Value(v);
        }

        constexpr auto kTitleChannel = "#perlin_title_channel:"sv;
        constexpr auto kTitlePrefix = "#perlin_title_prefix:"sv;

        // The text between `before` and `after`, which is a constant.
        std::string ConstantBetween(std::string_view expr, std::string_view before, std::string_view after) {
            if (!expr.starts_with(before) || !expr.ends_with(after) ||
                expr.size() <= before.size() + after.size())
                return {};
            const std::string constant(
                expr.substr(before.size(), expr.size() - before.size() - after.size()));
            json::Value value;
            if (constant.find_first_of("#$\\") != std::string::npos || !EvalExpression(constant, {}, value) ||
                !value.IsString())
                return {};
            return value.StringOrEmpty();
        }

        // The binding that reads the title of one channel, from the two filters packs use: the title
        // contains a marker or starts with it.
        std::string TitleChannel(const std::string& expr, const std::string& saved) {
            const std::string isNew = "(not (#hud_title_text_string = " + saved + ")";
            if (const auto marker = ConstantBetween(expr, isNew + " and not ((#hud_title_text_string - ",
                                                    ") = #hud_title_text_string))");
                !marker.empty())
                return std::string(kTitleChannel) + marker;
            const auto rest = std::string_view(expr);
            const std::string sized = "(" + isNew + ") and ('%.";
            const auto times = rest.find("s' * #hud_title_text_string = ");
            if (!rest.starts_with(sized) || times == std::string_view::npos)
                return {};
            const auto length = std::string(rest.substr(sized.size(), times - sized.size()));
            const auto marker =
                ConstantBetween(expr, sized + length + "s' * #hud_title_text_string = ", "))");
            return !marker.empty() && length == std::to_string(marker.size())
                       ? std::string(kTitlePrefix) + marker
                       : std::string();
        }

        // Other predicates keep the current packet and the regular expression evaluator.
        void RouteTitleChannel(Node& node, const std::string& expr, const std::string& saved) {
            const auto channel = TitleChannel(expr, saved);
            if (channel.empty())
                return;
            for (size_t i = 0; i < node.bindings.size(); ++i) {
                auto& binding = node.bindings[i];
                const auto* name = binding.Find("binding_name");
                if (!name || name->StringOrEmpty() != "#hud_title_text_string")
                    continue;
                const auto* dest = binding.Find("binding_name_override");
                if (dest && dest->StringOrEmpty() != saved)
                    continue;
                if (!dest)
                    binding.Set("binding_name_override", json::Value(std::string("#hud_title_text_string")));
                binding.Set("binding_name", json::Value(channel));
                if (i < node.bindingSignatures.size())
                    node.bindingSignatures[i] = binding.Dump();
            }
        }
    }

    namespace {
        // The layouts of other platforms, which never show here.
        constexpr auto kForeignLayouts =
            std::to_array({"#hud_visible_centered_touch"sv, "#hud_visible_not_centered"sv,
                           "#hotbar_visible_not_centered"sv, "#hotbar_visible_not_centered_resizable"sv});
        // Each of them shows a hotbar of its own, one at a time.
        constexpr auto kHotbarLayouts =
            std::to_array({"#hotbar_with_xp_bar"sv, "#hotbar_no_xp_bar"sv, "#hotbar_with_locator_bar"sv});

        bool Names(std::span<const std::string_view> names, std::string_view name) {
            return std::ranges::find(names, name) != names.end();
        }

        std::string_view Text(const json::Value& object, const char* key) {
            const auto* value = object.Find(key);
            return value ? std::string_view(value->StringOrEmpty()) : std::string_view{};
        }

        // The value of the host that alone shows or hides a control.
        std::string_view ShownBy(const Node& node) {
            std::string_view shown;
            for (const auto& binding : node.bindings) {
                if (Text(binding, "target_property_name") == "#visible"sv)
                    return {};
                const auto name = Text(binding, "binding_name");
                const auto written = Text(binding, "binding_name_override");
                if ((written.empty() ? name : written) != "#visible"sv)
                    continue;
                const auto type = Text(binding, "binding_type");
                if (!shown.empty() || binding.Find("binding_condition") || binding.Find("ignored") ||
                    (!type.empty() && type != "global"sv))
                    return {};
                shown = name;
            }
            return shown;
        }

        template <class Visit> void VisitBelow(const Node& node, const Visit& visit) {
            const auto enter = [&](const Node& child) {
                visit(child);
                VisitBelow(child, visit);
            };
            for (const auto& child : node.children)
                enter(*child);
            if (node.gridTemplate)
                enter(*node.gridTemplate);
            for (const auto& factory : node.factoryControls)
                if (factory.second)
                    enter(*factory.second);
        }

        // Whether a control comes out the same when it was not there for a while.
        bool StartsAfresh(const Node& node) {
            if (!node.factoryControls.empty() || node.props.Find("anims"))
                return false;
            for (const char* key : {"alpha", "offset", "size", "uv", "color", "clip_ratio"})
                if (const auto* value = node.props.Find(key);
                    value && (value->IsObject() || value->StringOrEmpty().starts_with('@')))
                    return false;
            return std::ranges::all_of(node.bindings, [](const json::Value& binding) {
                const auto condition = Text(binding, "binding_condition");
                return condition.empty() || condition == "none"sv || condition == "always"sv ||
                       condition == "visible"sv || condition == "always_when_visible"sv;
            });
        }
    }

    // Keeps the panels themselves, which other controls can look up, but not what stands in them.
    size_t DeferHiddenPanels(Node& root) {
        std::vector<std::pair<const Node*, std::string_view>> reads;
        std::vector<Node*> panels;
        bool readable = true;
        const auto collectReads = [&](const Node& node) {
            for (const auto& binding : node.bindings)
                if (const auto name = Text(binding, "source_control_name"); !name.empty()) {
                    reads.emplace_back(&node, name);
                    readable = readable && name.find_first_of("($#@/") == std::string_view::npos;
                }
        };
        collectReads(root);
        VisitBelow(root, collectReads);
        if (!readable)
            return 0;
        const auto collect = [&](const auto& self, Node& node) -> void {
            for (auto& child : node.children) {
                const auto shown = ShownBy(*child);
                if (Names(kForeignLayouts, shown) || Names(kHotbarLayouts, shown))
                    panels.push_back(child.get());
                self(self, *child);
            }
        };
        collect(collect, root);
        size_t deferred = 0;
        for (Node* panel : panels) {
            if (panel->props.Find("enabled"))
                continue;
            bool plain = StartsAfresh(*panel);
            std::unordered_set<const Node*> inside;
            std::unordered_set<std::string_view> names;
            VisitBelow(*panel, [&](const Node& node) {
                inside.insert(&node);
                names.insert(node.name);
                plain = plain && StartsAfresh(node);
            });
            const bool readElsewhere = std::ranges::any_of(reads, [&](const auto& read) {
                return names.contains(read.second) && !inside.contains(read.first);
            });
            if (readElsewhere || (!plain && !Names(kForeignLayouts, ShownBy(*panel))))
                continue;
            panel->props.Set("enabled", json::Value(std::string("#visible")));
            panel->deferDisabledPanel = true;
            ++deferred;
        }
        return deferred;
    }

    // Packs multiplex HUD fields over a single title stream. A control that compares
    // its saved value with that stream must only capture matching messages. Sampling
    // the falling edge would replace the saved value with the next field's payload.
    void PrepareHudBindings(Node& node) {
        for (size_t i = 0; i < node.bindings.size(); ++i) {
            auto& binding = node.bindings[i];
            const auto* condition = binding.Find("binding_condition");
            if (!condition || condition->StringOrEmpty() != "visibility_changed")
                continue;
            const auto* source = binding.Find("binding_name");
            const auto* saved = binding.Find("binding_name_override");
            if (!source || !saved || saved->StringOrEmpty().empty())
                continue;
            const auto& name = source->StringOrEmpty();
            if (name != "#hud_title_text_string" && name != "#hud_subtitle_text_string" &&
                name != "#hud_actionbar_text_string")
                continue;
            for (const auto& view : node.bindings) {
                const auto* target = view.Find("target_property_name");
                const auto* expr = view.Find("source_property_name");
                if (!target || target->StringOrEmpty() != "#visible" || !expr ||
                    view.Find("source_control_name") || !expr->StringOrEmpty().contains(name) ||
                    !expr->StringOrEmpty().contains(saved->StringOrEmpty()))
                    continue;
                if (name == "#hud_title_text_string")
                    RouteTitleChannel(node, expr->StringOrEmpty(), saved->StringOrEmpty());
                binding.Set("binding_condition", json::Value(std::string("always_when_visible")));
                if (i < node.bindingSignatures.size())
                    node.bindingSignatures[i] = binding.Dump();
                break;
            }
        }
        for (auto& child : node.children)
            PrepareHudBindings(*child);
        if (node.gridTemplate)
            PrepareHudBindings(*node.gridTemplate);
    }

    Vars EngineRootVariables() {
        Vars v;
        json::Value xp = json::Value::MakeArray();
        xp.Push(json::Value(0.5019608));
        xp.Push(json::Value(1.0));
        xp.Push(json::Value(0.1254902));
        v["$experience_text_color"] = xp;
        v["$desktop_screen"] = json::Value(true);
        v["$pocket_screen"] = json::Value(false);
        v["$console_screen"] = json::Value(false);
        v["$gamepad_screen"] = json::Value(false);
        v["$touch"] = json::Value(false);
        v["$education_edition"] = json::Value(false);
        v["$compress_hud_width"] = json::Value(false);
        v["$is_editor_mode_enabled"] = json::Value(false);
        v["$is_holographic"] = json::Value(false);
        v["$is_vr"] = json::Value(false);
        v["$splitscreen"] = json::Value(false);
        v["$ps4"] = json::Value(false);
        v["$xbox"] = json::Value(false);
        v["$switch"] = json::Value(false);

        for (const char* on : {"$win10_edition",
                               "$microsoft_os",
                               "$ms_platform",
                               "$is_desktop",
                               "$ignore_edu_pause",
                               "$is_publish",
                               "$is_xboxlive_enabled",
                               "$is_realms_enabled",
                               "$gamepad_supported",
                               "$keyboard_and_mouse_supported",
                               "$can_quit",
                               "$supports_clipboard_set",
                               "$screen_transitions_enabled",
                               "$use_animation",
                               "$new_video_settings",
                               "$display_copyright_info",
                               "$sales_disabled_on_screen",
                               "$unlock_full_game_button_ignored",
                               "$featured_world_ignored",
                               "$edu_feedback_ignored",
                               "$edu_ignore_cloud_storage",
                               "$supports_user_configured_safezone",
                               "$use_smithing_table_2_ui"})
            v[on] = json::Value(true);
        // Perlin owns loading screens. The base screen's transparent exit spinner
        // otherwise keeps the HUD and every idle form animating indefinitely.
        for (const char* off : {"$use_loading_bars",
                                "$is_console",
                                "$console_edition",
                                "$pocket_edition",
                                "$osx_edition",
                                "$apple_os",
                                "$google_os",
                                "$nx_os",
                                "$is_android",
                                "$is_ios",
                                "$is_ps4",
                                "$is_ps5",
                                "$xbox_one",
                                "$thirdpartyconsole",
                                "$is_big_screen",
                                "$is_low_memory_device",
                                "$trial",
                                "$is_new_trial_mode_enabled",
                                "$is_preview_app",
                                "$beta_build",
                                "$pre_release",
                                "$creator_build",
                                "$touch_supported",
                                "$file_picking_supported",
                                "$supports_share",
                                "$is_worldbuilder",
                                "$is_mashup",
                                "$is_secondary_client",
                                "$can_splitscreen",
                                "$is_seeds_enabled",
                                "$supports_add_friend",
                                "$supports_flite_tts",
                                "$platform_tts_exists",
                                "$supports_launching_legacy_version",
                                "$supports_legacy_worlds",
                                "$legacy_worlds_share_storage",
                                "$legacy_worlds_supports_migration",
                                "$auto_fetch_legacy_worlds",
                                "$is_nx_link_unlink_enabled",
                                "$device_must_be_removed_for_xbl_signin",
                                "$requires_xbl_signin_to_play",
                                "$is_editor_playtest_roundtrip",
                                "$built_with_ore_ui_docs_and_tests",
                                "$test_infrastructure_disabled",
                                "$debug_settings",
                                "$show_debug_panel",
                                "$ignore_3rd_party_servers",
                                "$ignore_add_servers",
                                "$content_cards_enabled",
                                "$storage_location_switch_enabled",
                                "$is_holographic",
                                "$pause_menu_icon_settings_layout",
                                "$no_buttons_visible",
                                "$single_button_visible",
                                "$two_buttons_visible",
                                "$three_buttons_visible",
                                "$destructive_two_buttons_visible",
                                "$destructive_three_buttons_visible",
                                "$single_button_checkbox_visible",
                                "$two_buttons_checkbox_visible"})
            v[off] = json::Value(false);
        for (const char* zero : {"$top_vertical_safezone_size", "$bottom_vertical_safezone_size",
                                 "$left_horizontal_safezone_size", "$right_horizontal_safezone_size"})
            v[zero] = json::Value(0.0);
        v["$version"] = json::Value(std::string(kBedrockVersion));
        v["$store_button_text"] = json::Value(std::string("menu.store"));
        return v;
    }

    Vars ChestTitleVariables(const std::string& title) {
        Vars vars = EngineRootVariables();
        vars["$container_title"] = json::Value(title);
        vars["$localize_title"] = json::Value(false);
        return vars;
    }

    bool HudData::Global(const std::string& name, json::Value& out) const {
        const bool survival = s.Survival();
        const bool spectator = s.mode == GameMode::Spectator;
        const bool hud = s.visible;
        const auto set = [&](json::Value v) {
            out = std::move(v);
            return true;
        };

        if (name == "#hud_visible"sv || name == "#show_cursor"sv)
            return set(B(hud));
        if (name == "#helper_description"sv) {
            reads.helper = true;
            return set(json::Value(s.aimsAtEntity ? "hudScreen.tooltip.hit" : ""));
        }
        if (name == "#hud_visible_centered"sv || name == "#hud_visible_centered_gui_elements"sv)
            return set(B(hud));
        if (Names(kForeignLayouts, name))
            return set(B(false));
        if (name == "#editor_chat_visible"sv)
            return set(B(true));
        if (name == "#editor_chat_layout_active"sv)
            return set(B(false));
        if (name == "#editor_chat_offset"sv) {
            json::Value zero = json::Value::MakeArray();
            zero.As<json::Value::Array>() = {json::Value(0), json::Value(0)};
            return set(std::move(zero));
        }
        if (name == "#hud_alpha"sv)
            return set(N(1.0));
        if (name == "#hud_propagate_alpha"sv)
            return set(B(false));
        if (name == "#hotbar_visible"sv)
            return set(B(hud && s.Shows(HudElement::Hotbar)));
        if (name == "#hotbar_with_xp_bar"sv)
            return set(B(hud && survival && !s.betaWorld && !s.locatorActive));
        if (name == "#hotbar_no_xp_bar"sv)
            return set(B(hud && (!survival || s.betaWorld) && !spectator && !s.locatorActive));
        if (name == "#hotbar_with_locator_bar"sv)
            return set(B(hud && !spectator && s.locatorActive));
        if (name == "#show_survival_ui"sv)
            return set(B(hud && survival));
        if (name == "#is_armor_visible"sv)
            return set(B(hud && survival && s.armor > 0 && s.Shows(HudElement::Armor)));
        if (name == "#is_not_riding_bubbles"sv)
            return set(B(true));
        if (name == "#is_riding_bubbles"sv || name == "#survival_horse_hearts"sv ||
            name == "#creative_horse_hearts"sv || name == "#horse_hearts_touch"sv)
            return set(B(false));
        if (name == "#is_spectator_mode"sv)
            return set(B(spectator));
        if (name == "#paper_doll_visible"sv)
            return set(B(hud && s.paperDoll && s.Shows(HudElement::PaperDoll)));
        // HUD images use this value as the fraction removed from the XP bar.
        if (name == "#exp_progress"sv)
            return set(N(1.0f - std::clamp(s.xpProgress, 0.0f, 1.0f)));
        if (name == "#level_number"sv)
            return set(json::Value(std::to_string(s.xpLevel)));
        if (name == "#level_number_visible"sv)
            return set(B(survival && !s.betaWorld && s.xpLevel > 0 && s.Shows(HudElement::ProgressBar)));
        if (name == "#boss_hud_padding"sv || name == "#boss_hud_touch_padding"sv ||
            name == "#on_new_death_screen"sv)
            return set(B(false));
        if (name == "#boss_grid_dimension"sv) {
            json::Value a = json::Value::MakeArray();
            a.Push(N(1));
            a.Push(N(static_cast<double>(s.bossBars.size())));
            return set(std::move(a));
        }
        if (name == "#hotbar_grid_dimensions"sv) {
            json::Value a = json::Value::MakeArray();
            a.Push(N(9));
            a.Push(N(1));
            return set(std::move(a));
        }
        if (name == "#item_name_text_offset"sv) {
            json::Value a = json::Value::MakeArray();
            a.Push(N(0));
            a.Push(N(0));
            return set(std::move(a));
        }
        if (name == "#perlin_java_item_name_offset"sv) {
            // Java (Gui.extractSelectedItemName): the held item name's top is 59 px above the bottom
            // of the screen, 14 px lower when the player cannot be hurt. In survival the vanilla
            // item_name_text_root adds its 17 px survival buffer (bound to #show_survival_ui).
            json::Value a = json::Value::MakeArray();
            a.Push(N(0));
            a.Push(N(survival ? -23 : -26));
            return set(std::move(a));
        }
        if (name == "#item_text"sv)
            return set(json::Value(s.itemName));
        if (name == "#item_name_alpha"sv)
            return set(N(s.itemNameAlpha));
        if (name == "#actionbar_alpha"sv)
            return set(N(s.actionBarAlpha));
        if (name == "#title_alpha"sv)
            return set(N(s.titleAlpha));
        if (name == "#hud_actionbar_text_string"sv)
            return set(json::Value(s.actionBar));
        if (name == "#tip_text"sv)
            return set(json::Value(s.tipText));
        if (name == "#jukebox_text"sv)
            return set(json::Value(s.jukeboxText));
        if (const bool prefix = name.starts_with(kTitlePrefix); prefix || name.starts_with(kTitleChannel)) {
            const auto marker =
                std::string_view(name).substr(prefix ? kTitlePrefix.size() : kTitleChannel.size());
            const auto matches = [&](const std::string& title) {
                return prefix ? title.starts_with(marker) : title.contains(marker);
            };
            if (s.recentTitles && !s.title.empty() && !matches(s.title)) {
                for (const auto& title : std::views::reverse(*s.recentTitles))
                    if (matches(title))
                        return set(json::Value(title));
            }
            return set(json::Value(s.title));
        }
        if (name == "#hud_title_text_string"sv)
            return set(json::Value(s.title));
        if (name == "#hud_subtitle_text_string"sv)
            return set(json::Value(s.subtitle));
        if (name == "#tooltip_visible"sv)
            return set(B(!s.itemName.empty() && s.Shows(HudElement::Tooltips)));
        if (name == "#status_effects_visible"sv)
            return set(B(hud && !s.effects.empty() && s.Shows(HudElement::StatusEffects)));
        if (name == "#scoreboard_sidebar_visible"sv)
            return set(B(hud && s.sidebarVisible && s.style == HudStyle::Bedrock));
        if (name == "#objective_sidebar_name"sv) {
            reads.sidebarTitle = true;
            return set(json::Value(s.sidebarTitle));
        }
        if (name == "#scoreboard_sidebar_size"sv)
            return set(N(static_cast<double>(s.sidebar.size())));
        if (name == "#objective_background_opacity"sv)
            return set(N(kSidebarRowOpacity));
        if (name == "#scoreboard_objective_background_opacity"sv)
            return set(N(kSidebarHeaderOpacity));
        if (name == "#interact_visible"sv)
            return set(B(false));
        if (name == "#hud_text_background_alpha"sv)
            return set(N(kHudTextBackgroundOpacity));
        return patches::Binding(name, out);
    }

    namespace {
        // Chat factory rows use an index derived from the message id, above any position.
        constexpr int kChatIdIndexBase = 1 << 30;
        int ChatIdIndex(uint64_t id) {
            return kChatIdIndexBase + static_cast<int>(id % static_cast<uint64_t>(kChatIdIndexBase - 1));
        }

        const HudState::RawChatMessage* ChatMessage(const std::vector<HudState::RawChatMessage>& rows,
                                                    int index) {
            if (index < kChatIdIndexBase) {
                const auto position = static_cast<size_t>(index);
                return position < rows.size() ? &rows[position] : nullptr;
            }
            if (rows.empty())
                return nullptr;
            // ChatLog stores newest first. Check the predicted slot before falling
            // back to a search for deleted messages, restored history or wrapped IDs.
            const int newest = ChatIdIndex(rows.front().id);
            if (newest == index)
                return &rows.front();
            const auto offset = static_cast<size_t>(newest - index);
            if (offset < rows.size() && ChatIdIndex(rows[offset].id) == index)
                return &rows[offset];
            for (const auto& row : rows)
                if (ChatIdIndex(row.id) == index)
                    return &row;
            return nullptr;
        }
    }

    int HudData::CollectionSize(const std::string& collection) const {
        if (collection == "chat_text_grid"sv)
            return static_cast<int>(s.rawChat.size());
        if (collection == "boss_bars"sv)
            return static_cast<int>(s.bossBars.size());
        if (collection == "scoreboard_players"sv || collection == "scoreboard_scores"sv)
            return static_cast<int>(s.sidebar.size());
        return collection == "hotbar_items"sv ? 9 : 0;
    }

    bool HudData::CollectionValue(const std::string& collection, int index, const std::string& binding,
                                  json::Value& out) const {
        const auto set = [&](json::Value v) {
            out = std::move(v);
            return true;
        };
        if (collection == "chat_text_grid"sv) {
            reads.chat = true;
            const auto* found = ChatMessage(s.rawChat, index);
            if (!found)
                return false;
            const auto& message = *found;
            if (binding == "#chat_text"sv || binding == "#text"sv)
                return set(json::Value(message.text));
            if (binding == "#chat_visible"sv)
                return set(B(s.visible));
            if (binding == "#chat_alpha"sv)
                return set(N(1.0));
            return false;
        }
        if (collection == "boss_bars"sv) {
            if (binding == "#bar_visible"sv)
                return set(B(s.visible && index >= 0 && static_cast<size_t>(index) < s.bossBars.size()));
            if (index < 0 || static_cast<size_t>(index) >= s.bossBars.size())
                return false;
            const auto& bar = s.bossBars[static_cast<size_t>(index)];
            if (binding == "#bossName"sv) {
                reads.bossNames = true;
                return set(json::Value(bar.title));
            }
            if (binding == "#progress_percentage"sv) {
                reads.bossProgress = true;
                return set(N(std::clamp(bar.progress, 0.0f, 1.0f)));
            }
            return false;
        }
        if (collection == "scoreboard_players"sv || collection == "scoreboard_scores"sv) {
            if (index < 0 || static_cast<size_t>(index) >= s.sidebar.size())
                return false;
            const HudSidebarRow& row = s.sidebar[static_cast<size_t>(index)];
            if (binding == "#player_name_sidebar"sv || binding == "#player_name"sv) {
                reads.playerNames = true;
                return set(json::Value(row.name));
            }
            if (binding == "#player_score_sidebar"sv || binding == "#player_score"sv) {
                reads.scores = true;
                return set(json::Value(std::to_string(row.score)));
            }
            return false;
        }
        if (collection != "hotbar_items"sv || index < 0 || index >= 9)
            return false;
        const HudItem& item = s.hotbar[index];
        if (binding == "#slot_selected"sv)
            return set(B(index == s.selectedSlot));
        if (binding == "#hotbar_visible"sv)
            return set(B(s.visible && s.Shows(HudElement::Hotbar)));
        if (binding == "#item_id_aux"sv)
            return set(N(item.Empty() ? 0 : 1));
        if (binding == "#show_item"sv)
            return set(B(!item.Empty()));
        if (binding == "#inventory_stack_count"sv)
            return set(
                json::Value(!item.Empty() && item.count > 1 ? std::to_string(item.count) : std::string()));
        if (binding == "#stack_count_visible"sv)
            return set(B(!item.Empty() && item.count > 1));
        if (binding == "#item_durability_visible"sv)
            return set(B(!item.Empty() && item.maxDamage > 0 && item.aux > 0));
        if (binding == "#item_durability_total_amount"sv)
            return set(N(item.maxDamage));
        if (binding == "#item_durability_current_amount"sv)
            return set(N(std::max(0, item.maxDamage - item.aux)));
        if (binding == "#item_storage_visible"sv)
            return set(B(false));
        if (binding == "#item_storage_total_amount"sv || binding == "#item_storage_current_amount"sv)
            return set(N(0));
        if (binding == "#inactive_item"sv)
            return set(B(false));
        if (binding == "#item_renderer_data"sv)
            return set(N(item.Empty() ? 0 : 1));
        return false;
    }

    std::vector<FactoryItem> HudData::Factory(const std::string& name) const {
        std::vector<FactoryItem> items;
        if (name == "chat_item_factory") {
            reads.chat = true;
            if (!s.visible)
                return items;
            items.reserve(s.rawChat.size());
            for (const auto& message : std::views::reverse(s.rawChat)) {
                FactoryItem item{"chat_item", {}, "chat_text_grid", ChatIdIndex(message.id), {}, 0};
                item.identity = "message:" + std::to_string(message.id);
                item.age = message.age;
                item.vars.emplace("$chat_text", json::Value::MakeLiteralString(message.text));
                items.push_back(std::move(item));
            }
        } else if (name == "player_list_factory" || name == "player_score_factory") {
            const bool players = name == "player_list_factory";
            items.reserve(s.sidebar.size());
            for (size_t i = 0; i < s.sidebar.size(); i++)
                items.push_back({players ? "scoreboard_sidebar_player" : "scoreboard_sidebar_score",
                                 {},
                                 players ? "scoreboard_players" : "scoreboard_scores",
                                 static_cast<int>(i),
                                 {},
                                 0});
        } else if (name == "item_text_factory") {
            if (s.visible && !s.itemName.empty() && s.itemNameAlpha > 0.0f && s.Shows(HudElement::ItemText))
                items.push_back({"item_text", {{"$show_text_background", B(false)}}, {}, -1, {}, 0});
            if (s.visible && s.jukeboxVisible && s.Shows(HudElement::ItemText)) {
                FactoryItem f{"jukebox_text", {}, {}, -1, {}, 0};
                f.identity = "jukebox:" + std::to_string(s.jukeboxSerial);
                f.age = s.jukeboxAge;
                items.push_back(std::move(f));
            }
        } else if (name == "hud_actionbar_text_factory") {
            if (s.visible && !s.actionBar.empty() && s.actionBarAlpha > 0.0f) {
                FactoryItem f{"hud_actionbar_text", {}, {}, -1, {}, 0};
                // What a server writes is text, never an expression of the pack.
                f.vars["$actionbar_text"] = json::Value::MakeLiteralString(s.actionBar);
                f.vars["$actionbar_text_background_alpha"] = json::Value(s.pluginActionBar ? 0.6 : 0.0);
                f.collection = "hud_actionbar_instance";
                f.identity = "actionbar:" + std::to_string(s.actionBarSerial);
                f.age = s.actionBarAge;
                items.push_back(std::move(f));
            }
        } else if (name == "hud_tip_text_factory") {
            if (s.visible && s.tipVisible && !s.tipText.empty()) {
                FactoryItem f{"hud_tip_text", {}, {}, -1, {}, 0};
                // The fade of the background starts at a variable of the control, which the animation does not see.
                if (tipBackground)
                    f.vars[std::string(kTipBackground)] = N(*tipBackground);
                f.identity = "tip:" + std::to_string(s.tipSerial);
                f.age = s.tipAge;
                items.push_back(std::move(f));
            }
        } else if (name == "hud_title_text_factory" || name == "hud_transition_image_factory") {
            if (s.visible && !s.title.empty()) {
                FactoryItem f{name == "hud_title_text_factory" ? "hud_title_text" : "transition_image",
                              {},
                              {},
                              -1,
                              {},
                              0};
                // Native HUD factory variables are runtime data, not pack globals.
                f.vars["$title_text"] = json::Value::MakeLiteralString(s.title);
                f.vars["$subtitle_text"] = json::Value::MakeLiteralString(s.subtitle);
                f.vars["$title_fade_in_time"] = N(s.titleFadeIn / 20.0);
                f.vars["$title_stay_time"] = N(s.titleStay / 20.0);
                f.vars["$title_fade_out_time"] = N(s.titleFadeOut / 20.0);
                // This factory variable controls the backplate; #title_alpha is the text fade.
                f.vars["$title_alpha"] = N(kHudTextBackgroundOpacity);
                f.vars["$show_text_background"] = B(false);
                f.vars["$title_shadow"] = B(true);
                f.collection = "hud_title_instance";
                f.identity = "title:" + std::to_string(s.titleSerial);
                f.age = s.titleAge;
                items.push_back(std::move(f));
            }
        }
        return items;
    }

    std::optional<double> TipBackground(UiLibrary& library) {
        const auto* tip = library.Find("hud", "hud_tip_text");
        const auto* control = !tip ? nullptr : tip->resolvedJson ? tip->resolvedJson : tip->json;
        if (!control)
            return std::nullopt;
        const std::string name(HudData::kTipBackground);
        for (const auto& key : {name, name + "|default"})
            if (const auto* value = control->Find(key); value && value->IsNumber())
                return value->NumberOr();
        return std::nullopt;
    }

    std::string_view HudPartName(HudPart part) {
        constexpr std::string_view kNames[] = {"player", "hotbar", "item name", "action bar", "tip",
                                               "title",  "fades",  "boss bars", "lists",      "animation"};
        return kNames[static_cast<size_t>(part)];
    }

    HudSignatures ComputeHudSignatures(const HudState& s, const HudBindingReads* reads) {
        constexpr uint64_t seed = 1469598103934665603ull;
        const auto combine = [](uint64_t hash, uint64_t value) {
            return (hash ^ value) * 1099511628211ull;
        };
        uint64_t h = seed;
        HudSignatures result;
        const auto mark = [&](HudPart part) {
            result.parts[static_cast<size_t>(part)] = h;
        };
        const auto mix = [&](uint64_t v) {
            h = combine(h, v);
        };
        const auto mixf = [&](float v) {
            mix(static_cast<uint64_t>(static_cast<int64_t>(std::lround(v * 256.0f))));
        };
        const auto mixq = [&](float v) {
            mix(static_cast<uint64_t>(static_cast<int64_t>(std::lround(v * 24.0f))));
        };
        const auto mixs = [&](const std::string& t) {
            // The fingerprint is frame-local. Read unaligned words safely, including
            // on ARM, instead of chaining a multiply for every byte of chat or player lists.
            mix(t.size());
            size_t pos = 0;
            while (t.size() - pos >= sizeof(uint64_t)) {
                uint64_t word;
                std::memcpy(&word, t.data() + pos, sizeof(word));
                mix(word);
                h ^= h >> 32;
                pos += sizeof(word);
            }
            if (pos < t.size()) {
                uint64_t tail = 0;
                std::memcpy(&tail, t.data() + pos, t.size() - pos);
                mix(tail);
            }
        };
        // A collection size change can introduce new controls and new bindings.
        mix(i18n::Lang::Get().Version());
        mix(s.paperDoll);
        mix(s.bossBars.size());
        mix(s.sidebarVisible);
        mix(static_cast<uint64_t>(s.style));
        mix(s.sidebar.size());
        mix(s.rawChat.size());
        mix(s.visible);
        mix(s.hiddenParts);
        mix(static_cast<uint64_t>(s.mode));
        mix(std::bit_cast<uint32_t>(s.xpProgress));
        mix(s.locatorActive);
        mix(s.betaWorld);
        mix(s.armor > 0);
        mix(!s.effects.empty());
        mix(static_cast<uint64_t>(s.xpLevel));
        mix(static_cast<uint64_t>(s.selectedSlot));
        mark(HudPart::Player);
        // Hotbar bindings expose occupancy, count and durability. The native
        // item renderer selects the actual icon, including ticking dials.
        const auto mixStack = [&](const HudItem& it) {
            mix(it.Empty());
            mix(static_cast<uint64_t>(it.count));
            mix(static_cast<uint64_t>(it.aux));
            mix(static_cast<uint64_t>(it.maxDamage));
        };
        for (const auto& item : s.hotbar)
            mixStack(item);
        mark(HudPart::Hotbar);
        mixs(s.itemName);
        mixq(s.itemNameAlpha);
        mix(s.itemNameSerial);
        mark(HudPart::ItemName);
        mixs(s.actionBar);
        mixq(s.actionBarAlpha);
        mix(s.actionBarSerial);
        mark(HudPart::ActionBar);
        mixs(s.tipText);
        mix(s.tipVisible);
        mix(s.tipSerial);
        mixs(s.jukeboxText);
        mix(s.jukeboxVisible);
        mix(s.jukeboxSerial);
        mark(HudPart::Tip);
        mixs(s.title);
        mixs(s.subtitle);
        mix(s.titleSerial);
        mix(s.titleFadeIn);
        mix(s.titleStay);
        mix(s.titleFadeOut);
        mixq(s.titleAlpha);
        mark(HudPart::Title);

        // Isolated fades keep their usual redraw cadence. If something else
        // triggers a redraw, bindings must see the exact sampled values.
        auto scene = h;
        mix(std::bit_cast<uint32_t>(s.itemNameAlpha));
        mix(std::bit_cast<uint32_t>(s.actionBarAlpha));
        mix(std::bit_cast<uint32_t>(s.titleAlpha));
        mark(HudPart::Fades);
        if (!reads || reads->bossProgress)
            for (const auto& bar : s.bossBars)
                mix(std::bit_cast<uint32_t>(bar.progress));
        mark(HudPart::BossBars);
        auto layout = h;

        // Hash each column once. The full scene always follows the server data
        // (including the native Java sidebar), but only a binding needs layout.
        const auto column = [&](bool bound, const auto& append) {
            h = seed;
            append();
            scene = combine(scene, h);
            if (bound)
                layout = combine(layout, h);
        };
        column(!reads || reads->helper, [&] {
            mix(s.aimsAtEntity);
        });
        column(!reads || reads->bossNames, [&] {
            for (const auto& bar : s.bossBars)
                mixs(bar.title);
        });
        column(!reads || reads->sidebarTitle, [&] {
            mixs(s.sidebarTitle);
        });
        column(!reads || reads->playerNames, [&] {
            for (const auto& row : s.sidebar)
                mixs(row.name);
        });
        column(!reads || reads->scores, [&] {
            for (const auto& row : s.sidebar)
                mix(static_cast<uint64_t>(static_cast<int64_t>(row.score)));
        });
        column(!reads || reads->chat, [&] {
            for (const auto& message : s.rawChat) {
                mix(message.id);
                mixs(message.text);
            }
        });
        result.layout = layout;
        h = layout;
        mark(HudPart::Lists);
        h = scene;
        for (const auto& bar : s.bossBars) {
            mixf(bar.progress);
            mix(static_cast<uint64_t>(bar.color));
            mix(static_cast<uint64_t>(bar.overlay));
        }
        // Native renderers read these directly when emitting the scene.
        const auto mixIcon = [&](const HudItem& it) {
            mixs(it.name);
            mix(static_cast<uint64_t>(DialFrame(it.name) + 1));
            mix(it.blockRuntimeId);
            mix(it.enchanted);
            mix(it.hasColor);
            mix(static_cast<uint64_t>(static_cast<uint32_t>(it.color)));
            mixs(it.customName);
            mixs(it.headTexture);
            mixs(it.trim.material);
        };
        for (const auto& item : s.hotbar)
            mixIcon(item);
        mix(s.hardcore);
        mix(s.fpsCounter);
        for (const auto& line : s.hardwareLines)
            mixs(line);
        mix(s.hudOpacity);
        mix(s.hudTextBackground);
        mix(s.hudContrast);
        mix(s.profileImages);
        mix(s.actionBarBackground || s.pluginActionBar);
        for (const HudEffect& e : s.effects) {
            mix(static_cast<uint64_t>(e.id));
            mix(static_cast<uint64_t>(e.amplifier));
            mix(e.ambient);
        }
        for (const LocatorMarker& m : s.locator) {
            const LocatorDot dot = LocatorDotOf(m);
            mix(static_cast<uint64_t>(static_cast<int64_t>(dot.offset)));
            mix(static_cast<uint64_t>(dot.icon));
            mix(static_cast<uint64_t>(m.pitch + 2));
            mix(m.color);
        }
        mix(static_cast<uint64_t>(s.armor));
        mixf(s.hotbarScale);
        mixf(s.selectionOffset);
        mix(s.selectionBelowItems);
        mixf(s.itemSlideY);
        mixf(s.actionSlideY);
        mix(s.hotbarSelection.enabled);
        if (s.hotbarSelection.enabled) {
            mixf(s.hotbarSelection.slotPos);
            mixf(s.hotbarSelection.dx);
            mixf(s.hotbarSelection.dy);
            mixf(s.hotbarSelection.scale);
            mixf(s.hotbarSelection.alpha);
        }
        mix(static_cast<uint64_t>(s.javaHotbarAttack + 1));
        mix(s.offhandRight);
        for (float cooldown : s.hotbarCooldown)
            mixf(cooldown);
        mixStack(s.offhand);
        mixIcon(s.offhand);
        mix(s.slotOverlays.size());
        for (const auto& overlay : s.slotOverlays) {
            mix(static_cast<uint64_t>(overlay.slot));
            mixs(overlay.text);
            mix(overlay.textColor);
            mix(static_cast<uint64_t>(overlay.corner));
            mix(overlay.background);
            mix(static_cast<uint64_t>(std::lround(overlay.bar * 10000.0f)));
            mix(overlay.barColor);
        }
        for (const HudState::SubtitleLine& l : s.subtitles) {
            mixs(l.text);
            mix(static_cast<uint64_t>(l.direction + 2));
            mixq(l.brightness);
        }
        mix(HeartsBlink(s));
        mix(static_cast<uint64_t>(LiftedHeart(s) + 1));
        mix(HeartsShake(s) || HungerShakes(s) ? s.tick + 1 : 0);
        mix(static_cast<uint64_t>(static_cast<int64_t>(std::ceil(s.health))));
        mix(static_cast<uint64_t>(static_cast<int64_t>(std::ceil(s.displayHealth))));
        mix(std::bit_cast<uint32_t>(s.absorption));
        mix(std::bit_cast<uint32_t>(s.maxHealth));
        mix((s.poison ? 1u : 0u) | (s.wither ? 2u : 0u) | (s.freezing ? 4u : 0u) |
            (s.hungerEffect ? 8u : 0u) | (s.inWater ? 16u : 0u) | (s.regeneration ? 32u : 0u));
        mix(static_cast<uint64_t>(s.food));
        mix(s.showHunger);
        const BubbleRow bubbles = BubblesOf(s);
        mix(static_cast<uint64_t>(bubbles.full));
        mix(static_cast<uint64_t>(bubbles.popping));
        mixf(s.guiW);
        mixf(s.guiH);
        mix(s.chatOpen);
        mix(s.tabOpen);
        if (s.tabOpen) {
            mixs(s.tabHeader);
            mixs(s.tabFooter);
            for (const auto& t : s.tabEntries) {
                mixs(t.name);
                mixs(t.headKey);
                mixs(t.badgeKey);
                mix(static_cast<uint64_t>(t.latency));
                mix(t.spectator);
            }
        }
        mix(s.debug);
        if (s.debug) {
            for (const std::string& l : s.debugLeft)
                mixs(l);
            for (const std::string& l : s.debugRight)
                mixs(l);
        }
        mixf(s.chatScale);
        mix(static_cast<uint64_t>(s.chatWrapWidth) | (static_cast<uint64_t>(s.chatLineHeight) << 20) |
            (static_cast<uint64_t>(s.chatPageLines) << 40));
        mixq(s.chatTextAlpha);
        mixq(s.chatBackgroundAlpha);
        mix(s.chatAtTop);
        mix(s.chatBelowDoll);
        mix(s.chatScrolled);
        mixf(s.chatScrollPart);
        mix(s.chatInMotion);
        if (s.chatInMotion && !s.chatLines.empty())
            for (const int value : s.chatMotion.values)
                mix(static_cast<uint64_t>(value));
        for (const auto& l : s.chatLines) {
            mixs(l.text);
            mixq(l.alpha);
            mixf(l.arrived);
            if (s.chatInMotion) {
                mix(l.message);
                mixf(l.pose.x);
                mixf(l.pose.y);
                mixf(l.pose.scale);
                mixq(l.pose.alpha);
                mixq(l.pose.reveal);
            }
            mixf(l.textOffset);
            if (l.view != ChatLineView{}) {
                mixf(l.view.dx);
                mixf(l.view.dy);
                mixf(l.view.scale);
                mixf(l.view.alpha);
                mix(static_cast<uint64_t>(l.view.background) |
                    (static_cast<uint64_t>(l.view.customBackground) << 32));
            }
            for (const auto& paint : l.paints)
                mix((static_cast<uint64_t>(paint.begin) << 48) ^ (static_cast<uint64_t>(paint.end) << 32) ^
                    paint.argb);
            mixs(l.headKey);
            if (!l.image.texture.empty()) {
                mixs(l.image.texture);
                mixf(l.image.x);
                mixf(l.image.y);
                mixf(l.image.width);
                mixf(l.image.height);
                mixf(l.image.alpha);
            }
            mix(static_cast<uint64_t>(l.row));
            mix(l.clicks.size());
            for (const auto& click : l.clicks) {
                mixf(click.x);
                mixf(click.w);
                mixs(click.command);
            }
        }
        if (s.chatOpen) {
            mixf(s.chatKeyboardLift);
            mixs(s.chatTooltip);
            if (!s.chatTooltip.empty()) {
                mix(s.chatTooltipX);
                mix(s.chatTooltipY);
            }
            mixs(s.chatInput);
            mixs(s.chatColors);
            mix(static_cast<uint64_t>(s.chatCaret));
            mix(static_cast<uint64_t>(s.chatSelStart) | (static_cast<uint64_t>(s.chatSelEnd) << 32));
            mix(s.chatCaretVisible);
            mix(s.chatCloseButton);
            for (const std::string& g : s.chatSuggestions)
                mixs(g);
            mix(static_cast<uint64_t>(s.chatSuggestSelected + 1));
            mix(static_cast<uint64_t>(s.chatSuggestStart));
            mixs(s.chatHint);
            mixs(s.chatGhost);
            mix(static_cast<uint64_t>(s.chatSuggestMore[0]) |
                (static_cast<uint64_t>(s.chatSuggestMore[1]) << 1));
            mix(static_cast<uint64_t>(s.chatScroll));
            mix(static_cast<uint64_t>(s.chatTotalLines));
        }
        result.scene = h;
        return result;
    }
}
