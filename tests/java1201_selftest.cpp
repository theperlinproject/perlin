#include "network/Java1201.hpp"
#include "network/JavaConnection.hpp"
#include "network/JavaTarget.hpp"
#include "network/JavaInventory.hpp"
#include "network/JavaWindows.hpp"
#include "network/JavaPlayState.hpp"

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <thread>

namespace {
    using namespace perlin::java;

    void Check(bool success, const char* message) {
        if (!success) {
            std::cerr << message << '\n';
            std::exit(1);
        }
    }

    void TestMovement() {
        MovementEncoder encoder;
        PositionLook pose;
        Writer packet;

        for (int i = 1; i < 20; ++i)
            Check(!v763::Movement(encoder, pose, false, false, packet), "idle tick");

        Check(v763::Movement(encoder, pose, false, false, packet) == 0x14, "twentieth tick");
        Check(packet.bytes == Bytes(25), "stationary position bytes");

        packet.bytes.clear();
        pose.position[0] = 0.0002;
        Check(!v763::Movement(encoder, pose, false, false, packet), "threshold equality");

        pose.position[0] = 0.00021;
        pose.yaw = 90;
        Check(v763::Movement(encoder, pose, true, false, packet) == 0x15, "position and look");

        // Captured from the 1.20.1 client serializer for this exact pose.
        const Bytes expected{0x3f, 0x2b, 0x86, 0x6e, 0x43, 0xaa, 0x79, 0xbc, 0,    0, 0, 0, 0, 0, 0, 0, 0,
                             0,    0,    0,    0,    0,    0,    0,    0x42, 0xb4, 0, 0, 0, 0, 0, 0, 1};
        Check(packet.bytes == expected, "position and look bytes");

        packet.bytes.clear();
        Check(v763::Movement(encoder, pose, false, true, packet) == 0x17, "ground transition");
        Check(packet.bytes == Bytes{0}, "ground transition bytes");
    }

    void TestRegistry() {
        Writer packet;
        auto name = [&](std::string_view text) {
            packet.U16(text.size());
            packet.bytes.insert(packet.bytes.end(), text.begin(), text.end());
        };

        auto registry = [&](std::string_view key, std::string_view entry) {
            packet.U8(10);
            name(key);
            packet.U8(9);
            name("value");
            packet.U8(10);
            packet.U32(1);
            packet.U8(8);
            name("name");
            name(entry);
        };

        packet.Raw(Bytes{10, 0, 0});
        registry("minecraft:dimension_type", "minecraft:overworld");
        packet.U8(10);
        name("element");
        packet.U8(3);
        name("min_y");
        packet.U32(uint32_t(-64));
        packet.U8(3);
        name("height");
        packet.U32(384);
        packet.U8(1);
        name("has_skylight");
        packet.U8(1);
        packet.Raw(Bytes{0, 0, 0});

        registry("minecraft:worldgen/biome", "minecraft:forest");
        packet.U8(3);
        name("id");
        packet.U32(9);
        packet.Raw(Bytes{0, 0, 0});

        Reader in{packet.bytes};
        v763::Dimensions dimensions;
        v763::Biomes biomes;
        Check(v763::Registry(in, dimensions, biomes) && !in.Remaining(), "registry payload");

        const auto& overworld = dimensions.at("minecraft:overworld");
        Check(overworld.bottom == -4 && overworld.sections == 24 && overworld.sky, "dimension limits");
        Check(biomes.at(9) == "minecraft:forest", "dynamic biome ID");
    }

    void WriteNbtString(Writer& out, std::string_view text) {
        out.U16(text.size());
        out.bytes.insert(out.bytes.end(), text.begin(), text.end());
    }

    void WriteFace(Writer& out, std::string_view face, const std::string& text) {
        out.U8(10);
        WriteNbtString(out, face);
        out.U8(9);
        WriteNbtString(out, "messages");
        out.U8(8);
        out.U32(1);
        WriteNbtString(out, TextComponentJson(text));
        out.U8(0);
    }

