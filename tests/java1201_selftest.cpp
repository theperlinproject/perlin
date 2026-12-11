#include "network/Java1201.hpp"
#include "network/JavaConnection.hpp"
#include "network/JavaTarget.hpp"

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
        Check(v763::Sections(in, 1, sections), "padded palette");
        Check(sections[0].cells[12] == 1 && sections[0].cells[11] == 0, "long boundary");
        Check(sections[0].biomes[63] == 4, "uniform biome");

        column.bytes.pop_back();
        Reader shortPacket{column.bytes};
        Check(!v763::Sections(shortPacket, 1, sections), "missing block entity count");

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
    TestSections();

    if (argc >= 2)
        TestConnection(std::stoi(argv[1]), argc == 3 ? argv[2] : "");
}
