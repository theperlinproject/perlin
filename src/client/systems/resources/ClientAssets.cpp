#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "client/systems/resources/ClientAssets.hpp"

#include <stb_image.h>
#include <stb_image_write.h>

#include <miniz.h>

#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <vector>
#include "util/Log.hpp"

namespace fs = std::filesystem;

namespace perlin::clientassets {
    namespace {
        constexpr const char* kMarker = ".ready15";
        const std::string kBase = "assets/minecraft/textures/";

        struct Image {
            int w = 0, h = 0;
            std::vector<uint8_t> px;
            bool Valid() const {
                return w > 0 && h > 0;
            }
        };

        Image Blank(int w, int h) {
            Image im;
            im.w = w;
            im.h = h;
            im.px.assign(static_cast<size_t>(w) * h * 4, 0);
            return im;
        }

        Image Crop(const Image& src, int x, int y, int w, int h) {
            Image out = Blank(w, h);
            for (int j = 0; j < h; j++)
                for (int i = 0; i < w; i++) {
                    const int sx = x + i, sy = y + j;
                    if (sx < 0 || sy < 0 || sx >= src.w || sy >= src.h)
                        continue;
                    std::memcpy(&out.px[(static_cast<size_t>(j) * w + i) * 4],
                                &src.px[(static_cast<size_t>(sy) * src.w + sx) * 4], 4);
                }
            return out;
        }

        void Paste(Image& dst, const Image& src, int x, int y) {
            for (int j = 0; j < src.h; j++)
                for (int i = 0; i < src.w; i++) {
                    const int dx = x + i, dy = y + j;
                    if (dx < 0 || dy < 0 || dx >= dst.w || dy >= dst.h)
                        continue;
                    std::memcpy(&dst.px[(static_cast<size_t>(dy) * dst.w + dx) * 4],
                                &src.px[(static_cast<size_t>(j) * src.w + i) * 4], 4);
                }
        }

        struct Jar {
            mz_zip_archive zip{};
            bool open = false;
            std::map<std::string, mz_uint> index;

            explicit Jar(const fs::path& path) {
                open = mz_zip_reader_init_file(&zip, path.string().c_str(), 0) != 0;
                if (!open)
                    return;
                const mz_uint count = mz_zip_reader_get_num_files(&zip);
                for (mz_uint i = 0; i < count; i++) {
                    char name[512];
                    if (mz_zip_reader_get_filename(&zip, i, name, sizeof(name)))
                        index[name] = i;
                }
            }
            ~Jar() {
                if (open)
                    mz_zip_reader_end(&zip);
            }

            bool Raw(const std::string& name, std::string& out) {
                const auto it = index.find(name);
                if (it == index.end())
                    return false;
                size_t size = 0;
                void* bytes = mz_zip_reader_extract_to_heap(&zip, it->second, &size, 0);
                if (!bytes)
                    return false;
                out.assign(static_cast<const char*>(bytes), size);
                mz_free(bytes);
                return true;
            }

            Image Load(const std::string& name) {
                Image im;
                const auto it = index.find(name);
                if (it == index.end())
                    return im;
                size_t size = 0;
                void* bytes = mz_zip_reader_extract_to_heap(&zip, it->second, &size, 0);
                if (!bytes)
                    return im;
                int w = 0, h = 0, n = 0;
                unsigned char* data = stbi_load_from_memory(static_cast<const unsigned char*>(bytes),
                                                            static_cast<int>(size), &w, &h, &n, 4);
                mz_free(bytes);
                if (!data)
                    return im;
                im.w = w;
                im.h = h;
                im.px.assign(data, data + static_cast<size_t>(w) * h * 4);
                stbi_image_free(data);
                return im;
            }
        };

        bool Save(const fs::path& dir, const std::string& name, const Image& im) {
            if (!im.Valid())
                return false;
            int len = 0;
            unsigned char* png = stbi_write_png_to_mem(im.px.data(), im.w * 4, im.w, im.h, 4, &len);
            if (!png)
                return false;
            std::ofstream out(dir / name, std::ios::binary);
            out.write(reinterpret_cast<const char*>(png), len);
            STBIW_FREE(png);
            return out.good();
        }
    }

