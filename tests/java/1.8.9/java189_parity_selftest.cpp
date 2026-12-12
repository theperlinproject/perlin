#include "world/movement/java/1.8.9/Collision.hpp"
#include "world/movement/java/1.8.9/Physics.hpp"
#include "world/level/Level.hpp"
#include "network/java/JavaTextures.hpp"
#include "network/java/JavaLegacyBlocks.hpp"
#include "network/java/JavaTeams.hpp"
#include <map>
#include <array>
#include <cmath>
#include <cstdlib>
#include <chrono>
#include <random>
#include <iostream>
using namespace perlin;
using namespace perlin::physics;
using namespace perlin::physics::java189;
static int checks = 0;
static void Check(bool pass, const char* name) {
    ++checks;
    if (!pass) {
        std::cerr << name << '\n';
        std::abort();
    }
}
static bool Close(double a, double b) {
    return std::abs(a - b) < 1e-7;
}
static uint16_t Raw(int id, int meta = 0) {
    return static_cast<uint16_t>(id * 16 + meta);
}
struct LegacyWorld : World {
    std::map<std::array<int, 3>, uint16_t> blocks;
    bool ground = false;
    bool loaded = true;
    mutable size_t queries = 0;
    bool CollisionChunkReady(int, int) const override {
        return loaded;
    }
    uint16_t Get(int x, int y, int z) const {
        auto i = blocks.find({x, y, z});
        return i != blocks.end() ? i->second : ground && y == 0 ? Raw(1) : 0;
    }
    BlockShape Query(int x, int y, int z) const override {
        ++queries;
        return LegacyCollision(Get(x, y, z), x, y, z, [&](int a, int b, int c) {
            return Get(a, b, c);
        });
    }
};
static std::string Base64(std::string_view in) {
    constexpr std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (size_t i = 0; i < in.size(); i += 3) {
        unsigned n = static_cast<unsigned char>(in[i]) << 16;
        if (i + 1 < in.size())
            n |= static_cast<unsigned char>(in[i + 1]) << 8;
        if (i + 2 < in.size())
            n |= static_cast<unsigned char>(in[i + 2]);
        out += alphabet[(n >> 18) & 63];
        out += alphabet[(n >> 12) & 63];
        out += i + 1 < in.size() ? alphabet[(n >> 6) & 63] : '=';
        out += i + 2 < in.size() ? alphabet[n & 63] : '=';
    }
    return out;
}
int main() {
    LegacyWorld w;
    auto shape = [&](int id, int m = 0) {
        w.blocks[{0, 1, 0}] = Raw(id, m);
        return w.Query(0, 1, 0);
    };
    Check(shape(0).Empty(), "air");
    Check(shape(30).Empty() && shape(30).web, "web");
    Check(shape(8, 5).fluidDepth == 5, "water level");
    for (int m = 0; m < 16; m++) {
        auto b = shape(44, m).boxes.at(0);
        Check(Close(b.y0, (m & 8) ? 0.5 : 0) && Close(b.y1, (m & 8) ? 1 : 0.5), "slab metadata");
    }
    for (int m = 0; m < 8; m++) {
        auto b = shape(78, m);
        Check(m == 0 ? b.Empty() : Close(b.boxes.at(0).y1, m / 8.0), "snow layer");
    }
    for (int m = 0; m < 8; m++) {
        auto b = shape(53, m);
        Check(b.boxes.size() == 3, "straight stair three boxes");
        double volume = 0;
        for (auto a : b.boxes)
            volume += (a.x1 - a.x0) * (a.y1 - a.y0) * (a.z1 - a.z0);
        Check(Close(volume, .75), "stair volume");
    }
    w.blocks[{1, 1, 0}] = Raw(53, 2);
    Check(shape(53, 0).boxes.size() == 2, "outer stair corner");
    w.blocks.clear();
    w.blocks[{-1, 1, 0}] = Raw(53, 2);
    Check(shape(53, 0).boxes.size() == 4, "inner stair corner");
    w.blocks.clear();
    w.blocks[{0, 2, 0}] = Raw(64, 8);
    auto b = shape(64, 0).boxes[0];
    Check(Close(b.x1, 3.0 / 16), "closed door");
    Check(Close(w.Query(0, 2, 0).boxes[0].x1, b.x1), "upper half follows lower");
    b = shape(64, 4).boxes[0];
    Check(Close(b.z1, 3.0 / 16), "open door left hinge");
    w.blocks[{0, 2, 0}] = Raw(64, 9);
    b = w.Query(0, 1, 0).boxes[0];
    Check(Close(b.z0, 13.0 / 16), "open door right hinge");
    w.blocks.clear();
    Check(shape(107, 4).Empty(), "open gate");
    Check(Close(shape(107).boxes[0].y1, 1.5), "closed gate");
    w.blocks[{1, 1, 0}] = Raw(1);
    auto f = shape(85);
    Check(f.boxes[0].x1 == 1 && f.boxes[0].y1 == 1.5, "fence connection");
    w.blocks.clear();
    Check(shape(102).boxes.size() == 2, "isolated pane");
    w.blocks[{1, 1, 0}] = Raw(20);
    Check(shape(102).boxes.size() == 1 && shape(102).boxes[0].x1 == 1, "pane connected to glass");
    w.blocks.clear();
    Check(Close(shape(81).boxes[0].y1, .9375), "cactus");
    Check(Close(shape(88).speedFactor, .4) && Close(shape(88).boxes[0].y1, .875), "soul sand");
    Check(Close(shape(165).friction, .8), "slime friction");
    Check(Close(shape(79).friction, .98), "ice friction");
    Check(shape(65, 2).climbable, "ladder");
    for (int age = 0; age < 3; ++age)
        for (int facing = 0; facing < 4; ++facing) {
            auto pod = shape(127, age * 4 + facing);
            Check(pod.boxes.size() == 1, "cocoa collision exists");
            auto a = pod.boxes[0];
            const double width = (4 + 2 * age) / 16.0, low = (1 - width) / 2, high = (1 + width) / 2;
            const double expected[4][4] = {{low, 15.0 / 16 - width, high, 15.0 / 16},
                                           {1.0 / 16, low, 1.0 / 16 + width, high},
                                           {low, 1.0 / 16, high, 1.0 / 16 + width},
                                           {15.0 / 16 - width, low, 15.0 / 16, high}};
            auto e = expected[facing];
            Check(Close(a.x0, e[0]) && Close(a.z0, e[1]) && Close(a.x1, e[2]) && Close(a.z1, e[3]) &&
                      Close(a.y0, (7 - 2 * age) / 16.0) && Close(a.y1, .75),
                  "cocoa age and orientation");
        }
    Check(!OpaqueCube(127), "cocoa is not opaque");
    for (int mask = 0; mask < 16; ++mask) {
        w.blocks.clear();
        constexpr int dx[] = {-1, 1, 0, 0}, dz[] = {0, 0, -1, 1};
        for (int i = 0; i < 4; ++i)
            if (mask & (1 << i))
                w.blocks[{dx[i], 1, dz[i]}] = Raw(139);
        auto wall = shape(139);
        Check(wall.boxes.size() == 1, "wall single collision box");
        auto a = wall.boxes[0];
        const double xlo = mask == 12 ? .3125 : .25, zlo = mask == 3 ? .3125 : .25;
        Check(Close(a.x0, mask & 1 ? 0 : xlo) && Close(a.x1, mask & 2 ? 1 : 1 - xlo) &&
                  Close(a.z0, mask & 4 ? 0 : zlo) && Close(a.z1, mask & 8 ? 1 : 1 - zlo) && Close(a.y1, 1.5),
              "wall connection mask");
    }
    w.blocks.clear();
    // Raw legacy states survive renderer aliases and partial updates, and follow Level ownership.
    Level level;
    Check(!level.HasJavaStates(), "bedrock fast path");
    Check(level.EnsureChunk(-1, 2), "create column");
    JavaChunkStates raw;
    auto section = std::make_shared<JavaChunkStates::Section>();
    (*section)[(7 * 16 + 4) * 16 + 13] = Raw(53, 1);
    raw.sections[1] = section;
    level.SetJavaStates(-1, 2, raw, 2, true);
    Check(level.GetJavaBlock(-3, 23, 36) == Raw(53, 1), "negative chunk coordinates");
    JavaBlockSnapshotReader oldReader(level);
    Check(oldReader.Get(-3, 23, 36) == Raw(53, 1), "snapshot negative coordinates");
    Check(!oldReader.Get(0, 23, 36), "snapshot missing chunk");
    Check(oldReader.Get(-3, -1, 36) == 0 && oldReader.Get(-3, 256, 36) == 0, "snapshot vertical bounds");
    level.SetJavaBlock(-3, 23, 36, 0, Raw(53, 6));
    Check(level.GetJavaBlock(-3, 23, 36) == Raw(53, 6) && (*section)[(7 * 16 + 4) * 16 + 13] == Raw(53, 1),
          "same mapped ID raw change and immutable COW");
    JavaBlockSnapshotReader newReader(level);
    Check(newReader.Get(-3, 23, 36) == Raw(53, 6) && oldReader.Get(-3, 23, 36) == Raw(53, 1),
          "new scoped reader observes COW update");
    level.SetJavaBlock(-3, 23, 36, 0, Raw(53, 6), 2874);
    const auto firstShape = level.JavaStatesSnapshot(-1, 2);
    level.SetJavaBlock(-3, 23, 36, 0, Raw(53, 6), 2875);
    const auto secondShape = level.JavaStatesSnapshot(-1, 2);
    Check(firstShape->WireState(-3, 23, 36) == 2874 && secondShape->WireState(-3, 23, 36) == 2875,
          "wire state updates survive identical render and legacy IDs");
    Check(firstShape->sections[1] == secondShape->sections[1], "unchanged legacy section is shared");
    Check(secondShape->WireState(-4, 23, 36) == UINT16_MAX, "unspecified state is distinct from air");

    level.SetJavaStates(-1, 2, {}, 4, false);
    Check(level.JavaStatesSnapshot(-1, 2)->WireState(-3, 23, 36) == 2875, "partial keeps wire section");
    Check(level.GetJavaBlock(-3, 23, 36) == Raw(53, 6), "partial section retains prior data");
    const JavaPiston piston{{{-3, 23, 36}, 1, 5, true, false}, 1, 16};
    level.SetJavaBlock(-3, 23, 36, 1, 16, 2065, &piston);
    const auto initial = level.JavaStatesSnapshot(-1, 2);
    level.SetJavaBlock(-3, 23, 36, 0, 0, 2065);
    Check(level.AdvanceJavaPistons().size() == 1, "matching placeholder preserves the piston");
    const auto half = level.JavaStatesSnapshot(-1, 2);
    Check(initial->PistonAt(-3, 23, 36)->block.tick == 0 && half->PistonAt(-3, 23, 36)->block.tick == 1,
          "piston tick preserves the previous snapshot");
    Check(initial->wireSections[1] == half->wireSections[1], "piston age shares the wire section");
    level.SetJavaBlock(-3, 23, 36, 0, 0, 0);
    Check(level.AdvanceJavaPistons().empty() && !level.JavaStatesSnapshot(-1, 2)->PistonAt(-3, 23, 36),
          "server correction cancels the piston");

    level.SetJavaBlock(-3, 23, 36, 1, 16, 2065, &piston);
    for (int tick = 0; tick < 7; ++tick) {
        Check(level.AdvanceJavaPistons().size() == (tick < 2 ? 1 : 0), "only two ticks displace players");
        Check(level.JavaStatesSnapshot(-1, 2)->WireState(-3, 23, 36) == 2065, "short client retention");
    }
    level.AdvanceJavaPistons();
    Check(level.JavaStatesSnapshot(-1, 2)->WireState(-3, 23, 36) == 1, "payload settles after retention");
    level.SetJavaBlock(-3, 23, 36, 1, 16, 2065, &piston);
    level.SetJavaStates(-1, 2, {}, 0, true);
    Check(level.AdvanceJavaPistons().empty(), "a replacement column drops piston motion");
    Check(level.GetJavaBlock(-3, 23, 36) == 0, "full section clears prior data");
    Level next;
    next.TakeFrom(level);
    Check(next.HasJavaStates() && !level.HasJavaStates(), "world transfer");
    next.Clear();
    Check(!next.HasJavaStates() && !next.GetJavaBlock(-3, 23, 36), "clear returns to bedrock fast path");
    // Tick reference constants and web/soul-sand movement ordering.
    w.blocks.clear();
    w.ground = true;
    State s;
    s.x = s.z = .5;
    s.y = 1;
    s.onGround = true;
    s.vy = -.0784;
    Controls c;
    c.forward = 1;
    Tick(s, c, w);
    const float fr = .6f * .91f;
    float accel = .1f * (.16277136f / (fr * fr * fr));
    Check(Close(s.z, .5 + (.98f * accel)) && Close(s.vz, (.98f * accel) * fr), "first flat ground tick");
    s = {};
    s.x = s.z = .5;
    s.y = 1;
    s.onGround = true;
    c = {};
    c.jump = true;
    Tick(s, c, w);
    Check(Close(s.y, 1 + double(.42f)) && Close(s.vy, (double(.42f) - .08) * .98f), "first jump tick");
    w.blocks[{0, 1, 0}] = Raw(30);
    s = {};
    s.x = s.z = .5;
    s.y = 1;
    s.vx = .1;
    Move(s, w, .1, 0, 0, false, false);
    Check(s.javaWebPending && Close(s.x, .6), "web schedules next motion");
    Move(s, w, .1, 0, 0, false, false);
    Check(Close(s.x, .625) && Close(s.vx, 0), "web next motion quarter speed");
    w.blocks.clear();
    w.blocks[{0, 0, 0}] = Raw(88);
    s = {};
    s.x = s.z = .5;
    s.y = .875;
    s.vx = .1;
    Move(s, w, .1, 0, 0, false, false);
    Check(Close(s.vx, .04), "soul sand callback");
    w.blocks.clear();
    w.blocks[{0, 1, 0}] = Raw(8, 0);
    w.blocks[{1, 1, 0}] = Raw(8, 3);
    s = {};
    s.x = s.z = .5;
    s.y = 1;
    c = {};
    auto water = Sense(w, s);
    Check(water.water && water.flowX > 0, "water current direction");
    Tick(s, c, w);
    Check(s.x > .5, "water current acceleration");
    using namespace perlin::java;
    Check(CanonicalUuid("ABCDEF01234567890123456789ABCDEF") == "abcdef01-2345-6789-0123-456789abcdef",
          "uuid format");
    Check(DefaultSlim("00000000-0000-0000-0000-000000000001") &&
              !DefaultSlim("00000000-0000-0000-0000-000000000000"),
          "UUID Steve/Alex parity");
    std::string hash(64, 'a');
    std::string url = "http://textures.minecraft.net/texture/" + hash;
    Check(TexturePath(url) == "/texture/" + hash, "legacy CDN upgraded");
    Check(TexturePath("https://textures.minecraft.net.evil.test/texture/" + hash).empty(), "host rejection");
    Check(TexturePath(url + "?token=x").empty(), "query rejection");
    const auto tex = ParseTextures(
        Base64(
            "{\"textures\":{\"SKIN\":{\"url\":\"" + url +
            "\",\"metadata\":{\"model\":\"slim\"}},\"CAPE\":{\"url\":\"https://textures.minecraft.net/texture/" +
            std::string(64, 'b') + "\"}}}"),
        "00000000-0000-0000-0000-000000000000");
    Check(tex.slim && tex.skin == "/texture/" + hash && tex.cape == "/texture/" + std::string(64, 'b'),
          "skin and cape property decode");
    std::string decoded;
    Check(!DecodeTextureBase64("b===", decoded) && !DecodeTextureBase64("YQ==YQ==", decoded) &&
              DecodeTextureBase64("YQ==", decoded) && decoded == "a",
          "base64 validation");
    std::string png("\x89PNG\r\n\x1a\n", 8);
    png.resize(33);
    png[11] = 13;
    png.replace(12, 4, "IHDR");
    png[19] = 64;
    png[23] = 64;
    Check(ValidTexturePng(png, false) && !ValidTexturePng(png, true), "PNG size check");
    png[23] = 32;
    Check(ValidTexturePng(png, true) && ValidTexturePng(png, false), "legacy skin and cape size");
    png[16] = 127;
    Check(!ValidTexturePng(png, false), "oversized texture rejected");
    // Actual legacy metadata and context: rendering must select the same shapes as collision.
    auto prop = [](const Properties& p, std::string_view key) {
        for (const auto& [k, v] : p)
            if (k == key)
                return v;
        return std::string{};
    };
    const auto empty = [](int, int, int) {
        return uint16_t(0);
    };
    for (int meta = 0; meta < 16; ++meta) {
        auto bed = LegacyProperties(Raw(26, meta));
        Check(prop(bed, "head_piece_bit") == std::to_string((meta >> 3) & 1), "bed half");
        Check(prop(bed, "direction") == std::to_string(meta & 3), "bed direction");
        auto button = LegacyProperties(Raw(77, meta));
        constexpr int faces[] = {0, 5, 4, 3, 2, 1, 1, 1};
        Check(prop(button, "facing_direction") == std::to_string(faces[meta & 7]), "button face");
        Check(prop(button, "button_pressed_bit") == std::to_string((meta >> 3) & 1), "button pressed");
    }
    auto stairs = LegacyAppearance(Raw(53), [](int x, int y, int z) {
        return x == 1 && y == 0 && z == 0 ? Raw(53, 2) : uint16_t(0);
    });
    Check(prop(stairs.second, "corner").starts_with("outer_"), "outer stair render state");
    stairs = LegacyAppearance(Raw(53), [](int x, int y, int z) {
        return x == -1 && y == 0 && z == 0 ? Raw(53, 2) : uint16_t(0);
    });
    Check(prop(stairs.second, "corner").starts_with("inner_"), "inner stair render state");
    Check(prop(LegacyAppearance(Raw(53), empty).second, "corner") == "none", "straight stair render state");
    auto fence = LegacyAppearance(Raw(85), [](int x, int y, int z) {
        return x == 1 && y == 0 && z == 0 ? Raw(1) : uint16_t(0);
    });
    Check(prop(fence.second, "connection_east") == "1" && prop(fence.second, "connection_west") == "0",
          "fence faces");
    for (int low = 0; low < 8; ++low)
        for (int upper = 8; upper < 12; ++upper) {
            auto a = LegacyAppearance(Raw(64, low), [&](int, int y, int) {
                return y == 1 ? Raw(64, upper) : uint16_t(0);
            });
            auto b = LegacyAppearance(Raw(64, upper), [&](int, int y, int) {
                return y == -1 ? Raw(64, low) : uint16_t(0);
            });
            Check(prop(a.second, "cardinal_direction") == prop(b.second, "cardinal_direction") &&
                      prop(a.second, "open_bit") == prop(b.second, "open_bit") &&
                      prop(a.second, "door_hinge_bit") == prop(b.second, "door_hinge_bit"),
                  "door halves agree");
        }
    w.blocks.clear();
    w.ground = false;
    s = {};
    s.x = s.z = .5;
    s.y = 10;
    c = {};
    c.flying = true;
    c.sneak = true;
    Tick(s, c, w);
    Check(Close(s.y, 10 - double(3.f * c.flySpeed)), "flight sneak descends");
    s = {};
    s.x = s.z = .5;
    s.y = 10;
    c.jump = true;
    Tick(s, c, w);
    Check(Close(s.y, 10), "flight up/down cancels");
    s = {};
    s.x = s.z = .5;
    s.y = 10;
    c = {};
    c.flying = true;
    c.forward = 1;
    Tick(s, c, w);
    double forwardFlight = s.z - .5;
    s = {};
    s.x = s.z = .5;
    s.y = 10;
    c.sneak = true;
    Tick(s, c, w);
    Check(Close(s.z - .5, forwardFlight * .3), "flight sneak horizontal movement");
    TeamBook book;
    TeamUpdate team;
    team.id = "sidebar";
    team.mode = 0;
    team.prefix = "Prefix";
    team.suffix = "Suffix";
    const std::string marker = " \xf0\x9f\x92\xa3";
    team.members = {marker};
    book.Apply(team);
    Check(book.FormatSidebar(marker) == "Prefix Suffix" && book.Find(marker) != nullptr,
          "scoreboard invisible identity preserved");
    Check(LegacySidebarKey("abc\xe2\x96\xa0") == "abc\xe2\x96\xa0", "legacy BMP glyph retained");
    for (const auto* type :
         {"minecraft:player", "minecraft:zombie", "minecraft:villager", "minecraft:armor_stand",
          "minecraft:minecart", "minecraft:falling_block", "minecraft:ender_crystal"})
        Check(!SolidEntityBox(type, 1, 1, 1), "non-solid Java entity");
    const auto boat = SolidEntityBox("minecraft:boat", 1, 1, 1);
    Check(boat && boat->x0 == .25 && boat->x1 == 1.75 && boat->y0 == 1 && boat->y1 == 1 + double(.6f),
          "vanilla boat collision dimensions");
    // EntityPlayerSP sprint transition order: double tap, item slowdown, collision, timer refresh.
    bool sprint = false;
    int duration = 0, tap = 0;
    UpdateSprint(sprint, duration, tap, false, false, 1, true, false, false, true, false, false);
    Check(!sprint && tap == 7, "first forward tap arms sprint");
    UpdateSprint(sprint, duration, tap, false, true, 0, true, false, false, true, false, false);
    UpdateSprint(sprint, duration, tap, false, false, 1, true, false, false, true, false, false);
    Check(sprint && duration == 600, "second forward tap starts sprint");
    UpdateSprint(sprint, duration, tap, false, true, InputForward(1, false, true), true, false, false, true,
                 true, false);
    Check(!sprint && duration == 0 && tap == 0, "using item stops sprint and clears tap timer");
    UpdateSprint(sprint, duration, tap, true, false, 1, true, false, false, true, false, false);
    Check(!sprint && tap == 0, "releasing sneak does not arm double tap");
    UpdateSprint(sprint, duration, tap, false, false, 1, true, true, true, true, false, false);
    Check(!sprint && duration == 0, "wall collision stops sprint even with key held");
    UpdateSprint(sprint, duration, tap, false, true, 1, false, false, true, true, false, false);
    Check(sprint && duration == 600, "sprint key works in air");
    duration = 1;
    UpdateSprint(sprint, duration, tap, false, true, 1, false, false, true, true, false, false);
    Check(sprint && duration == 600, "sprint timeout restarts with held key");
    UpdateSprint(sprint, duration, tap, false, true, 1, true, false, true, false, false, false);
    Check(!sprint && duration == 0, "hunger stops sprint");
    UpdateSprint(sprint, duration, tap, false, false, 1, true, false, true, true, false, true);
    Check(!sprint, "blindness prevents starting sprint");
    // World.handleMaterialAcceleration uses integer-cell bounds, not an AABB
    // intersection with the fluid's fractional surface; fall distance resets in water.
    w.blocks.clear();
    w.ground = false;
    w.blocks[{0, 1, 0}] = Raw(8, 7);
    s = {};
    s.x = s.z = .5;
    s.y = 1.2;
    Check(Sense(w, s).water, "shallow flowing water uses integer cell bounds");
    w.loaded = false;
    Check(!Sense(w, s).water, "unloaded region does not apply current");
    w.loaded = true;
    s.fallDistance = 9;
    c = {};
    Tick(s, c, w);
    Check(s.inWater && s.fallDistance == 0, "water resets accumulated fall distance");
    w.blocks.clear();
    w.blocks[{0, 1, 0}] = Raw(10, 7);
    s = {};
    s.x = s.z = .5;
    s.y = 1.2;
    Check(Sense(w, s).lava, "lava material detection uses integer bounds");
    w.blocks.clear();
    s = {};
    s.x = s.z = .5;
    s.y = 10;
    s.vy = .003;
    c = {};
    c.flying = true;
    Tick(s, c, w);
    Check(s.y == 10 && s.vy == 0, "creative flight zeroes tiny velocity before moving");
    s = {};
    s.x = s.z = .5;
    s.y = 10;
    c = {};
    c.flying = true;
    c.jump = true;
    c.flySpeed = .001f;
    Tick(s, c, w);
    Check(s.y == 10 && s.vy == 0, "creative vertical input precedes velocity cutoff");
    // Compare the compact appearance key with the original string resolver for
    // all contextual metadata and mixed neighborhoods, including invalid states.
    std::mt19937 random(0x189);
    const int ids[] = {0,   1,   5,   18,  20,  51,  53,  64,  67,  71,  85, 95,
                       101, 102, 107, 113, 139, 160, 166, 175, 183, 188, 193};
    int keyCases = 0;
    for (int id = 0; id <= 197; ++id)
        for (int meta = 0; meta < 16; ++meta)
            if (ContextualBlock(Raw(id, meta)))
                for (int pass = 0; pass < 80; ++pass) {
                    std::array<uint16_t, 6> neighbors{};
                    for (auto& n : neighbors)
                        n = Raw(ids[random() % std::size(ids)], random() % 16);
                    // Include valid paired doors, stairs and plants frequently.
                    if (pass % 4 == 0)
                        neighbors[4] = Raw(id, 8 + (random() % 8));
                    if (pass % 4 == 1)
                        neighbors[5] = Raw(id, random() % 8);
                    auto at = [&](int x, int y, int z) {
                        return neighbors[x < 0 ? 0 : x > 0 ? 1 : z < 0 ? 2 : z > 0 ? 3 : y > 0 ? 4 : 5];
                    };
                    const auto key = LegacyAppearanceKey(Raw(id, meta), at);
                    Check(LegacyAppearance(key) == LegacyAppearance(Raw(id, meta), at),
                          "compact appearance exactly matches original resolver");
                    ++keyCases;
                }
    // Exact read equivalence across section and column boundaries, including
    // negative coordinates and absent columns. A fresh reader is constructed
    // for each appearance update, after the raw blocks have been committed.
    Level readLevel;
    for (int cx = -1; cx <= 1; ++cx)
        for (int cz = -1; cz <= 1; ++cz) {
            if (cx == 1 && cz == 1)
                continue;
            readLevel.EnsureChunk(cx, cz);
            JavaChunkStates states;
            for (int sy = 0; sy < 2; ++sy) {
                auto cells = std::make_shared<JavaChunkStates::Section>();
                for (auto& cell : *cells)
                    cell = uint16_t(random() % 4096);
                states.sections[sy] = cells;
            }
            readLevel.SetJavaStates(cx, cz, std::move(states), 3, true);
        }
    JavaBlockSnapshotReader reader(readLevel);
    int readCases = 0;
    for (int x = -17; x <= 17; ++x)
        for (int z = -17; z <= 17; ++z)
            for (int y = -1; y <= 32; ++y) {
                Check(reader.Get(x, y, z) == readLevel.GetJavaBlock(x, y, z),
                      "scoped snapshot read matches Level");
                ++readCases;
            }
    // Timing is informational only: different machines and workloads will vary.
    for (int round = 0; round < 3; ++round) {
        uint64_t direct = 0, snapshot = 0;
        auto t0 = std::chrono::steady_clock::now();
        for (int n = 0; n < 100; ++n)
            for (int x = -1; x <= 16; ++x)
                for (int z = -1; z <= 16; ++z)
                    for (int y = 0; y < 16; ++y)
                        direct += readLevel.GetJavaBlock(x, y, z).value_or(0);
        auto t1 = std::chrono::steady_clock::now();
        for (int n = 0; n < 100; ++n) {
            JavaBlockSnapshotReader r(readLevel);
            for (int x = -1; x <= 16; ++x)
                for (int z = -1; z <= 16; ++z)
                    for (int y = 0; y < 16; ++y)
                        snapshot += r.Get(x, y, z).value_or(0);
        }
        auto t2 = std::chrono::steady_clock::now();
        Check(direct == snapshot, "benchmark checksum equality");
        std::cout << "Snapshot read fixture (518400 reads): "
                  << std::chrono::duration<double, std::milli>(t1 - t0).count() << " -> "
                  << std::chrono::duration<double, std::milli>(t2 - t1).count() << " ms\n";
    }
    std::cout << keyCases << " exact contextual appearance comparisons; " << readCases
              << " exact raw snapshot reads\n";
    std::cout << checks << " Java collision, raw chunk states, movement and texture checks passed\n";
}
