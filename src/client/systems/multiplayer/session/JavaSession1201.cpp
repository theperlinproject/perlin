#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/session/JavaSessionInternal.hpp"

#include <cmath>

namespace perlin {
    namespace {
        bool ReadPlayerChat(java::Reader& in, java::RichChat& line) {
            in.Raw(16);
            in.Var();
            if (in.U8())
                in.Raw(256);

            auto content = in.String(256 * 4);
            in.U64();
            in.U64();

            const auto previous = in.Var();
            if (previous > 20)
                return false;

            for (uint32_t i = 0; i < previous; ++i) {
                if (in.Var() == 0)
                    in.Raw(256);
            }

            if (in.U8())
                content = java::ChatText(in.String());

            const auto filter = in.Var();
            if (filter == 2) {
                const auto words = in.Var();
                if (words > in.Remaining() / 8)
                    return false;

                in.Raw(words * 8);
            }

            in.Var();
            const auto sender = java::ChatText(in.String());
            if (in.U8())
                in.String();

            // Suppress filtered messages when we cannot render their exact mask.
            if (filter == 0)
                line.text = "<" + sender + "> " + content;

            return in.ok && !in.Remaining();
        }

        float Rotation(uint8_t value) {
            return value * (360.f / 256.f);
        }
    }

    bool GameSession::DecodeJava1201(uint32_t id, java::Reader& in) {
        namespace modern = java::v763;

        switch (id) {
        case 0x28:
            return Java1201World(in, false);

        case 0x41:
            return Java1201World(in, true);

        case 0x24:
        case 0x27:
            return Java1201Column(in, id == 0x24);

        case 0x1e: {
            const int x = int32_t(in.U32());
            const int z = int32_t(in.U32());
            if (!in.ok || !java_session_detail::SaneColumn(x, z))
                return false;

            netLevel.RemoveChunk(x, z);
            blockEntities.RemoveChunk(x, z);
            return true;
        }

        case 0x23:
        case 0x32: {
            auto body = in.Raw(id == 0x23 ? 8 : 4);
            return in.ok && !in.Remaining() && javaConnection->Send(id == 0x23 ? 0x12 : 0x20, body);
        }

        case 0x3c: {
            java::Reader correction{in.Raw(33)};
            java::Writer ack;
            ack.Var(in.Var());

            if (!in.ok || in.Remaining() || !javaJoined)
                return false;

            return javaConnection->Send(0x00, ack.bytes) && DecodeJavaPacket(0x08, correction);
        }

        case 0x0a:
        case 0x43: {
            const auto position = in.U64();
            const bool section = id == 0x43;
            const auto count = section ? in.Var() : 1;
            if (count > 4096)
                return false;

            for (uint32_t i = 0; i < count; ++i) {
                const auto change = section ? modern::VarLong(in) : in.Var();
                const auto stateId = section ? change >> 12 : change;
                if (!in.ok || stateId > UINT16_MAX || modern::BlockName(stateId).empty())
                    return false;

                const int x = section ? modern::Signed(position >> 42, 22) * 16 + int(change >> 8 & 15)
                                      : modern::Signed(position >> 38, 26);
                const int y = section ? modern::Signed(position, 20) * 16 + int(change & 15)
                                      : modern::Signed(position, 12);
                const int z = section ? modern::Signed(position >> 20, 22) * 16 + int(change >> 4 & 15)
                                      : modern::Signed(position >> 12, 26);

                const auto [local, raw] = Java1201Block(stateId);
                netLevel.SetJavaBlock(x, y, z, local, raw);
            }

            return true;
        }

        case 0x01: {
            const auto eid = in.Var();
            in.Raw(16);
            const auto type = modern::EntityName(in.Var());
            glm::dvec3 position{in.F64(), in.F64(), in.F64()};
            const auto pitch = Rotation(in.U8());
            const auto yaw = Rotation(in.U8());
            const auto head = Rotation(in.U8());
            in.Var();
            glm::dvec3 velocity{java::WireVelocity(in.U16()), java::WireVelocity(in.U16()),
                                java::WireVelocity(in.U16())};

            if (!in.ok || type.empty() || !java::ValidPositionLook({{position.x, position.y, position.z}}))
                return false;

            entities.AddEntity(eid, eid, std::string(type), position, pitch, yaw, head, 0, 1, 0, 0, 0, true);
            entities.SetMotion(eid, velocity);
            return true;
        }

        case 0x68: {
            const auto eid = in.Var();
            glm::dvec3 position{in.F64(), in.F64(), in.F64()};
            const auto yaw = Rotation(in.U8());
            const auto pitch = Rotation(in.U8());
            const bool ground = in.U8() != 0;

            if (!in.ok || !java::ValidPositionLook({{position.x, position.y, position.z}}))
                return false;

            entities.MoveJava(eid, position, false, true, yaw, pitch, ground);
            return true;
        }

        case 0x0c: {
            const auto difficulty = in.U8();
            in.U8();
            if (!in.ok)
                return false;

            std::lock_guard lock(worldMutex);
            world.difficulty = difficulty;
            return true;
        }

        case 0x35: {
            java::RichChat line;
            if (!ReadPlayerChat(in, line))
                return false;

            if (!line.text.empty())
                PushJavaChat(std::move(line));

            return true;
        }

        case 0x46:
        case 0x64: {
            auto line = java::ReadRichChat(in.String());
            const bool overlay = id == 0x46 || in.U8();
            if (!in.ok)
                return false;

            if (overlay) {
                std::lock_guard lock(statusMutex);
                titleText.SetAction(line.text, TitleText::Clock::now());
            } else {
                PushJavaChat(std::move(line));
            }

            return true;
        }

        case 0x30: {
            const auto window = in.Var();
            const auto menu = in.Var();
            auto title = in.String();
            if (!in.ok || window > 255)
                return false;

            java::Writer open;
            open.U8(window);
            if (menu <= 5) {
                open.String("minecraft:chest");
                open.String(title);
                open.U8((menu + 1) * 9);
            } else if (modern::MenuName(menu) == "minecraft:crafting") {
                open.String("minecraft:crafting_table");
                open.String(title);
                open.U8(0);
            } else {
                java::Writer close;
                close.U8(window);
                return javaConnection->Send(0x0c, close.bytes);
            }

            java::Reader common{open.bytes};
            return JavaWindowPacket(0x2d, common);
        }

        case 0x39: {
            java::Writer remove;
            remove.Var(4);
            remove.Raw(in.Raw(in.Remaining()));

            java::Reader common{remove.bytes};
            return DecodeJavaPacket(0x38, common) && !common.Remaining();
        }

        case 0x3a: {
            const auto actions = in.U8();
            const auto count = in.Var();
            if ((actions & 0xc0) || count > in.Remaining() / 16)
                return false;

            for (uint32_t i = 0; i < count; ++i) {
                const auto uuid = in.Raw(16);
                const auto start = in.at;

                if (actions & 1) {
                    in.String(64);
                    const auto properties = in.Var();
                    if (properties > in.Remaining() / 3)
                        return false;

                    for (uint32_t property = 0; property < properties; ++property) {
                        in.String();
                        in.String();
                        if (in.U8())
                            in.String();
                    }
                }

                const auto profile = in.data.subspan(start, in.at - start);

                if ((actions & 2) && in.U8()) {
                    in.Raw(16);
                    in.U64();
                    in.Array(8192);
                    in.Array(8192);
                }

                const auto mode = actions & 4 ? in.Var() : 0;
                if (actions & 8)
                    in.U8();

                const auto latency = actions & 16 ? in.Var() : 0;
                const auto displayStart = in.at;
                if ((actions & 32) && in.U8())
                    in.String();

                if (!in.ok)
                    return false;

                const auto display = in.data.subspan(displayStart, in.at - displayStart);

                // Feed individual changes into the common tab list and skin cache.
                for (int action = 0; action < 4; ++action) {
                    constexpr int flags[] = {1, 4, 16, 32};
                    if (!(actions & flags[action]))
                        continue;

                    java::Writer entry;
                    entry.Var(action);
                    entry.Var(1);
                    entry.Raw(uuid);

                    if (action == 0)
                        entry.Raw(profile);
                    if (action == 0 || action == 1)
                        entry.Var(mode);
                    if (action == 0 || action == 2)
                        entry.Var(latency);
                    if (action == 0 || action == 3) {
                        if (display.empty())
                            entry.U8(0);
                        else
                            entry.Raw(display);
                    }

                    java::Reader common{entry.bytes};
                    if (!DecodeJavaPacket(0x38, common))
                        return false;

                    if (action == 0)
                        break;
                }
            }

            return true;
        }

        case 0x52: {
            const auto eid = in.Var();
            std::vector<java::Metadata> fields;

            if (!modern::MetadataFields(in, fields))
                return false;

            ApplyJavaMetadata(eid, fields);
            return true;
        }

        case 0x55: {
            const auto eid = in.Var();
            bool more;
            do {
                const auto header = in.U8();
                more = (header & 0x80) != 0;
                const auto slot = header & 0x7f;
                java::Slot item;
                if (!modern::ReadItem(in, item))
                    return false;

                auto view = JavaItemView(item);
                if (slot == 0)
                    entities.SetHeld(eid, view.name, view.damage);
                else if (slot >= 2 && slot <= 5)
                    entities.SetArmor(eid, 5 - slot, view.name, view.color, view.enchanted);
            } while (more);

            return true;
        }

        case 0x40: {
            in.String();
            in.String();
            in.U8();
            if (in.U8())
                in.String();

            java::Writer decline;
            decline.Var(1);
            return in.ok && javaConnection->Send(0x24, decline.bytes);
        }

        // These payloads share a session handler with protocol 47.
        case 0x03:
            return DecodeJavaPacket(0x0c, in);
        case 0x04:
            return DecodeJavaPacket(0x0b, in);
        case 0x11:
            return JavaWindowPacket(0x2e, in);
        case 0x12:
            return JavaWindowPacket(0x30, in);
        case 0x13:
            return JavaWindowPacket(0x31, in);
        case 0x14:
            return JavaWindowPacket(0x2f, in);
        case 0x1a:
            return DecodeJavaPacket(0x40, in);
        case 0x1f:
            return DecodeJavaPacket(0x2b, in);
        case 0x2b:
            return DecodeJavaPacket(0x15, in);
        case 0x2c:
            return DecodeJavaPacket(0x17, in);
        case 0x2d:
            return DecodeJavaPacket(0x16, in);
        case 0x34:
            return DecodeJavaPacket(0x39, in);
        case 0x3e:
            return DecodeJavaPacket(0x13, in);
        case 0x42:
            return DecodeJavaPacket(0x19, in);
        case 0x4c:
            return DecodeJavaPacket(0x43, in);
        case 0x4d:
            return DecodeJavaPacket(0x09, in);
        case 0x54:
            return DecodeJavaPacket(0x12, in);
        case 0x56:
            return DecodeJavaPacket(0x1f, in);
        case 0x57:
            return DecodeJavaPacket(0x06, in);
        case 0x5e:
            return DecodeJavaPacket(0x03, in);
        case 0x65:
            return DecodeJavaPacket(0x47, in);

        default:
            // Skip unimplemented, registered play packets within their own frame.
            in.Raw(in.Remaining());
            return in.ok;
        }
    }
}