    void TestSections() {
        Writer data;
        data.U16(1);
        data.U8(5);
        data.Var(2);
        data.Var(0);
        data.Var(1);
        data.Var(342);
        for (int i = 0; i < 342; ++i)
            data.U64(i == 1 ? 1 : 0);

        data.U8(0);
        data.Var(4);
        data.Var(0);

        Writer column;
        column.Raw(Bytes{10, 0, 0, 0});
        column.Array(data.bytes);
        column.Var(0);

        Reader in{column.bytes};
        std::vector<v763::Section> sections;
        std::vector<v763::BlockEntityUpdate> updates;
        Check(v763::Sections(in, 1, sections, updates), "padded palette");
        Check(sections[0].cells[12] == 1 && sections[0].cells[11] == 0, "long boundary");
        Check(sections[0].biomes[63] == 4, "uniform biome");

        column.bytes.pop_back();
        Reader shortPacket{column.bytes};
        Check(!v763::Sections(shortPacket, 1, sections, updates), "missing block entity count");

        column.Var(1);
        column.U8(0x5c);
        column.U16(uint16_t(-63));
        column.Var(7);
        column.Raw(Bytes{10, 0, 0});
        WriteFace(column, "front_text", "North");
        WriteFace(column, "back_text", "South");
        column.U8(0);

        Reader withSign{column.bytes};
        Check(v763::Sections(withSign, 1, sections, updates) && updates.size() == 1, "sign in chunk");
        const auto& sign = updates.front();
        Check(sign.x == 5 && sign.z == 12 && sign.y == -63, "local sign coordinates");
        Check(sign.data.Find("FrontText")->Find("Text")->string == "North", "sign front");
        Check(sign.data.Find("BackText")->Find("Text")->string == "South", "sign back");

        Writer light;
        light.Var(1);
        light.U64(2);
        light.Raw(Bytes{0, 0, 0, 1});
        light.Array(Bytes(2048, 0x3e));
        light.Var(0);

        v763::Light update;
        Reader input{light.bytes};
        Check(update.Read(input, 24), "sky mask");
        Check(Nibble(update.data[0][1], 0) == 14 && Nibble(update.data[0][1], 1) == 3, "sky nibbles");
    }

    void TestPrediction() {
        v763::BlockPredictions pending;
        const v763::BlockLocation first{-1, -64, 1};
        const v763::BlockLocation second{1, 260, 3};
        pending.Predict(first, 1, {12, 16});
        pending.Predict(first, 2, {0, 0});
        pending.Predict(second, 3, {0, 0});
        Check(pending.Acknowledge(1).empty(), "newer prediction retained");

        const auto restored = pending.Acknowledge(2);
        Check(restored.size() == 1 && restored.front().second.local == 12, "restore original state");
        Check(!pending.Update(first, {}), "released position");
        Check(pending.Update(second, {23, 48}), "defer server correction");

        const auto corrected = pending.Acknowledge(3);
        Check(corrected.size() == 1 && corrected.front().second.raw == 48, "apply server correction");

        pending.Predict(first, 4, {12, 16});
        pending.Forget(-1, 0);
        Check(pending.Acknowledge(4).empty(), "discard prediction in unloaded chunk");
    }

    void TestMapAndCompletion() {
        const Bytes map{2, 1, 0, 1, 1, 4, 0xfe, 2, 8, 0, 2, 1, 4, 3, 2, 1, 2};
        Reader data{map};
        MapPatch patch;
        bool icons = false;
        Check(v763::ReadMap(data, patch, icons) && icons, "map with decorations");
        Check(patch.icons.size() == 1 && patch.icons.front().x == -2, "map signed coordinate");
        Check(patch.pixels == Bytes{1, 2} && patch.x == 4 && patch.y == 3, "map patch");

        Writer suggestions;
        suggestions.Var(1);
        suggestions.Var(2);
        suggestions.Var(1);
        suggestions.String("help");
        suggestions.U8(0);

        std::vector<std::string> values;
        Reader input{suggestions.bytes};
        Check(v763::ReadSuggestions(input, "/he", values), "command suggestions");
        Check(values.size() == 1 && values.front() == "/help", "command prefix preserved");
    }

