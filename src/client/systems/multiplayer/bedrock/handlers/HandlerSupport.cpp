#include "util/Log.hpp"
#include "client/systems/multiplayer/bedrock/handlers/HandlerSupport.hpp"
#include "client/systems/resources/SkinLoader.hpp"
#include "util/JsonValue.hpp"

namespace perlin::handlers {
    using namespace proto;

    bool SaneWorldPos(float x, float y, float z) {
        // A finite simulation envelope for Perlin. These world-state packets
        // do not share MovePlayer's native packet validator.
        return movement::ValidPlayerPosition(x, y, z);
    }

    bool SanePlayerMove(const MovePlayerPacket& packet) {
        if (!movement::ValidPlayerPosition(packet.position.x, packet.position.y, packet.position.z) ||
            !std::isfinite(packet.pitch) || !std::isfinite(packet.yaw) || !std::isfinite(packet.headYaw) ||
            std::fabs(packet.headYaw) > movement::kPositionLimit)
            return false;
        switch (packet.mode) {
        case MovePlayerPacketMode::Normal:
        case MovePlayerPacketMode::Reset:
        case MovePlayerPacketMode::Rotation:
            return !packet.teleport.has_value();
        case MovePlayerPacketMode::Teleport:
            return packet.teleport.has_value();
        default:
            return false;
        }
    }

    std::string UuidKey(const Uuid& u) {
        static const char* hex = "0123456789abcdef";
        std::string s;
        for (uint8_t b : u.bytes) {
            s += hex[b >> 4];
            s += hex[b & 15];
        }
        return s;
    }

    bool MetaNumber(const MetadataDictionaryEntry& m, double& out) {
        if (const auto* v = std::get_if<1>(&m.value)) {
            out = static_cast<double>(*v);
            return true;
        }
        if (const auto* v = std::get_if<2>(&m.value)) {
            out = static_cast<double>(*v);
            return true;
        }
        if (const auto* v = std::get_if<3>(&m.value)) {
            out = static_cast<double>(*v);
            return true;
        }
        if (const auto* inner = std::get_if<4>(&m.value)) {
            if (const auto* v = std::get_if<1>(inner)) {
                out = *v;
                return true;
            }
            if (const auto* v = std::get_if<2>(inner)) {
                out = *v;
                return true;
            }
            if (const auto* v = std::get_if<3>(inner)) {
                out = *v;
                return true;
            }
            if (const auto* v = std::get_if<4>(inner)) {
                out = *v;
                return true;
            }
            if (const auto* v = std::get_if<8>(inner)) {
                out = static_cast<double>(*v);
                return true;
            }
        }
        return false;
    }

    bool MetaInt(const MetadataDictionaryEntry& m, int64_t& out) {
        const auto take = [&](const auto& v) {
            out = static_cast<int64_t>(v);
            return true;
        };
        if (const auto* v = std::get_if<1>(&m.value))
            return take(*v);
        if (const auto* v = std::get_if<2>(&m.value))
            return take(*v);
        if (const auto* v = std::get_if<3>(&m.value))
            return take(*v);
        if (const auto* inner = std::get_if<4>(&m.value)) {
            if (const auto* v = std::get_if<1>(inner))
                return take(*v);
            if (const auto* v = std::get_if<2>(inner))
                return take(*v);
            if (const auto* v = std::get_if<3>(inner))
                return take(*v);
            if (const auto* v = std::get_if<4>(inner))
                return take(*v);
            if (const auto* v = std::get_if<8>(inner))
                return take(*v);
        }
        return false;
    }

