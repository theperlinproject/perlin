#include "util/Log.hpp"
#include "client/systems/multiplayer/bedrock/handlers/HandlerSupport.hpp"
#include "client/systems/attachable/Geometry.hpp"
#include "client/systems/resources/SkinLoader.hpp"
#include "client/systems/particle/Firework.hpp"
#include "util/JsonValue.hpp"
#include "util/Nbt.hpp"

namespace perlin::handlers {
    using namespace proto;

    namespace {
        // The generated name of this number belongs to another value.
        constexpr auto kNameTagDistance = static_cast<MetadataDictionaryEntryKey>(140);
    }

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

    bool IsSpectator(const GameSession& game, GameMode mode) {
        if (mode == GameMode::Fallback)
            mode = static_cast<GameMode>(game.World().Settings().worldGameMode);
        return mode == GameMode::Spectator || mode == GameMode::SurvivalSpectator ||
               mode == GameMode::CreativeSpectator;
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

    std::optional<std::array<float, 3>> MetaRiderSeat(const MetadataDictionaryEntry& m) {
        if (m.key != MetadataDictionaryEntryKey::RiderSeatPosition ||
            m.type != MetadataDictionaryEntryType::Vec3F)
            return std::nullopt;
        const auto* inner = std::get_if<4>(&m.value);
        const auto* seat = inner ? std::get_if<Vec3F>(inner) : nullptr;
        if (seat && SaneWorldPos(seat->x, seat->y, seat->z))
            return std::array{seat->x, seat->y, seat->z};
        return std::nullopt;
    }

    bool MetaRiderRotation(const MetadataDictionaryEntry& m, entity::BedrockRiderRotation& rotation) {
        if (m.key == MetadataDictionaryEntryKey::RiderRotationLocked) {
            int64_t value = 0;
            if (m.type == MetadataDictionaryEntryType::Byte && MetaInt(m, value))
                rotation.locked = value != 0;
            return true;
        }
        const auto key = m.key;
        if (key != MetadataDictionaryEntryKey::RiderMaxRotation &&
            key != MetadataDictionaryEntryKey::RiderSeatRotationOffset)
            return false;
        double value = 0;
        if (m.type == MetadataDictionaryEntryType::Float && MetaNumber(m, value) && std::isfinite(value)) {
            auto& field = key == MetadataDictionaryEntryKey::RiderMaxRotation ? rotation.maxAngle
                                                                              : rotation.seatYawOffset;
            field = static_cast<float>(value);
        }
        return true;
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

    std::optional<glm::ivec3> MetaBedPosition(const MetadataDictionaryEntry& m) {
        if (m.key != MetadataDictionaryEntryKey::PlayerBedPosition ||
            m.type != MetadataDictionaryEntryType::Vec3I)
            return std::nullopt;
        const auto* inner = std::get_if<4>(&m.value);
        const auto* pos = inner ? std::get_if<Vec3I>(inner) : nullptr;
        if (pos &&
            SaneWorldPos(static_cast<float>(pos->x), static_cast<float>(pos->y), static_cast<float>(pos->z)))
            return glm::ivec3(pos->x, pos->y, pos->z);
        return std::nullopt;
    }

    void ApplyMetadata(entity::EntityTracker& tracker, uint64_t rid,
                       const std::vector<MetadataDictionaryEntry>& metadata) {
        std::optional<int> variant, mark, color;
        std::optional<int> hitTicks, hitDirection, integrity;
        std::optional<bool> actorAsleep, playerAsleep;
        std::optional<glm::ivec3> bedPosition;
        float boxWidth = -1.0f, boxHeight = -1.0f;
        static const bool debugTags = std::getenv("PERLIN_DEBUG_NAMETAGS") != nullptr;
        entity::BedrockRiderRotation ridingRotation;
        for (const MetadataDictionaryEntry& m : metadata) {
            if (MetaRiderRotation(m, ridingRotation))
                continue;
            if (const auto seat = MetaRiderSeat(m)) {
                tracker.SetRiderSeatOffset(rid, *seat);
                continue;
            }
            if (m.key == MetadataDictionaryEntryKey::ScoreTag) {
                if (const auto* inner = std::get_if<4>(&m.value))
                    if (const auto* text = std::get_if<5>(inner))
                        tracker.SetScoreTag(rid, *text);
                continue;
            }
            if (m.key == MetadataDictionaryEntryKey::Nametag) {
                if (const auto* inner = std::get_if<4>(&m.value))
                    if (const auto* str = std::get_if<5>(inner)) {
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
            if (m.key == kNameTagDistance && m.type == MetadataDictionaryEntryType::Float) {
                double blocks = 0;
                if (MetaNumber(m, blocks) && std::isfinite(blocks))
                    tracker.SetNameTagDistance(rid, static_cast<float>(blocks));
                continue;
            }
            if (m.key == MetadataDictionaryEntryKey::BlockTarget &&
                m.type == MetadataDictionaryEntryType::Vec3I) {
                const auto* value = std::get_if<4>(&m.value);
                if (const auto* pos = value ? std::get_if<Vec3I>(value) : nullptr)
                    tracker.SetCrystalBeam(rid, glm::ivec3(pos->x, pos->y, pos->z));
                continue;
            }
            if (const auto bed = MetaBedPosition(m)) {
                bedPosition = bed;
                continue;
            }
            if (m.key == MetadataDictionaryEntryKey::MinecartDisplayBlock &&
                m.type == MetadataDictionaryEntryType::Compound) {
                const auto* inner = std::get_if<4>(&m.value);
                const auto* rocket = inner ? std::get_if<6>(inner) : nullptr;
                nbt::Value root;
                if (rocket && nbt::Read(rocket->bytes, nbt::Encoding::Network, root))
                    tracker.SetFireworkBlasts(rid, std::make_shared<std::vector<particle::FireworkBlast>>(
                                                       particle::ReadFireworkBlasts(root)));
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
                actorAsleep = (ext & FlagsMetadataFlags2::Sleeping) != 0;
                break;
            }
            case MetadataDictionaryEntryKey::PlayerFlags:
                playerAsleep = (static_cast<int64_t>(n) & 2) != 0;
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
                tracker.SetFuseLength(rid, static_cast<int>(std::clamp(n, -1.0, 72000.0)));
                break;
            case MetadataDictionaryEntryKey::ChargeAmount:
                tracker.SetChargeAmount(rid, static_cast<int>(n));
                break;
            case MetadataDictionaryEntryKey::LimitedLife:
                tracker.SetLimitedLife(rid, static_cast<int>(n));
                break;
            case MetadataDictionaryEntryKey::ShulkerPeekId:
                tracker.SetShulkerPeek(rid, static_cast<int>(n));
                break;
            case MetadataDictionaryEntryKey::ShulkerAttachFace:
                tracker.SetShulkerFace(rid, static_cast<int>(n));
                break;
            case MetadataDictionaryEntryKey::WitherInvulnerableTicks:
                tracker.SetWitherInvulnerable(rid, static_cast<int>(n));
                break;
            case MetadataDictionaryEntryKey::WitherAerialAttack:
                tracker.SetWitherAerialAttack(rid, n != 0.0);
                break;
            case MetadataDictionaryEntryKey::HeartbeatIntervalTicks:
                tracker.SetHeartbeatInterval(rid, static_cast<int>(n));
                break;
            case MetadataDictionaryEntryKey::Health:
                integrity = static_cast<int>(n);
                break;
            case MetadataDictionaryEntryKey::HurtTime:
                hitTicks = static_cast<int>(n);
                break;
            case MetadataDictionaryEntryKey::HurtDirection:
                hitDirection = static_cast<int>(n);
                break;
            case MetadataDictionaryEntryKey::PaddleTimeLeft:
                tracker.SetRowTime(rid, 0, static_cast<float>(n));
                break;
            case MetadataDictionaryEntryKey::PaddleTimeRight:
                tracker.SetRowTime(rid, 1, static_cast<float>(n));
                break;
            case MetadataDictionaryEntryKey::MinecartDisplayBlock:
                tracker.SetNumber(rid, &entity::Actor::horseFlags, static_cast<int>(n));
                break;
            case MetadataDictionaryEntryKey::MinecartHasDisplay: {
                // A firework keeps the actor it pulls here, or -1.
                int64_t pulled = -1;
                MetaInt(m, pulled);
                tracker.SetRocketTarget(rid, pulled);
                break;
            }
            case MetadataDictionaryEntryKey::ArmorStandPoseIndex:
                tracker.SetNumber(rid, &entity::Actor::standPose, static_cast<int>(n));
                break;
            case MetadataDictionaryEntryKey::TradeTier:
                tracker.SetNumber(rid, &entity::Actor::tradeTier, static_cast<int>(n));
                break;
            case MetadataDictionaryEntryKey::SkinId:
                tracker.SetNumber(rid, &entity::Actor::skinId, static_cast<int>(n));
                break;
            case MetadataDictionaryEntryKey::GoatHornCount:
                tracker.SetNumber(rid, &entity::Actor::hornCount, static_cast<int>(n));
                break;
            case MetadataDictionaryEntryKey::Variant:
                variant = static_cast<int>(n);
                break;
            case MetadataDictionaryEntryKey::PotionAuxValue:
                tracker.SetPotion(rid, static_cast<int>(n));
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
        if (ridingRotation.locked || ridingRotation.maxAngle || ridingRotation.seatYawOffset)
            tracker.ApplyRiderRotation(rid, ridingRotation);
        if (hitTicks || hitDirection || integrity)
            tracker.SetVehicleHit(rid, hitTicks, hitDirection, integrity);
        if (variant || mark || color)
            tracker.SetVariant(rid, clamp(variant), clamp(mark), clamp(color));

        if (boxWidth >= 0.0f || boxHeight >= 0.0f)
            tracker.SetBoundingBox(rid, boxWidth, boxHeight);
        if (actorAsleep || playerAsleep || bedPosition)
            tracker.SetBedState(rid, actorAsleep, playerAsleep, bedPosition);
    }

    uint64_t MetaFlags(const std::vector<MetadataDictionaryEntry>& metadata) {
        for (const MetadataDictionaryEntry& m : metadata) {
            int64_t bits = 0;
            if (m.key == MetadataDictionaryEntryKey::Flags && MetaInt(m, bits))
                return static_cast<uint64_t>(bits);
        }
        return 0;
    }

    namespace {
        bool IsPlaceholderAtlas(const std::vector<uint8_t>& rgba) {
            // Peak substitutes this opaque blue atlas and an empty geometry document.
            // Match the exact placeholder, not arbitrary single-colour player skins.
            for (size_t i = 0; i < rgba.size(); i += 4)
                if (rgba[i] != 0x76 || rgba[i + 1] != 0x9a || rgba[i + 2] != 0xc6 || rgba[i + 3] != 255)
                    return false;
            return true;
        }

        // Whether both arm strips are painted over exactly their first columns: 14 for slim arms, 16 for wide.
        bool HasArmLayout(const entity::SkinData& skin, int columns, int textureWidth) {
            if (skin.skinWidth != skin.skinHeight || (skin.skinWidth != 64 && skin.skinWidth != 128))
                return false;
            const int scale = skin.skinWidth / textureWidth;
            const auto arm = [&](int x, int y) {
                for (int row = y * scale; row < (y + 12) * scale; ++row)
                    for (int col = x * scale; col < (x + 16) * scale; ++col) {
                        const auto alpha = skin.skinRgba[(row * skin.skinWidth + col) * 4 + 3];
                        if ((alpha >= 16) != (col < (x + columns) * scale))
                            return false;
                    }
                return true;
            };
            return arm(40, 20) && arm(32, 52);
        }

        // Some servers keep the usual skin in a corner of a larger texture that also holds the parts they add.
        int ModelTextureWidth(const entity::SkinData& skin) {
            attachable::GeometryLibrary library;
            if (skin.skinWidth > 64 && !skin.geometryJson.empty())
                library.Load(skin.geometryJson);
            const auto* model = library.Find(skin.geometryName);
            return model && model->textureWidth == static_cast<float>(skin.skinWidth) ? skin.skinWidth : 64;
        }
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
        const auto* rig = patchParsed ? patch.Find("geometry") : nullptr;
        if (const auto* name = rig ? rig->Find("default") : nullptr)
            patchGeometry = name->StringOr("");
        out->slim = out->slim || patchGeometry == "geometry.humanoid.customSlim";
        out->geometryName = patchGeometry;
        if (!s.geometryData.empty() && s.geometryData.contains("geometry"))
            out->geometryJson = s.geometryData;
        const bool custom = !patchGeometry.empty() && patchGeometry != "geometry.humanoid.custom" &&
                            patchGeometry != "geometry.humanoid.customSlim";
        const int textureWidth = s.persona || custom ? 64 : ModelTextureWidth(*out);
        if (!s.persona && (patchGeometry.empty() || patchGeometry == "geometry.humanoid.custom")) {
            if (out->skinWidth == 64 && out->skinHeight == 64 && s.geometryData.size() <= 2 &&
                IsPlaceholderAtlas(out->skinRgba)) {
                // Use the ordinary missing-skin path for both the player and the tab list.
                out->skinWidth = out->skinHeight = 0;
                out->skinRgba.clear();
            }
            // Some servers report wide arms for a three-pixel texture, and others leave the arm size at
            // zero, which reads as slim, for every player. A complete arm layout settles it.
            out->slim =
                HasArmLayout(*out, 14, textureWidth) || (out->slim && !HasArmLayout(*out, 16, textureWidth));
            if (out->slim && textureWidth == 64)
                out->geometryName = "geometry.humanoid.customSlim";
        }
        if (!out->geometryJson.empty() && out->geometryName.empty())
            out->geometryName = out->slim ? "geometry.humanoid.customSlim" : "geometry.humanoid.custom";
        // Persona can put the entire head in a second rig with its own atlas.
        const auto* faceRef = rig ? rig->Find("animated_face") : nullptr;
        const auto faceName = faceRef ? faceRef->StringOr("") : std::string{};
        if (!faceName.empty() && faceName != out->geometryName && !out->geometryJson.empty()) {
            for (const auto& anim : s.animations) {
                const auto& image = anim.skinImage;
                if (anim.animationType != 1 || image.width <= 0 || image.height <= 0 || image.width > 2048 ||
                    image.height > 2048 ||
                    static_cast<size_t>(image.width) * image.height * 4 != image.data.size())
                    continue;
                auto face = std::make_shared<entity::PersonaFace>();
                face->geometry = faceName;
                face->width = image.width;
                face->height = image.height;
                face->rgba = image.data;
                if (anim.animationFrames >= 1 && anim.animationFrames <= face->height &&
                    std::floor(anim.animationFrames) == anim.animationFrames)
                    face->frames = static_cast<int>(anim.animationFrames);
                face->blinking = anim.expressionType == 1;
                out->face = std::move(face);
                break;
            }
        }
        if (!s.persona) {
            if (!custom && out->skinWidth == 64 && out->skinHeight == 32) {
                out->skinRgba = UpgradeLegacySkin(out->skinRgba);
                out->skinHeight = 64;
                out->legacyUpgraded = true;
            }
            ValidateSkinAlpha(out->skinRgba, out->skinWidth, out->skinHeight, custom, textureWidth);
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
