#pragma once

#include "network/java/1.12.2/Java1122Wire.hpp"
#include "network/java/JavaEntityMetadata.hpp"
#include "network/java/JavaWire.hpp"

namespace perlin {
    class GameSession;
}

namespace perlin::java {
    class PlayPackets {
    public:
        bool Send(uint32_t id, const java::Writer& packet);
        bool Send1122(const java::v1122::Packet& packet);
        bool Handle(uint32_t id, java::Reader& packet);

    private:
        friend class perlin::GameSession;
        explicit PlayPackets(GameSession& game);
        bool Decode(uint32_t id, java::Reader& packet);
        bool DecodePlayer(uint32_t id, java::Reader& in);
        bool DecodeEntities(uint32_t id, java::Reader& in);
        bool DecodeWorld(uint32_t id, java::Reader& in);
        bool DecodeInterface(uint32_t id, java::Reader& in);
        bool JoinWorld(uint32_t eid, uint8_t mode, int dim, int difficulty, bool flat);
        bool RespawnWorld(uint8_t mode, int dim, int difficulty, bool flat, bool dimensionChanged);
        bool Decode1201(uint32_t id, java::Reader& in);
        bool DecodePlayState(uint32_t id, java::Reader& in);
        bool DecodeWorldEvent(uint32_t id, java::Reader& in);
        bool ReadPlayerChat(java::Reader& in);
        bool ReadWorld1201(java::Reader& in, bool respawn);
        bool ReadColumn1201(java::Reader& in, bool full);
        bool ReadBiomes1201(java::Reader& in);
        void ApplyBiomes(int x, int z, int y, const std::array<uint16_t, 64>& samples);
        bool Send1201(uint32_t id, const java::Writer& packet);
        bool Decode1122(uint32_t id, java::Reader& packet);
        bool ReadEntityMetadata(java::Reader& in, uint64_t eid, std::string_view type, bool player,
                                bool living, std::vector<java::Metadata>& out);

        GameSession& game;
    };
}