    std::string Directory(const std::string& dataDir) {
        return (fs::path(dataDir) / "assets").string();
    }

    bool Ready(const std::string& dataDir) {
        std::error_code ec;
        const fs::path dir = Directory(dataDir);
        if (!fs::exists(dir / kMarker, ec) || !fs::is_regular_file(dir / "weather_rain.png", ec) ||
            !fs::is_regular_file(dir / "weather_snow.png", ec))
            return false;
        const fs::path itemTextures = dir / "java" / "textures" / "item";
        for (const char* spear : {"wooden", "stone", "copper", "iron", "golden", "diamond", "netherite"})
            if (!fs::is_regular_file(itemTextures / (std::string(spear) + "_spear_in_hand.png"), ec))
                return false;
        return true;
    }

    bool BuildFromJar(const fs::path& jarPath, const std::string& dataDir) {
        Jar jar(jarPath);
        if (!jar.open)
            return false;
        const fs::path dir = Directory(dataDir);
        std::error_code ec;
        fs::create_directories(dir, ec);
        const fs::path itemTextures = dir / "java" / "textures" / "item";
        fs::create_directories(itemTextures, ec);
        int saved = 0, missing = 0;
        const auto emit = [&](const std::string& name, const Image& im) {
            if (Save(dir, name, im)) {
                saved++;
                return true;
            }
            missing++;
            Log("assets", "missing source for {}", name);
            return false;
        };
        const auto gui = [&](const std::string& rel) {
            return jar.Load(kBase + "gui/" + rel);
        };
        for (const char* spear : {"wooden", "stone", "copper", "iron", "golden", "diamond", "netherite"}) {
            const std::string texture =
                "assets/minecraft/textures/item/" + std::string(spear) + "_spear_in_hand.png";
            std::string bytes;
            if (!jar.Raw(texture, bytes)) {
                missing++;
                Log("assets", "missing source for {}", texture);
                continue;
            }
            std::ofstream out(itemTextures / (std::string(spear) + "_spear_in_hand.png"), std::ios::binary);
            out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            if (out.good())
                saved++;
            else
                missing++;
        }
        // Extract the complete Java precipitation tiles, with original RGBA and
        // dimensions. Bedrock's short weather atlas regions are not these tiles.
        const bool rainSaved = emit("weather_rain.png", jar.Load(kBase + "environment/rain.png"));
        const bool snowSaved = emit("weather_snow.png", jar.Load(kBase + "environment/snow.png"));

        emit("ui_inventory.png", Crop(gui("container/inventory.png"), 0, 0, 176, 166));
        const std::pair<const char*, const char*> creative[] = {{"tab_items", "ui_creative_items"},
                                                                {"tab_item_search", "ui_creative_search"},
                                                                {"tab_inventory", "ui_creative_survival"}};
        for (const auto& [src, dst] : creative)
            emit(std::string(dst) + ".png",
                 Crop(gui(std::string("container/creative_inventory/") + src + ".png"), 0, 0, 195, 136));

        {
            Image tabs = Blank(26 * 7, 32 * 4);
            const char* names[] = {"tab_top_unselected", "tab_top_selected", "tab_bottom_unselected",
                                   "tab_bottom_selected"};
            for (int row = 0; row < 4; row++)
                for (int col = 0; col < 7; col++)
                    Paste(tabs,
                          gui(std::string("sprites/container/creative_inventory/") + names[row] + "_" +
                              std::to_string(col + 1) + ".png"),
                          26 * col, 32 * row);
            emit("ui_creative_tabs.png", tabs);
        }
        {
            Image misc = Blank(24, 15);
            Paste(misc, gui("sprites/container/creative_inventory/scroller.png"), 0, 0);
            Paste(misc, gui("sprites/container/creative_inventory/scroller_disabled.png"), 12, 0);
            emit("ui_creative_misc.png", misc);
        }
        {
            Image icons = Blank(16 * 5, 16);
            const char* names[] = {"helmet", "chestplate", "leggings", "boots", "shield"};
            for (int i = 0; i < 5; i++)
                Paste(icons, gui(std::string("sprites/container/slot/") + names[i] + ".png"), 16 * i, 0);
            emit("ui_slot_icons.png", icons);
        }
        {
            static const char* const kJarDye[16] = {
                "white",      "orange", "magenta", "light_blue", "yellow", "lime",  "pink", "gray",
                "light_gray", "cyan",   "purple",  "blue",       "brown",  "green", "red",  "black"};
            static const char* const kOutDye[16] = {
                "white",  "orange", "magenta", "light_blue", "yellow", "lime",  "pink", "gray",
                "silver", "cyan",   "purple",  "blue",       "brown",  "green", "red",  "black"};
            const Image down = jar.Load(kBase + "block/bed_down.png");
            const Image headNorth = jar.Load(kBase + "block/bed_head_north.png");
            for (int c = 0; c < 16; c++) {
                const std::string base = kBase + "block/" + kJarDye[c] + "_bed_";
                Image sheet = Blank(64, 48);
                const char* foot[4] = {"foot_up", "foot_south", "foot_east", "foot_west"};
                for (int i = 0; i < 4; i++)
                    Paste(sheet, jar.Load(base + foot[i] + ".png"), 16 * i, 0);
                Paste(sheet, jar.Load(base + "head_up.png"), 0, 16);
                Paste(sheet, headNorth, 16, 16);
                Paste(sheet, jar.Load(base + "head_east.png"), 32, 16);
                Paste(sheet, jar.Load(base + "head_west.png"), 48, 16);
                Paste(sheet, down, 0, 32);
                emit(std::string("bed_") + kOutDye[c] + ".png", sheet);
            }
        }
        emit("ui_horse.png", Crop(gui("container/horse.png"), 0, 0, 176, 166));
        emit("ui_chest.png", Crop(gui("container/generic_54.png"), 0, 0, 176, 222));
        emit("ui_horse_slot.png", Crop(gui("container/horse.png"), 7, 83, 18, 18));
        emit("ui_horse_chest.png", gui("sprites/container/horse/chest_slots.png"));
        {
            Image icons = Blank(32, 16);
            Paste(icons, gui("sprites/container/slot/saddle.png"), 0, 0);
            Paste(icons, gui("sprites/container/slot/horse_armor.png"), 16, 0);
            emit("ui_horse_icons.png", icons);
        }
        emit("ui_crafting_table.png", Crop(gui("container/crafting_table.png"), 0, 0, 176, 166));
        // Java 1.8.9 container screens.
        emit("ui_hopper.png", Crop(gui("container/hopper.png"), 0, 0, 176, 133));
        emit("ui_dispenser.png", Crop(gui("container/dispenser.png"), 0, 0, 176, 166));
        emit("ui_brewing.png", Crop(gui("container/brewing_stand.png"), 0, 0, 176, 166));
        emit("ui_brew_progress.png", gui("sprites/container/brewing_stand/brew_progress.png"));
        emit("ui_enchanting.png", Crop(gui("container/enchanting_table.png"), 0, 0, 176, 166));
        emit("ui_anvil.png", Crop(gui("container/anvil.png"), 0, 0, 176, 166));
        emit("ui_beacon.png", Crop(gui("container/beacon.png"), 0, 0, 230, 219));
        emit("ui_villager189.png", Crop(gui("container/villager.png"), 100, 0, 176, 166));
        emit("ui_villager_x.png", gui("sprites/container/villager/out_of_stock.png"));
        {
            Image slots = Blank(108, 57);
            Paste(slots, gui("sprites/container/enchanting_table/enchantment_slot.png"), 0, 0);
            Paste(slots, gui("sprites/container/enchanting_table/enchantment_slot_disabled.png"), 0, 19);
            Paste(slots, gui("sprites/container/enchanting_table/enchantment_slot_highlighted.png"), 0, 38);
            emit("ui_ench_slots.png", slots);
            Image levels = Blank(96, 16);
            for (int k = 0; k < 3; k++) {
                Paste(levels,
                      gui("sprites/container/enchanting_table/level_" + std::to_string(k + 1) + ".png"),
                      16 * k, 0);
                Paste(levels,
                      gui("sprites/container/enchanting_table/level_" + std::to_string(k + 1) +
                          "_disabled.png"),
                      48 + 16 * k, 0);
            }
            emit("ui_ench_levels.png", levels);
        }
        {
            Image field = Blank(110, 32);
            Paste(field, gui("sprites/container/anvil/text_field.png"), 0, 0);
            Paste(field, gui("sprites/container/anvil/text_field_disabled.png"), 0, 16);
            emit("ui_anvil_field.png", field);
            emit("ui_anvil_error.png", gui("sprites/container/anvil/error.png"));
        }
        {
            Image buttons = Blank(88, 22);
            const char* names[] = {"button", "button_disabled", "button_highlighted", "button_selected"};
            for (int k = 0; k < 4; k++)
                Paste(buttons, gui(std::string("sprites/container/beacon/") + names[k] + ".png"), 22 * k, 0);
            emit("ui_beacon_buttons.png", buttons);
            Image marks = Blank(36, 18);
            Paste(marks, gui("sprites/container/beacon/confirm.png"), 0, 0);
            Paste(marks, gui("sprites/container/beacon/cancel.png"), 18, 0);
            emit("ui_beacon_marks.png", marks);
        }
        emit("ui_furnace.png", Crop(gui("container/furnace.png"), 0, 0, 176, 166));
        emit("ui_blast_furnace.png", Crop(gui("container/blast_furnace.png"), 0, 0, 176, 166));
        emit("ui_smoker.png", Crop(gui("container/smoker.png"), 0, 0, 176, 166));
        {
            Image progress = Blank(24, 30);
            Paste(progress, gui("sprites/container/furnace/lit_progress.png"), 0, 0);
            Paste(progress, gui("sprites/container/furnace/burn_progress.png"), 0, 14);
            emit("ui_furnace_progress.png", progress);
        }
        const Image bookSheet = gui("book.png");
        if (bookSheet.Valid()) {
            emit("ui_book.png", Crop(bookSheet, 0, 0, 192, 192));
            for (const bool forward : {false, true}) {
                const std::string direction = forward ? "forward" : "backward";
                const std::string name = forward ? "ui_book_next" : "ui_book_prev";
                for (const bool hover : {false, true}) {
                    Image arrow =
                        gui("sprites/widget/page_" + direction + (hover ? "_highlighted.png" : ".png"));
                    if (!arrow.Valid())
                        arrow = Crop(bookSheet, hover ? 23 : 0, forward ? 192 : 205, 23, 13);
                    emit(name + (hover ? "_hi.png" : ".png"), arrow);
                }
            }
        }
        emit("ui_recipe_book.png", Crop(gui("recipe_book.png"), 1, 1, 147, 166));
        {
            Image btn = Blank(20, 36);
            Paste(btn, gui("sprites/recipe_book/button.png"), 0, 0);
            Paste(btn, gui("sprites/recipe_book/button_highlighted.png"), 0, 18);
            emit("ui_recipe_button.png", btn);
        }
        {
            Image tabs = Blank(70, 27);
            Paste(tabs, gui("sprites/recipe_book/tab.png"), 0, 0);
            Paste(tabs, gui("sprites/recipe_book/tab_selected.png"), 35, 0);
            emit("ui_recipe_tabs.png", tabs);
        }
        {
            Image slots = Blank(50, 25);
            Paste(slots, gui("sprites/recipe_book/slot_craftable.png"), 0, 0);
            Paste(slots, gui("sprites/recipe_book/slot_uncraftable.png"), 25, 0);
            emit("ui_recipe_slots.png", slots);
        }
        for (const char* name : {"effect_background", "effect_background_ambient"})
            emit(std::string("ui_inv_") + name + ".png",
                 gui(std::string("sprites/container/inventory/") + name + ".png"));
        {
            Image pages = Blank(48, 17);
            const char* names[] = {"page_backward", "page_backward_highlighted", "page_forward",
                                   "page_forward_highlighted"};
            for (int i = 0; i < 4; i++)
                Paste(pages, gui(std::string("sprites/recipe_book/") + names[i] + ".png"), 12 * i, 0);
            emit("ui_recipe_pages.png", pages);
        }
        {
            Image hud = Blank(48, 24);
            Paste(hud, gui("sprites/hud/effect_background.png"), 0, 0);
            Paste(hud, gui("sprites/hud/effect_background_ambient.png"), 24, 0);
            emit("ui_hud_effect.png", hud);
        }
        // Attack indicator (icons.png 36,94 / 52,94 / 68,94 in 1.9-1.20.1; the same
        // pixels became separate sprites later). Without these the cooldown was drawn
        // from a placeholder mask instead of the real texture.
        emit("crosshair.png", gui("sprites/hud/crosshair.png"));
        emit("attack_track.png", gui("sprites/hud/crosshair_attack_indicator_background.png"));
        emit("attack_fill.png", gui("sprites/hud/crosshair_attack_indicator_progress.png"));
        emit("attack_ready.png", gui("sprites/hud/crosshair_attack_indicator_full.png"));
        emit("attack_hotbar_track.png", gui("sprites/hud/hotbar_attack_indicator_background.png"));
        emit("attack_hotbar_fill.png", gui("sprites/hud/hotbar_attack_indicator_progress.png"));
        const std::string effects = kBase + "mob_effect/";
        for (const auto& [name, index] : jar.index) {
            (void)index;
            if (name.starts_with(effects) && name.size() > 4 &&
                name.compare(name.size() - 4, 4, ".png") == 0 &&
                name.find('/', effects.size()) == std::string::npos)
                emit("effect_" + name.substr(effects.size()), jar.Load(name));
        }
        emit("spyglass_model.png", jar.Load(kBase + "item/spyglass_model.png"));
        emit("spyglass_scope.png", jar.Load(kBase + "misc/spyglass_scope.png"));

        {
            const std::pair<const char*, const char*> sprites[] = {
                {"ui_menu_btn.png", "sprites/widget/button.png"},
                {"ui_menu_btn_hi.png", "sprites/widget/button_highlighted.png"},
                {"ui_menu_btn_off.png", "sprites/widget/button_disabled.png"},
                {"ui_menu_field.png", "sprites/widget/text_field.png"},
                {"ui_menu_field_hi.png", "sprites/widget/text_field_highlighted.png"},
                {"ui_menu_logo.png", "title/minecraft.png"},
                {"ui_menu_edition.png", "title/edition.png"},
                {"ui_menu_bg.png", "menu_background.png"},
                {"ui_menu_list_bg.png", "menu_list_background.png"},
                {"ui_menu_header.png", "header_separator.png"},
                {"ui_menu_footer.png", "footer_separator.png"},
                {"ui_menu_join.png", "sprites/server_list/join.png"},
                {"ui_menu_join_hi.png", "sprites/server_list/join_highlighted.png"},
                {"ui_menu_ping.png", "sprites/server_list/ping_5.png"},
                {"ui_menu_unreachable.png", "sprites/server_list/unreachable.png"},
                {"ui_menu_language.png", "sprites/icon/language.png"},
                {"ui_menu_accessibility.png", "sprites/icon/accessibility.png"},
                {"ui_menu_scroller.png", "sprites/widget/scroller.png"},
                {"ui_menu_tab.png", "sprites/widget/tab.png"},
                {"ui_menu_tab_hi.png", "sprites/widget/tab_highlighted.png"},
                {"ui_menu_tab_sel.png", "sprites/widget/tab_selected.png"},
                {"ui_menu_tab_sel_hi.png", "sprites/widget/tab_selected_highlighted.png"},
            };
            for (const auto& [dst, src] : sprites)
                emit(dst, gui(src));
            // the world list's picture for a world that has no preview yet
            emit("ui_menu_unknown_world.png", jar.Load(kBase + "misc/unknown_server.png"));
        }

        for (const char* text : {"end.txt", "credits.json", "postcredits.txt"}) {
            std::string bytes;
            if (jar.Raw(std::string("assets/minecraft/texts/") + text, bytes))
                std::ofstream(dir / text, std::ios::binary) << bytes;
        }

        Log("assets", "built {} client images ({} missing)", saved, missing);
        if (saved < 30 || !rainSaved || !snowSaved)
            return false;
        std::ofstream(dir / kMarker) << "1";
        return true;
    }
}