    void TestScreens() {
        Writer packet;
        packet.Var(1);
        Check(v763::WriteItem(packet, MakeStack(1, 10, 0)), "merchant input");
        Check(v763::WriteItem(packet, MakeStack(4, 1, 0)), "merchant output");
        packet.U8(0);
        packet.U8(0);
        packet.U32(1);
        packet.U32(8);
        packet.U32(0);
        packet.U32(uint32_t(-2));
        packet.F32(0.25f);
        packet.U32(2);
        packet.Var(1);
        packet.Var(0);
        packet.U8(1);
        packet.U8(1);

        std::vector<Trade> offers;
        Reader input{packet.bytes};
        Check(v763::ReadOffers(input, offers) && offers.size() == 1, "merchant offers");
        Check(offers[0].buy.count == 13 && !offers[0].hasSecond, "demand and special price");

        Writer sign;
        Check(v763::WriteSign(sign, 1, -64, 3, false, "A\nB"), "back of sign");
        Reader lines{sign.bytes};
        Check(lines.U64() == v763::Position(1, -64, 3) && lines.U8() == 0, "back face");
        Check(lines.String() == "A" && lines.String() == "B", "sign text");
        Check(lines.String().empty() && lines.String().empty() && lines.ok && !lines.Remaining(),
              "four lines");
    }