    void ApplyMetadata(entity::EntityTracker& tracker, uint64_t rid,
                       const std::vector<MetadataDictionaryEntry>& metadata, bool playerSpawn) {
        std::optional<int> variant, mark, color;
        float boxWidth = -1.0f, boxHeight = -1.0f;
        static const bool debugTags = std::getenv("PERLIN_DEBUG_NAMETAGS") != nullptr;
        for (const MetadataDictionaryEntry& m : metadata) {
            if (m.key == MetadataDictionaryEntryKey::ScoreTag) {
                if (const auto* inner = std::get_if<4>(&m.value))
                    if (const auto* text = std::get_if<5>(inner))
                        tracker.SetScoreTag(rid, *text);
                continue;
            }
            if (m.key == MetadataDictionaryEntryKey::Nametag) {
                if (const auto* inner = std::get_if<4>(&m.value))
                    if (const auto* str = std::get_if<5>(inner)) {
                        // AddPlayer has a separate username; an empty initial override is not a removal.
                        if (!entity::AcceptNameTagUpdate(*str, playerSpawn))
                            continue;
                        tracker.SetNameTag(rid, *str);
                        if (debugTags) {
                            std::string flat = *str;
                            for (char& c : flat)
                                if (c == '\n')
                                    c = '|';
                            Log("nametag", "set rid={} text={}", rid, flat);
                        }
                    }
                continue;
            }
            if (m.key == MetadataDictionaryEntryKey::AlwaysShowNametag) {
                int64_t value = 0;
                if (m.type == MetadataDictionaryEntryType::Byte && MetaInt(m, value))
                    if (const auto show = entity::DecodeAlwaysShowName(value); show.has_value())
                        tracker.SetAlwaysShowNameTag(rid, *show);
                continue;
            }
            double n = 0;
            if (!MetaNumber(m, n))
                continue;
            switch (m.key) {
            case MetadataDictionaryEntryKey::Flags: {
                int64_t bits = 0;
                tracker.SetFlags(rid, MetaInt(m, bits) ? static_cast<uint64_t>(bits)
                                                       : static_cast<uint64_t>(static_cast<int64_t>(n)));
                break;
            }
            case MetadataDictionaryEntryKey::FlagsExtended: {
                int64_t bits = 0;
                const uint64_t ext = MetaInt(m, bits) ? static_cast<uint64_t>(bits)
                                                      : static_cast<uint64_t>(static_cast<int64_t>(n));
                tracker.SetFlagsExtended(rid, ext);
                tracker.SetCrawling(rid, ((ext >> 50) & 1ull) != 0);
                tracker.SetSleeping(rid, ((ext >> 12) & 1ull) != 0);
                break;
            }
            case MetadataDictionaryEntryKey::PlayerFlags:
                tracker.SetSleeping(rid, (static_cast<int64_t>(n) & 2) != 0, true);
                break;
            case MetadataDictionaryEntryKey::Scale:
                tracker.SetScale(rid, static_cast<float>(n));
                break;
            case MetadataDictionaryEntryKey::BoundingboxWidth:
                boxWidth = static_cast<float>(n);
                break;
            case MetadataDictionaryEntryKey::BoundingboxHeight:
                boxHeight = static_cast<float>(n);
                break;
            case MetadataDictionaryEntryKey::FuseLength:
                tracker.SetFuseLength(rid, static_cast<int>(std::clamp(n, 0.0, 72000.0)));
                break;
            case MetadataDictionaryEntryKey::Variant:
                variant = static_cast<int>(n);
                break;
            case MetadataDictionaryEntryKey::ExperienceValue: {
                const int xp = static_cast<int>(n);
                static constexpr int kSteps[] = {2477, 1237, 617, 307, 149, 73, 37, 17, 7, 3};
                int icon = 0;
                for (size_t i = 0; i < std::size(kSteps); i++)
                    if (xp >= kSteps[i]) {
                        icon = 10 - static_cast<int>(i);
                        break;
                    }
                variant = icon;
                break;
            }
            case MetadataDictionaryEntryKey::MarkVariant:
                mark = static_cast<int>(n);
                break;
            case MetadataDictionaryEntryKey::Color:
                color = static_cast<int>(n);
                break;
            case MetadataDictionaryEntryKey::TargetEid: {
                int64_t target = 0;
                if (MetaInt(m, target))
                    tracker.SetTarget(rid, target);
                break;
            }
            case MetadataDictionaryEntryKey::OwnerEid: {
                int64_t owner = 0;
                if (MetaInt(m, owner))
                    tracker.SetOwner(rid, owner);
                break;
            }
            default:
                break;
            }
        }
        const auto clamp = [](std::optional<int> v) {
            return v ? std::optional<int>(std::max(*v, 0)) : v;
        };
        if (variant || mark || color)
            tracker.SetVariant(rid, clamp(variant), clamp(mark), clamp(color));

        if (boxWidth >= 0.0f || boxHeight >= 0.0f)
            tracker.SetBoundingBox(rid, boxWidth, boxHeight);
    }

