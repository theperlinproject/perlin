#include "network/java/1.20.1/Java1201Play.hpp"
#include "network/java/1.20.1/Java1201.hpp"
#include "network/java/1.20.1/Java1201Traits.hpp"
#include "network/java/JavaInventory.hpp"
#include "network/java/JavaWindows.hpp"

#include <algorithm>
#include <array>
#include <string_view>

namespace perlin::java::v763 {
    namespace {
        struct Cell {
            const Slot* stack;
            std::string name;
            size_t index;
        };

        using Ingredients = std::span<const Cell>;

        struct Dye {
            std::string_view name;
            std::array<int, 3> color;
            int firework;
        };

        // Dye registry order, diffuse RGB and firework color from the local JVM.
        constexpr Dye dyes[] = {
            {"white", {249, 255, 254}, 15790320},      {"orange", {249, 128, 29}, 15435844},
            {"magenta", {199, 78, 189}, 12801229},     {"light_blue", {58, 179, 218}, 6719955},
            {"yellow", {254, 216, 61}, 14602026},      {"lime", {128, 199, 31}, 4312372},
            {"pink", {243, 139, 170}, 14188952},       {"gray", {71, 79, 82}, 4408131},
            {"light_gray", {157, 157, 151}, 11250603}, {"cyan", {22, 156, 156}, 2651799},
            {"purple", {137, 50, 184}, 8073150},       {"blue", {60, 68, 170}, 2437522},
            {"brown", {131, 84, 50}, 5320730},         {"green", {94, 124, 22}, 3887386},
            {"red", {176, 46, 38}, 11743532},          {"black", {29, 29, 33}, 1973019},
        };

        int DyeIndex(std::string_view name, std::string_view suffix) {
            if (!name.ends_with(suffix))
                return -1;

            name.remove_suffix(suffix.size());
            const auto dye = std::ranges::find(dyes, name, &Dye::name);
            return dye == std::end(dyes) ? -1 : int(dye - std::begin(dyes));
        }

        Nbt Number(int value, Nbt::Type type = Nbt::Int) {
            Nbt result;
            result.type = type;
            result.i = value;
            return result;
        }

        int Value(const Nbt& parent, std::string_view key) {
            const auto* entry = parent.Find(key);
            return entry ? int(entry->i) : 0;
        }

        Nbt Compound(const Nbt& parent, std::string_view key) {
            const auto* entry = parent.Find(key);
            return entry && entry->type == Nbt::Compound ? *entry : Nbt::MakeCompound();
        }

        Nbt Data(const Slot& stack) {
            return SlotNbt(stack).value_or(Nbt::MakeCompound());
        }

        Slot TaggedStack(const Slot& stack, const Nbt& tag, int count = 1) {
            return EncodeSlot(stack.id, count, stack.damage, tag.compound.empty() ? nullptr : &tag);
        }

        Slot Output(std::string_view name, const Nbt& tag, int count = 1) {
            const auto stack = ItemStack(ItemId(name), count);
            return TaggedStack(stack, tag, count);
        }

        Slot Dyed(Ingredients cells, bool shulker) {
            const Cell* source = nullptr;
            std::array<int, 3> sums{};
            int brightness = 0;
            int count = 0;
            int color = -1;
            for (const auto& cell : cells) {
                const int index = DyeIndex(cell.name, "_dye");
                if (index >= 0) {
                    const auto& rgb = dyes[index].color;
                    for (size_t i = 0; i < sums.size(); ++i)
                        sums[i] += rgb[i];

                    brightness += std::ranges::max(rgb);
                    color = index;
                    ++count;
                } else if (!source) {
                    source = &cell;
                } else {
                    return {};
                }
            }

            if (!source || count == 0)
                return {};

            auto tag = Data(*source->stack);
            const auto& name = source->name;
            if (shulker) {
                if (count != 1 || (name != "shulker_box" && !name.ends_with("_shulker_box")))
                    return {};

                return Output("minecraft:" + std::string(dyes[color].name) + "_shulker_box", tag);
            }

            if (name != "leather_helmet" && name != "leather_chestplate" && name != "leather_leggings" &&
                name != "leather_boots" && name != "leather_horse_armor")
                return {};

            auto display = Compound(tag, "display");
            if (display.Find("color")) {
                const auto old = Value(display, "color");
                int peak = 0;
                for (int i = 0; i < 3; ++i) {
                    const int channel = (old >> (16 - 8 * i)) & 255;
                    sums[i] += channel;
                    peak = std::max(peak, channel);
                }

                brightness += peak;
                ++count;
            }

            for (auto& channel : sums)
                channel /= count;

            const float light = float(brightness) / count;
            const float peak = float(std::ranges::max(sums));
            int mixed = 0;
            for (const int channel : sums)
                mixed = (mixed << 8) | int(channel * light / peak);

            display.Set("color", Number(mixed));
            tag.Set("display", std::move(display));
            if (name != "leather_horse_armor" && !tag.Find("Damage"))
                tag.Set("Damage", Number(0));

            return TaggedStack(*source->stack, tag);
        }