    void TestActions() {
        // Serialized by the 1.20.1 client for the same sequence and hand.
        Writer use;
        v763::WriteUseItem(use, true, 301);
        Check(use.bytes == Bytes{1, 0xad, 2}, "offhand use");

        Writer swap;
        v763::WriteAction(swap, 6, 0, 0, 0, 0, 0);
        Check(swap.bytes == Bytes{6, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, "swap hands");

        Writer dig;
        v763::WriteAction(dig, 0, -1, -64, 1, 1, 1);
        Check(dig.bytes == Bytes{0, 0xff, 0xff, 0xff, 0xc0, 0, 0, 0x1f, 0xc0, 1, 1}, "dig below zero");
    }

    void TestChatHistory() {
        v763::ChatHistory history;
        history.Track(Bytes(256, 1), true);
        history.Track(Bytes(256, 1), true);
        history.Track(Bytes(256, 2), false);
        history.Track(Bytes(256, 3), true);

        Writer update;
        history.WriteUpdate(update);
        Check(update.bytes == Bytes{3, 0, 0, 0x0a}, "reference chat acknowledgement");

        Writer unchanged;
        history.WriteUpdate(unchanged);
        Check(unchanged.bytes == Bytes{0, 0, 0, 0x0a}, "acknowledgement retained after offset reset");

        for (int i = 0; i < 65; ++i)
            Check(history.Track(Bytes(256, i), true) == (i == 64), "standalone acknowledgement threshold");

        Writer ack;
        history.WriteOffset(ack);
        Check(ack.bytes == Bytes{0x41}, "standalone chat acknowledgement");
    }

    void TestBlockStates() {
        Check(v763::CollisionState(95, 9 << 4) == (9 << 4) + 15, "flowing water depth");
        Check(v763::CollisionState(96, 11 << 4) == 11 << 4, "lava source");
        Check(v763::CollisionState(5779, 16) == (78 << 4) + 7, "eight snow layers");
        Check(v763::CollisionState(2874, 53 << 4) == (53 << 4) + 7, "north upper stairs");
        Check(v763::CollisionState(2953, 53 << 4) == 53 << 4, "east lower stairs");
        Check(v763::CollisionState(4661, 65 << 4) == (65 << 4) + 5, "east ladder");
        Check(v763::CollisionState(11021, 126 << 4) == (126 << 4) + 8, "top slab");
        Check(v763::CollisionState(11026, 126 << 4) == 125 << 4, "double slab");
        Check(v763::CollisionState(1, 16) == 16, "ordinary full block");
    }

    void TestTeams() {
        Writer packet;
        packet.String("blue");
        packet.U8(0);
        packet.String(R"({"text":"Blue"})");
        packet.U8(3);
        packet.String("always");
        packet.String("never");
        packet.Var(9);
        packet.String(R"({"text":"["})");
        packet.String(R"({"text":"]"})");
        packet.Var(1);
        packet.String("Perlin");

        TeamUpdate team;
        Reader input{packet.bytes};
        Check(v763::ReadTeamUpdate(input, team), "team creation");
        Check(team.display == "Blue" && team.color == 9, "team display");
        Check(team.prefix == "[" && team.suffix == "]", "team formatting");
        Check(team.members.size() == 1 && team.members[0] == "Perlin", "team membership");

        packet.bytes.pop_back();
        Reader partial{packet.bytes};
        Check(!v763::ReadTeamUpdate(partial, team), "truncated team");
    }

    void TestInventory() {
        Inventory inventory;
        Check(inventory.Size() == 45 && !inventory.At(45), "legacy player inventory");

        inventory.offhand.emplace();
        std::vector<Slot> slots(46);
        slots[45] = MakeStack(1, 3, 0);
        slots[36] = MakeStack(4, 2, 0);
        Check(inventory.SetAll(0, std::move(slots)), "modern player inventory");
        Check(inventory.Size() == 46 && inventory.At(45)->count == 3, "offhand wire slot");

        Check(inventory.SwapOffhand(36), "offhand hotbar swap");
        Check(inventory.At(45)->id == 4 && inventory.At(36)->id == 1, "swapped stacks");

        inventory.Open(2, {WindowKind::Chest, 27});
        Check(inventory.Size() == 63 && inventory.PlayerWire(45) == -1, "chest excludes offhand");
        Check(inventory.Set(-2, 40, MakeStack(2, 1, 0)), "direct offhand update");
        Check(inventory.SwapOffhand(0) && inventory.At(0)->id == 2, "offhand container swap");

        inventory.ResetPlayer();
        Check(inventory.Size() == 46 && Empty(*inventory.At(45)), "respawn retains layout");

        Check(v763::MenuLayout(5)->slots == 54, "double chest");
        Check(v763::MenuLayout(9)->type == "minecraft:furnace", "blast furnace");
        Check(v763::MenuLayout(15)->slots == 5, "hopper");
        Check(!v763::MenuLayout(999), "unknown menu");
        Check(v763::SoundName(1) == "minecraft:entity.allay.ambient_without_item", "sound registry");
    }

    void TestConnection(int port, const std::string& profile) {
        Connection connection;
        Check(connection.Open("127.0.0.1", port, "Perlin", {}, false, true, profile), "connect");
        bool received = false;
        bool confirmed = false;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);

        while (!confirmed && std::chrono::steady_clock::now() < deadline) {
            connection.Poll([&](uint32_t id, Reader& in) {
                if (id == 0x46)
                    return in.String() == "{}";

                if (id == 0x00) {
                    confirmed = received && !in.Remaining();
                    return confirmed;
                }

                if (id != 0x23)
                    return false;

                received = connection.Send(0x12, in.Raw(8));
                return received;
            });

            Check(connection.GetState() != Connection::State::Failed, connection.Error().c_str());
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }

        Check(confirmed, "keepalive timeout");
        Check(connection.UUID() == "00010203-0405-0607-0809-0a0b0c0d0e0f", "binary UUID");
    }
}

int main(int argc, char** argv) {
    std::string host;
    uint16_t port = 0;
    const auto address = Target("java://localhost", 2);

    Check(ProtocolIndex(address) == 2 && ParseTarget(address, host, port), "modern target");
    Check(host == "localhost" && port == 25565, "default port");
    Check(Target(address, 1) == "java://localhost", "legacy target");
    Check(v763::Position(-1, -64, 1) == 0xffffffc000001fc0ull, "packed position");
    Check(v763::BlockName(1) == "minecraft:stone", "registry lookup");

    const Bytes item{1, 1, 3, 10, 0, 0, 0};
    Reader in{item};
    Slot slot;
    Writer out;
    Check(v763::ReadItem(in, slot) && v763::WriteItem(out, slot) && out.bytes == item, "item round trip");

    TestMovement();
    TestRegistry();
    TestInventory();
    TestTeams();
    TestBlockStates();
    TestActions();
    TestScreens();
    TestMapAndCompletion();
    TestPrediction();
    TestChatHistory();
    TestSections();

    if (argc >= 2)
        TestConnection(std::stoi(argv[1]), argc == 3 ? argv[2] : "");
}
