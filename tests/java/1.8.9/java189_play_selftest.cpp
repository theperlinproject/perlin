#include "network/java/JavaPlayState.hpp"
#include "world/movement/java/1.8.9/Physics.hpp"
#include "client/systems/model/BlockEntities.hpp"
#include <cstdlib>
#include <iostream>
using namespace perlin;
using namespace perlin::java;
static int checks = 0;
static void Check(bool ok, const char* msg) {
    ++checks;
    if (!ok) {
        std::cerr << msg << '\n';
        std::exit(1);
    }
}
static void NbtText(Writer& w, std::string_view s) {
    w.U16(static_cast<uint16_t>(s.size()));
    w.Raw(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(s.data()), s.size()));
}
static void VLong(Writer& w, uint64_t x) {
    do {
        auto b = uint8_t(x & 127);
        x >>= 7;
        w.U8(b | (x ? 128 : 0));
    } while (x);
}
struct Air : physics::World {
    physics::BlockShape Query(int, int, int) const override {
        return {};
    }
};
int main() {
    Writer w;
    w.U8(10);
    NbtText(w, "");
    w.U8(8);
    NbtText(w, "id");
    NbtText(w, "Banner");
    w.U8(3);
    NbtText(w, "Base");
    w.U32(5);
    w.U8(9);
    NbtText(w, "Patterns");
    w.U8(10);
    w.U32(1);
    w.U8(8);
    NbtText(w, "Pattern");
    NbtText(w, "bs");
    w.U8(3);
    NbtText(w, "Color");
    w.U32(3);
    w.U8(0);
    w.U8(0);
    Reader n{w.bytes};
    json::Value tag;
    Check(ReadJavaNbt(n, tag) && !n.Remaining() && tag.Find("id")->string == "Banner", "NBT compound");
    Check(tag.Find("Base")->number == 5 && tag.Find("Patterns")->array.at(0).Find("Color")->number == 3,
          "nested list of compounds");
    BlockEntityStore store;
    store.Set(-2, 65, 3, tag);
    BlockEntity block;
    Check(store.Get(-2, 65, 3, block) && block.base == 5 && block.patterns.size() == 1 &&
              block.patterns[0].first == "bs",
          "banner block entity application");
    for (size_t size = 0; size < w.bytes.size(); size++) {
        Reader cut{std::span<const uint8_t>(w.bytes).first(size)};
        json::Value out;
        Check(!ReadJavaNbt(cut, out), "reject truncated NBT");
    }
    Writer invalid;
    invalid.U8(10);
    NbtText(invalid, "");
    invalid.U8(7);
    NbtText(invalid, "data");
    invalid.U32(0xffffffffu);
    Reader rbad{invalid.bytes};
    Check(!ReadJavaNbt(rbad, tag), "oversized NBT array");
    Writer deep;
    deep.U8(10);
    NbtText(deep, "");
    for (int i = 0; i < 34; i++) {
        deep.U8(10);
        NbtText(deep, "a");
    }
    for (int i = 0; i < 35; i++)
        deep.U8(0);
    Reader d{deep.bytes};
    Check(!ReadJavaNbt(d, tag), "deep compound limit");
    Writer mp;
    mp.Var(42);
    mp.U8(2);
    mp.Var(1);
    mp.U8(0x13);
    mp.U8(uint8_t(-6));
    mp.U8(12);
    mp.U8(2);
    mp.U8(2);
    mp.U8(126);
    mp.U8(126);
    const Bytes colors = {6, 7, 4, 0};
    mp.Array(colors);
    Reader mr{mp.bytes};
    MapPatch patch;
    Check(ReadMapPatch(mr, patch) && patch.id == 42 && patch.scale == 2 && patch.icons[0].type == 1 &&
              patch.icons[0].rotation == 3 && patch.icons[0].x == -6,
          "map icon layout");
    MapImage image;
    image.Apply(patch);
    Check(image.pixels[126 * 128 + 126] == 0xff7fb238u &&
              image.pixels[126 * 128 + 127] == MapArgb(7, 127, 126) &&
              image.pixels[127 * 128 + 127] == MapArgb(0, 127, 127),
          "map color update");
    Check(image.pixels[0] == 0 && image.revision == 1, "map partial patch preserves outside");
    Writer icons;
    icons.Var(42);
    icons.U8(4);
    icons.Var(0);
    icons.U8(0);
    Reader ir{icons.bytes};
    Check(ReadMapPatch(ir, patch), "icon-only update");
    image.Apply(patch);
    Check(image.icons.empty() && image.pixels[126 * 128 + 126] == 0xff7fb238u && image.revision == 2 &&
              image.scale == 4,
          "icon update preserves map");
    for (size_t size = 0; size < mp.bytes.size(); size++) {
        Reader cut{std::span<const uint8_t>(mp.bytes).first(size)};
        Check(!ReadMapPatch(cut, patch), "reject truncated map");
    }
    auto badMap = mp;
    badMap.bytes[9] = 127;
    Reader badBounds{badMap.bytes};
    Check(!ReadMapPatch(badBounds, patch), "reject rectangle outside map");
    const auto now = WorldBorder::Clock::time_point{};
    WorldBorder border;
    Writer init;
    init.Var(3);
    init.F64(10);
    init.F64(-10);
    init.F64(20);
    init.F64(10);
    VLong(init, 2000);
    init.Var(29999984);
    init.Var(15);
    init.Var(5);
    Reader bi{init.bytes};
    Check(border.Read(bi, now) && border.active && border.Diameter(now) == 20 && border.warningTime == 15,
          "border init");
    Check(border.Diameter(now + std::chrono::milliseconds(1000)) == 15 &&
              border.Diameter(now + std::chrono::seconds(3)) == 10,
          "border interpolation");
    auto bounds = border.Bounds(now);
    Check(bounds.minX == 0 && bounds.maxX == 20 && bounds.minZ == -20 && bounds.maxZ == 0, "border bounds");
    Air air;
    physics::State player;
    player.x = 19.5;
    player.y = 64;
    player.z = -5;
    physics::java189::BorderedWorld inside(air, bounds, player);
    Check(!inside.CollisionQuery(20, 64, -5).Empty() && inside.CollisionQuery(19, 64, -5).Empty(),
          "border collision only outside cells");
    physics::java189::Move(player, inside, 1, 0, 0, false, false);
    Check(player.x < 20 && player.horizontalCollision, "movement stops at border");
    physics::State remote;
    remote.x = 21.5;
    remote.y = 64;
    remote.z = -5;
    physics::java189::BorderedWorld outside(air, bounds, remote);
    Check(outside.CollisionQuery(20, 64, -5).Empty() && remote.javaOutsideBorder,
          "outside player may reenter");
    remote.x = 19.5;
    Check(outside.CollisionQuery(20, 64, -5).Empty() && remote.javaOutsideBorder,
          "outside player stays outside within one block of border");
    remote.x = 18.5;
    Check(!outside.CollisionQuery(20, 64, -5).Empty() && !remote.javaOutsideBorder,
          "solid border resumes after reentry margin");
    remote.x = 20.5;
    Check(!outside.CollisionQuery(20, 64, -5).Empty() && !remote.javaOutsideBorder,
          "inside player keeps border within one block outside");
    Writer center;
    center.Var(2);
    center.F64(-20);
    center.F64(15);
    Reader cr{center.bytes};
    Check(border.Read(cr, now) && border.x == -20 && border.z == 15, "border centre");
    Writer size;
    size.Var(0);
    size.F64(8);
    Reader sz{size.bytes};
    Check(border.Read(sz, now) && border.Diameter(now) == 8 && border.duration == 0, "border instant resize");
    Writer bad;
    bad.Var(1);
    bad.F64(8);
    bad.F64(16);
    for (int i = 0; i < 11; i++)
        bad.U8(255);
    Reader br{bad.bytes};
    Check(!border.Read(br, now) && border.Diameter(now) == 8, "invalid duration leaves border intact");
    Writer stats;
    stats.Var(2);
    stats.String("stat.jump");
    stats.Var(7);
    stats.String("stat.walkOneCm");
    stats.Var(100);
    Reader sr{stats.bytes};
    std::map<std::string, int32_t> values;
    Check(ReadStatistics(sr, values) && values["stat.jump"] == 7 && values.size() == 2, "statistics");
    Writer update;
    update.Var(1);
    update.String("stat.jump");
    update.Var(9);
    Reader ur{update.bytes};
    Check(ReadStatistics(ur, values) && values["stat.jump"] == 9 && values["stat.walkOneCm"] == 100,
          "statistics delta");
    update.bytes.pop_back();
    Reader trunc{update.bytes};
    Check(!ReadStatistics(trunc, values) && values["stat.jump"] == 9, "atomic statistics rejection");
    Writer completion;
    completion.Var(2);
    completion.String("/help");
    completion.String("/hello");
    Reader comp{completion.bytes};
    std::vector<std::string> suggestions;
    Check(ReadStringList(comp, suggestions) && suggestions.size() == 2 && suggestions[1] == "/hello",
          "tab completion results");
    PluginState plugins;
    Writer brand;
    brand.String("vanilla");
    Reader bd{brand.bytes};
    Check(plugins.Read("MC|Brand", bd) && plugins.brand == "vanilla", "server brand");
    const Bytes ch = {'a', 0, 'b'};
    Reader reg{ch};
    Check(plugins.Read("REGISTER", reg) && plugins.channels.size() == 2, "channel register");
    const Bytes a = {'a'};
    Reader unreg{a};
    Check(plugins.Read("UNREGISTER", unreg) && !plugins.channels.contains("a") &&
              plugins.channels.contains("b"),
          "channel unregister");
    Writer combat;
    combat.Var(2);
    combat.Var(42);
    combat.U32(17);
    combat.String("{\"text\":\"died\"}");
    Reader co{combat.bytes};
    CombatEvent event;
    Check(event.Read(co) && event.action == 2 && event.player == 42 && event.opponent == 17, "combat death");
    combat.bytes.pop_back();
    Reader cc{combat.bytes};
    Check(!event.Read(cc) && event.player == 42, "invalid combat event atomic");
    Writer end;
    end.Var(1);
    end.Var(70);
    end.U32(0xffffffffu);
    Reader ce{end.bytes};
    Check(event.Read(ce) && event.duration == 70 && event.opponent == -1, "combat duration");
    std::cout
        << checks
        << " Java play-state, NBT, map, world-border, statistics, completion and plugin checks passed\n";
}