        Slot Clone(Ingredients cells, bool book) {
            const Cell* source = nullptr;
            for (const auto& cell : cells) {
                if (cell.name == (book ? "writable_book" : "map"))
                    continue;

                if (source || cell.name != (book ? "written_book" : "filled_map"))
                    return {};

                source = &cell;
            }

            if (!source)
                return {};

            if (!book)
                return WithCount(*source->stack, int(cells.size()));

            auto tag = SlotNbt(*source->stack);
            if (!tag || Value(*tag, "generation") >= 2)
                return {};

            tag->Set("generation", Number(Value(*tag, "generation") + 1));
            return TaggedStack(*source->stack, *tag, int(cells.size()) - 1);
        }

        Slot Decorate(Ingredients cells, bool shield) {
            if (cells.size() != 2)
                return {};

            const Cell* banner = &cells.front();
            const Cell* other = &cells.back();
            if (shield && banner->name == "shield")
                std::swap(banner, other);

            const int color = DyeIndex(banner->name, "_banner");
            if (color < 0)
                return {};

            auto patterns = Compound(Data(*banner->stack), "BlockEntityTag");
            auto tag = Data(*other->stack);
            if (shield) {
                if (other->name != "shield" || tag.Find("BlockEntityTag"))
                    return {};

                patterns.Set("Base", Number(color));
                patterns.Set("id", Nbt::MakeString("minecraft:banner"));
                tag.Set("BlockEntityTag", std::move(patterns));
                if (!tag.Find("Damage"))
                    tag.Set("Damage", Number(0));

                return TaggedStack(*other->stack, tag);
            }

            if (other->name != banner->name)
                return {};

            const auto second = Compound(tag, "BlockEntityTag");
            const auto* a = patterns.Find("Patterns");
            const auto* b = second.Find("Patterns");
            const size_t firstCount = a ? a->list.size() : 0;
            const size_t secondCount = b ? b->list.size() : 0;
            if (firstCount > 6 || secondCount > 6 || (firstCount == 0) == (secondCount == 0))
                return {};

            return WithCount(firstCount ? *banner->stack : *other->stack, 1);
        }

        Slot Pot(Ingredients cells) {
            if (cells.size() != 4)
                return {};

            auto sherds = Nbt::MakeList(Nbt::String);
            for (size_t i = 0; i < cells.size(); ++i) {
                const auto& cell = cells[i];
                if (cell.index != 2 * i + 1 ||
                    (cell.name != "brick" && !cell.name.ends_with("_pottery_sherd")))
                    return {};

                sherds.list.push_back(Nbt::MakeString("minecraft:" + cell.name));
            }

            auto block = Nbt::MakeCompound();
            block.Set("sherds", std::move(sherds));
            block.Set("id", Nbt::MakeString("minecraft:decorated_pot"));
            auto tag = Nbt::MakeCompound();
            tag.Set("BlockEntityTag", std::move(block));
            return Output("minecraft:decorated_pot", tag);
        }