    uint64_t MetaFlags(const std::vector<MetadataDictionaryEntry>& metadata) {
        for (const MetadataDictionaryEntry& m : metadata) {
            int64_t bits = 0;
            if (m.key == MetadataDictionaryEntryKey::Flags && MetaInt(m, bits))
                return static_cast<uint64_t>(bits);
        }
        return 0;
    }

    std::shared_ptr<const entity::SkinData> ConvertSkin(const Skin& s) {
        auto out = std::make_shared<entity::SkinData>();
        out->persona = s.persona;
        out->skinId = s.skinId;
        out->skinWidth = s.skinData.width;
        out->skinHeight = s.skinData.height;
        out->skinRgba = s.skinData.data;
        if (out->skinWidth <= 0 || out->skinHeight <= 0 || out->skinWidth > 2048 || out->skinHeight > 2048 ||
            static_cast<size_t>(out->skinWidth) * static_cast<size_t>(out->skinHeight) * 4 !=
                out->skinRgba.size()) {
            out->skinWidth = out->skinHeight = 0;
            out->skinRgba.clear();
        }
        out->capeWidth = s.capeData.width;
        out->capeHeight = s.capeData.height;
        out->capeRgba = s.capeData.data;
        if (out->capeWidth <= 0 || out->capeHeight <= 0 || out->capeWidth > 2048 || out->capeHeight > 2048 ||
            static_cast<size_t>(out->capeWidth) * static_cast<size_t>(out->capeHeight) * 4 !=
                out->capeRgba.size()) {
            out->capeWidth = out->capeHeight = 0;
            out->capeRgba.clear();
        }
        out->slim = s.armSize == SkinArmSize::Slim;
        json::Value patch;
        std::string patchError;
        const bool patchParsed = json::Value::Parse(s.skinResourcePack, patch, patchError);
        std::string patchGeometry;
        if (const json::Value* geometry = patchParsed ? patch.Find("geometry") : nullptr)
            if (const json::Value* name = geometry->Find("default"))
                patchGeometry = name->StringOr("");
        out->slim = out->slim || patchGeometry == "geometry.humanoid.customSlim";
        out->geometryName = patchGeometry;
        if (!s.geometryData.empty() && s.geometryData.contains("geometry")) {
            out->geometryJson = s.geometryData;
            if (out->geometryName.empty())
                out->geometryName = out->slim ? "geometry.humanoid.customSlim" : "geometry.humanoid.custom";
        }
        if (!s.persona) {
            const bool custom = !patchGeometry.empty() && patchGeometry != "geometry.humanoid.custom" &&
                                patchGeometry != "geometry.humanoid.customSlim";
            if (!custom && out->skinWidth == 64 && out->skinHeight == 32) {
                out->skinRgba = UpgradeLegacySkin(out->skinRgba);
                out->skinHeight = 64;
                out->legacyUpgraded = true;
            }
            ValidateSkinAlpha(out->skinRgba, out->skinWidth, out->skinHeight, custom);
        }
        return out;
    }

    bool EqualsIgnoreCase(const std::string& a, std::string_view b) {
        if (a.size() != b.size())
            return false;
        for (size_t i = 0; i < a.size(); i++)
            if (std::tolower(static_cast<unsigned char>(a[i])) !=
                std::tolower(static_cast<unsigned char>(b[i])))
                return false;
        return true;
    }
}
