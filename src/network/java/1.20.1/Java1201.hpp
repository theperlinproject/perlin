#pragma once
#include "network/java/JavaEntityMetadata.hpp"
#include "network/java/JavaChunks.hpp"
#include "network/java/JavaMovement.hpp"
#include "network/java/JavaTeams.hpp"
#include "util/JsonValue.hpp"

#include <map>
#include <optional>
#include <unordered_map>

namespace perlin::java {
    struct Trade;
    struct MapPatch;
    struct RichChat;
}

namespace perlin::java::v763 {
    std::optional<uint32_t> Movement(MovementEncoder& encoder, const PositionLook& pose, bool ground,
                                     bool previousGround, Writer& out);

    void WritePaddles(Writer& out, const std::array<bool, 2>& paddles);
    void WriteVehicle(Writer& out, const PositionLook& vehicle);
    void WritePlayerPose(Writer& out, const PositionLook& pose, bool ground);

    struct VerifiedBlock {
        uint16_t local = 0;
        uint16_t raw = 0;
        uint16_t wireState = UINT16_MAX;
    };

    using BlockLocation = std::array<int, 3>;

    struct BlockCorrection {
        BlockLocation position;
        VerifiedBlock block;
        std::array<double, 3> playerPosition;
    };

    class BlockPredictions {
    public:
        void Predict(const BlockLocation& position, uint32_t sequence, VerifiedBlock original,
                     const std::array<double, 3>& playerPosition);
        bool Update(const BlockLocation& position, VerifiedBlock block);
        std::vector<BlockCorrection> Acknowledge(uint32_t sequence);
        void Forget(int chunkX, int chunkZ);

    private:
        struct Pending {
            uint32_t sequence;
            VerifiedBlock block;
            std::array<double, 3> playerPosition;
        };

        std::map<BlockLocation, Pending> pending;
    };

    class ChatHistory {
    public:
        bool Track(std::span<const uint8_t> signature, bool visible);
        void WriteOffset(Writer& out) const;
        void CommitOffset();
        std::vector<Bytes> Seen() const;
        Bytes Unpack(Reader& in) const;
        void Remember(const std::vector<Bytes>& seen, const Bytes& signature);
        void Ignore(const Bytes& signature);
        void WriteUpdate(Writer& out) const;
        void CommitUpdate();

    private:
        Bytes previous;
        std::array<Bytes, 20> window;
        std::array<Bytes, 128> cache;
        uint32_t offset = 0;
        uint32_t acknowledged = 0;
        size_t pending = 0;
    };

    void WriteUseItem(Writer& out, bool offhand, uint32_t sequence);
    void WriteAction(Writer& out, uint8_t action, int x, int y, int z, uint8_t face, uint32_t sequence);

    uint32_t BlockIdForState(uint32_t state);
    std::string_view BlockName(uint32_t state);
    uint16_t CollisionState(uint32_t state, uint16_t base);

    struct SlabPlacement {
        uint16_t state;
        bool atClick;
    };

    std::optional<SlabPlacement> PlaceSlab(std::string_view item, uint16_t clicked, uint16_t adjacent,
                                           int face, double height, bool replaceClicked);
    std::string_view EntityName(uint32_t id);
    std::string_view BannerPatternName(uint32_t id);
    std::string_view SoundName(uint32_t id);

    struct Menu {
        std::string_view type;
        uint8_t slots;
    };

    std::optional<Menu> MenuLayout(uint32_t id);

    std::string_view ItemName(int id);
    int ItemId(std::string_view name);
    Slot ItemStack(int id, int count);
    bool ReadMap(Reader& in, MapPatch& patch, bool& iconsChanged);
    bool ReadSuggestions(Reader& in, std::string_view request, std::vector<std::string>& values);
    bool ReadOffers(Reader& in, std::vector<Trade>& offers);
    bool WriteSign(Writer& out, int x, int y, int z, bool front, std::string_view text);
    bool ReadTeamUpdate(Reader& in, TeamUpdate& update);
    bool MetadataFields(Reader& in, std::vector<Metadata>& fields, std::string_view entity = {});
    bool ReadItem(Reader& in, Slot& item);
    bool WriteItem(Writer& out, const Slot& item);
    uint64_t Position(int x, int y, int z);
    int Signed(uint64_t n, int bits);
    uint64_t VarLong(Reader& in);

    struct Dimension {
        int bottom = 0, sections = 0;
        bool sky = false;
        bool ultraWarm = false;
    };
    using Dimensions = std::unordered_map<std::string, Dimension>;
    using Biomes = std::unordered_map<uint16_t, std::string>;

    enum class ChatParameter { Sender, Target, Content };

    struct ChatType {
        std::string translation;
        std::vector<ChatParameter> parameters;
        json::Value style;
    };

    using ChatTypes = std::unordered_map<uint32_t, ChatType>;

    struct TrimRegistry {
        std::unordered_map<std::string, std::string> patterns;
        std::unordered_map<std::string, std::string> materials;
    };

    bool Registry(Reader& in, Dimensions& dimensions, Biomes& biomes, ChatTypes& chatTypes,
                  TrimRegistry* trims = nullptr);
    bool ReadChatLine(Reader& in, const ChatTypes& chatTypes, std::optional<std::string_view> signedText,
                      RichChat& line, bool& visible);

    struct Section {
        std::array<uint16_t, 4096> cells;
        std::array<uint16_t, 64> biomes;
    };

    struct BlockEntityUpdate {
        int x = 0, y = 0, z = 0;
        json::Value data;
    };

    bool ReadBlockEntity(Reader& in, BlockEntityUpdate& update);
    bool BiomeSections(Reader& in, int count, std::vector<std::array<uint16_t, 64>>& result);
    bool Sections(Reader& in, int count, std::vector<Section>& result,
                  std::vector<BlockEntityUpdate>& updates);

    struct Light {
        uint64_t mask[4]{};
        std::span<const uint8_t> data[2][26]{};
        bool Read(Reader& in, int count);
    };
}