        Slot Ring(Ingredients cells, bool map, bool expandable) {
            if (cells.size() != 9 || (map && !expandable))
                return {};

            for (const auto& cell : cells) {
                if (cell.index == 4) {
                    if (cell.name != (map ? "filled_map" : "lingering_potion"))
                        return {};
                } else if (cell.name != (map ? "paper" : "arrow")) {
                    return {};
                }
            }

            const auto& center = *cells[4].stack;
            auto tag = Data(center);
            if (map) {
                tag.Set("map_scale_direction", Number(1));
                return TaggedStack(center, tag);
            }

            auto potion = Nbt::MakeCompound();
            if (const auto* base = tag.Find("Potion");
                base && base->type == Nbt::String && base->s != "minecraft:empty")
                potion.Set("Potion", *base);

            if (const auto* effects = tag.Find("CustomPotionEffects"); effects && !effects->list.empty())
                potion.Set("CustomPotionEffects", *effects);

            return Output("minecraft:tipped_arrow", potion, 8);
        }

        Slot Rocket(Ingredients cells) {
            bool paper = false;
            int powder = 0;
            auto stars = Nbt::MakeList(Nbt::Compound);
            for (const auto& cell : cells) {
                if (cell.name == "paper" && !paper) {
                    paper = true;
                } else if (cell.name == "gunpowder" && powder < 3) {
                    ++powder;
                } else if (cell.name == "firework_star") {
                    const auto tag = Data(*cell.stack);
                    if (const auto* star = tag.Find("Explosion"); star && star->type == Nbt::Compound)
                        stars.list.push_back(*star);
                } else {
                    return {};
                }
            }

            if (!paper || !powder)
                return {};

            auto fireworks = Nbt::MakeCompound();
            fireworks.Set("Flight", Number(powder, Nbt::Byte));
            if (!stars.list.empty())
                fireworks.Set("Explosions", std::move(stars));

            auto tag = Nbt::MakeCompound();
            tag.Set("Fireworks", std::move(fireworks));
            return Output("minecraft:firework_rocket", tag, 3);
        }

        int StarShape(std::string_view item) {
            if (item == "fire_charge")
                return 1;

            if (item == "gold_nugget")
                return 2;

            if (item == "creeper_head" || item == "dragon_head" || item == "piglin_head" ||
                item == "player_head" || item == "zombie_head" || item == "skeleton_skull" ||
                item == "wither_skeleton_skull")
                return 3;

            return item == "feather" ? 4 : -1;
        }

        Slot Star(Ingredients cells, bool fade) {
            const Cell* source = nullptr;
            int shape = 0;
            bool trail = false;
            bool flicker = false;
            Nbt colors;
            colors.type = Nbt::IntArray;
            for (const auto& cell : cells) {
                const int dye = DyeIndex(cell.name, "_dye");
                if (dye >= 0) {
                    colors.ints.push_back(dyes[dye].firework);
                } else if (!source && cell.name == (fade ? "firework_star" : "gunpowder")) {
                    source = &cell;
                } else if (fade) {
                    return {};
                } else if (!trail && cell.name == "diamond") {
                    trail = true;
                } else if (!flicker && cell.name == "glowstone_dust") {
                    flicker = true;
                } else if (shape == 0) {
                    shape = StarShape(cell.name);
                    if (shape < 0)
                        return {};
                } else {
                    return {};
                }
            }

            if (!source || colors.ints.empty())
                return {};

            auto tag = fade ? Data(*source->stack) : Nbt::MakeCompound();
            auto explosion = Compound(tag, "Explosion");
            if (!fade) {
                explosion.Set("Type", Number(shape, Nbt::Byte));
                if (trail)
                    explosion.Set("Trail", Number(1, Nbt::Byte));

                if (flicker)
                    explosion.Set("Flicker", Number(1, Nbt::Byte));
            }

            explosion.Set(fade ? "FadeColors" : "Colors", std::move(colors));
            tag.Set("Explosion", std::move(explosion));
            return Output("minecraft:firework_star", tag);
        }

        Slot Repair(Ingredients cells) {
            if (cells.size() != 2 || cells[0].name != cells[1].name)
                return {};

            const auto* traits = ItemProperties(ItemId("minecraft:" + cells[0].name));
            if (!traits || !traits->durability)
                return {};

            const int limit = traits->durability;
            int remaining = limit * 5 / 100;
            std::map<std::string, int> curses;
            for (const auto& cell : cells) {
                if (cell.stack->count != 1)
                    return {};

                const auto tag = Data(*cell.stack);
                remaining += limit - std::clamp(Value(tag, "Damage"), 0, limit);
                const auto* enchants = tag.Find("Enchantments");
                if (!enchants)
                    continue;

                for (const auto& enchant : enchants->list) {
                    const auto* name = enchant.Find("id");
                    if (!name ||
                        (name->s != "minecraft:binding_curse" && name->s != "minecraft:vanishing_curse"))
                        continue;

                    auto& level = curses[name->s];
                    level = std::max(level, std::clamp(Value(enchant, "lvl"), 0, 255));
                }
            }

            auto result = Nbt::MakeCompound();
            result.Set("Damage", Number(std::max(0, limit - remaining)));
            auto list = Nbt::MakeList(Nbt::Compound);
            for (const auto& [name, level] : curses) {
                if (level == 0)
                    continue;

                auto entry = Nbt::MakeCompound();
                entry.Set("id", Nbt::MakeString(name));
                entry.Set("lvl", Nbt::MakeShort(level));
                list.list.push_back(std::move(entry));
            }

            if (!list.list.empty())
                result.Set("Enchantments", std::move(list));

            return TaggedStack(*cells[0].stack, result);
        }

        Slot Stew(Ingredients cells) {
            if (cells.size() != 4)
                return {};

            struct Flower {
                std::string_view name;
                int effect;
                int ticks;
            };
            constexpr Flower flowers[] = {
                {"dandelion", 23, 7},
                {"blue_orchid", 23, 7},
                {"poppy", 16, 100},
                {"torchflower", 16, 100},
                {"allium", 12, 80},
                {"azure_bluet", 15, 160},
                {"red_tulip", 18, 180},
                {"orange_tulip", 18, 180},
                {"white_tulip", 18, 180},
                {"pink_tulip", 18, 180},
                {"oxeye_daisy", 10, 160},
                {"cornflower", 8, 120},
                {"lily_of_the_valley", 19, 240},
                {"wither_rose", 20, 160},
            };

            for (const auto* required : {"bowl", "red_mushroom", "brown_mushroom"}) {
                if (std::ranges::find(cells, required, &Cell::name) == cells.end())
                    return {};
            }

            for (const auto& cell : cells) {
                const auto flower = std::ranges::find(flowers, cell.name, &Flower::name);
                if (flower == std::end(flowers))
                    continue;

                auto effect = Nbt::MakeCompound();
                effect.Set("EffectId", Number(flower->effect));
                effect.Set("EffectDuration", Number(flower->ticks));
                auto effects = Nbt::MakeList(Nbt::Compound);
                effects.list.push_back(std::move(effect));
                auto tag = Nbt::MakeCompound();
                tag.Set("Effects", std::move(effects));
                return Output("minecraft:suspicious_stew", tag);
            }

            return {};
        }

        Slot Assemble(std::string_view type, Ingredients cells, bool expandableMap) {
            if (type == "minecraft:crafting_decorated_pot")
                return Pot(cells);

            constexpr std::string_view prefix = "minecraft:crafting_special_";
            if (!type.starts_with(prefix))
                return {};

            type.remove_prefix(prefix.size());
            if (type == "armordye" || type == "shulkerboxcoloring")
                return Dyed(cells, type == "shulkerboxcoloring");

            if (type == "bookcloning" || type == "mapcloning")
                return Clone(cells, type == "bookcloning");

            if (type == "bannerduplicate" || type == "shielddecoration")
                return Decorate(cells, type == "shielddecoration");

            if (type == "mapextending" || type == "tippedarrow")
                return Ring(cells, type == "mapextending", expandableMap);

            if (type == "firework_rocket")
                return Rocket(cells);

            if (type == "firework_star" || type == "firework_star_fade")
                return Star(cells, type == "firework_star_fade");

            if (type == "repairitem")
                return Repair(cells);

            if (type == "suspiciousstew")
                return Stew(cells);

            return {};
        }
    }

    void TakeCraftingResult(Inventory& inventory, const Slot& output) {
        const auto result = SlotName(output);
        const int last = inventory.kind == WindowKind::Player ? 4 : 9;
        for (int i = 1; i <= last; ++i) {
            auto* stack = inventory.At(i);
            if (!stack || Empty(*stack))
                continue;

            const auto name = SlotName(*stack);
            if (name == result) {
                if (name == "minecraft:written_book")
                    continue;

                if (name.ends_with("_banner")) {
                    const auto block = Compound(Data(*stack), "BlockEntityTag");
                    const auto* patterns = block.Find("Patterns");
                    if (patterns && !patterns->list.empty())
                        continue;
                }
            }

            Count(*stack, stack->count - 1);
            if (Empty(*stack) && (name == "minecraft:milk_bucket" || name == "minecraft:water_bucket" ||
                                  name == "minecraft:lava_bucket"))
                *stack = Output("minecraft:bucket", Nbt::MakeCompound());
        }

        // A second output becomes available only when the server sends it.
        if (auto* slot = inventory.At(0))
            *slot = {};
    }

    Slot RecipeBook::SpecialResult(std::span<const Slot> grid, bool expandableMap) const {
        if (grid.size() != 4 && grid.size() != 9)
            return {};

        std::vector<Cell> cells;
        for (size_t i = 0; i < grid.size(); ++i) {
            const auto& stack = grid[i];
            if (Empty(stack))
                continue;

            auto name = SlotName(stack);
            if (!name.starts_with("minecraft:"))
                return {};

            cells.push_back({&stack, name.substr(10), i});
        }

        if (cells.size() < 2)
            return {};

        for (const auto& recipe : recipes) {
            if (!recipe.type.starts_with("minecraft:crafting_special_") &&
                recipe.type != "minecraft:crafting_decorated_pot")
                continue;

            auto result = Assemble(recipe.type, cells, expandableMap);
            if (!Empty(result))
                return result;
        }

        return {};
    }

    Slot RecipeBook::SmithingResult(std::span<const Slot> inputs, const TrimRegistry& trims,
                                    std::span<const uint32_t> trimmable) const {
        if (inputs.size() != 3 || Empty(inputs[0]) || Empty(inputs[1]) || Empty(inputs[2]))
            return {};

        for (const auto& recipe : recipes) {
            const bool transform = recipe.type == "minecraft:smithing_transform";
            if ((!transform && recipe.type != "minecraft:smithing_trim") || recipe.ingredients.size() != 3)
                continue;

            size_t i = 0;
            for (; i < inputs.size(); ++i) {
                const auto& options = recipe.ingredients[i];
                if (std::ranges::find(options, SlotName(inputs[i]), SlotName) == options.end())
                    break;
            }

            if (i != inputs.size())
                continue;

            const auto& base = inputs[1];
            if (transform) {
                if (Empty(recipe.result) || base.encoded.size() <= 5 || base.encoded[5] == 0)
                    return recipe.result;

                auto result = recipe.result;
                if (result.encoded.size() < 5)
                    result = EncodeSlot(result.id, result.count, result.damage, nullptr);

                // Preserve all base NBT, including tags outside the menu editor's subset.
                result.encoded.resize(5);
                result.encoded.insert(result.encoded.end(), base.encoded.begin() + 5, base.encoded.end());
                return result;
            }

            const auto pattern = trims.patterns.find(SlotName(inputs[0]));
            const auto material = trims.materials.find(SlotName(inputs[2]));
            const auto item = uint32_t(ItemId(SlotName(base)));
            if (pattern == trims.patterns.end() || material == trims.materials.end() ||
                std::ranges::find(trimmable, item) == trimmable.end())
                return {};

            auto parsed = SlotNbt(base);
            if (!parsed && base.encoded.size() > 5 && base.encoded[5] != 0)
                return {};

            auto tag = parsed.value_or(Nbt::MakeCompound());
            auto trim = Nbt::MakeCompound();
            trim.Set("material", Nbt::MakeString(material->second));
            trim.Set("pattern", Nbt::MakeString(pattern->second));
            if (const auto* current = tag.Find("Trim"); current && *current == trim)
                return {};

            tag.Set("Trim", std::move(trim));
            return TaggedStack(base, tag);
        }

        return {};
    }
}
