#pragma once
#include "client/systems/config/ParticleDensity.hpp"
#include "client/systems/particle/BlockExplosion.hpp"
#include "client/systems/particle/Firework.hpp"
#include <cstdint>
#include <functional>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>
#include "network/java/JavaWorldEvents.hpp"

namespace perlin {
    class Level;
    struct Frustum;
}

namespace perlin::blocks {
    enum class AmbientParticles : uint8_t;
}

namespace perlin::particle {

    enum class Kind : uint8_t {
        Terrain,
        Smoke,
        LargeSmoke,
        Flame,
        Lava,
        Heart,
        Angry,
        Happy,
        Note,
        Bubble,
        Splash,
        Poof,
        Crit,
        Dust,
        Drip,
        Totem,
    };

    constexpr int javaParticleSheet = -2;
    constexpr int javaSheetWidth = 512;
    constexpr int javaSheetHeight = 256;
    std::vector<uint8_t> JavaParticlePixels();

    struct Quad {
        glm::dvec3 centre{0.0};
        float half = 0.1f;
        uint32_t abgr = 0xFFFFFFFFu;
        float u0 = 0, v0 = 0, u1 = 1, v1 = 1;
        int terrainTile = -1;
        float roll = 0;
        int8_t shriekFace = 0;
        bool additive = false;
        bool lookAtCamera = false;
        int8_t blockLight = -1, skyLight = -1;
    };

    struct WorldAccess {
        std::function<bool(int, int, int)> solid;
        // Whether a place is inside the collision shape of a block, which may be smaller than its cell.
        std::function<bool(const glm::dvec3&)> inBlock;
        const Level* level = nullptr;
        std::function<glm::vec3(const glm::dvec3&)> light;
        std::function<std::string(uint16_t)> blockName;

        std::function<glm::ivec2(const glm::dvec3&)> lightLevels;
        // The feet of an entity.
        std::function<std::optional<glm::dvec3>(uint64_t)> entityPosition;
        const Frustum* frustum = nullptr;
    };

    struct TileChoice {
        int tile = 0;
        glm::vec3 tint{1.0f};
        bool bedrock = false;
        glm::dvec3 lo{0.0}, hi{1.0};
    };

    class ParticleSystem {
    public:
        std::function<bool(uint16_t, int, int, int, int, TileChoice&)> tileFor;

        void Destroy(int x, int y, int z, uint16_t id);
        unsigned SetDensity(int master, const Rates& rates) {
            static_assert(static_cast<size_t>(Kind::Totem) + 1 == Rates{}.size());
            unsigned hidden = 0;
            for (size_t i = 0; i < rates.size(); ++i) {
                density[i].percent = (master * rates[i] + 50) / 100;
                if (!density[i].percent)
                    hidden |= 1u << i;
            }
            return hidden;
        }
        void Crack(int x, int y, int z, int face, uint16_t id);
        void Spawn(Kind kind, const glm::dvec3& at, const glm::dvec3& velocity = glm::dvec3(0.0),
                   float scale = 1.0f, const glm::vec3& colour = glm::vec3(-1.0f));
        size_t SpawnJavaBurst(const java::ParticleBurst& packet, uint16_t block, const glm::dvec3& camera,
                              size_t budget);
        bool SpawnNamed(const std::string& name, const glm::dvec3& at);
        // The kind that SpawnNamed uses for an effect.
        static std::optional<Kind> KindNamed(std::string_view name);
        struct Burst {
            glm::dvec3 at{0.0}, velocity{0.0}; // blocks for each tick
            double spread = 0;                 // how far from `at` a particle can begin
            uint32_t count = 1;
            float scale = 1.0f;
            glm::vec4 colour{1.0f};
            int lifetime = 0; // ticks, zero for the usual time
        };
        // The look and the way of the particles are those of the burst, not of the kind.
        void SpawnBurst(Kind kind, const Burst& burst);
        bool SpawnLevelEvent(int event, const glm::dvec3& at, int data);
        void SpawnBlockExplosion(const BlockExplosion& explosion);

        void AddJavaCrit(uint64_t entity, const glm::dvec3& feet, float width, float height, bool enchanted);
        // Particles leave the body of the entity for 30 ticks and follow it. Without an entity they stay.
        void AddTotem(std::optional<uint64_t> entity, const glm::dvec3& feet, float width, float height);
        void AddFirework(Firework firework);
        void AddRocketSpark(const glm::dvec3& at, const glm::dvec3& rocketVelocity);
        void UpdateDebris(float dt, const WorldAccess& world);
        void Tick(const WorldAccess& world, const glm::dvec3& around);
        void Collect(float partial, const WorldAccess& world, std::vector<Quad>& out,
                     unsigned hiddenKinds = 0) const;

        size_t Count() const {
            return particles.size() + debris.size();
        }
        void Clear();

    private:
        struct Fragment {
            Quad quad;
            glm::dvec3 velocity;
            glm::vec3 tint;
            float remaining;
        };
        std::vector<Fragment> debris;
        void EmitDebris(const TileChoice& choice, const glm::dvec3& origin, bool hit);

        struct Particle {
            Kind kind = Kind::Poof;
            glm::dvec3 pos{0.0}, prev{0.0}, vel{0.0};
            int age = 0, lifetime = 20;
            float quadSize = 0.1f;
            float gravity = 0, friction = 0.98f;
            bool physics = true, onGround = false;
            glm::vec3 colour{1.0f};
            std::optional<glm::vec3> endColour;
            std::optional<java::VibrationTarget> vibration;
            float alpha = 1.0f;
            int tile = -1;
            float u = 0, v = 0;
            float grow = 0;
            bool fullbright = false;
            bool additive = false;
            int cellX = 0, cellY = 0;
            bool byAge = false;
            bool javaCritical = false;
            java::ParticleSprite sprite = java::ParticleSprite::Default;
            float roll = 0;
            int delay = 0;
            std::optional<glm::vec3> fade;
            bool trail = false, flicker = false, flash = false;
        };
        std::array<Density, Rates{}.size()> density{};
        void Enqueue(const Particle& particle);
        static void Enchant(Particle& crit);
        std::vector<Particle> particles;
        struct TotemEmitter {
            std::optional<uint64_t> entity;
            glm::dvec3 feet;
            double width, height;
            int emitted = 0;
        };
        std::vector<TotemEmitter> totems;
        void EmitTotem(TotemEmitter& emitter);
        struct FireworkShow {
            Firework firework;
            size_t shown = 0;
            bool waits = false;
        };
        std::vector<FireworkShow> fireworks;
        std::vector<Particle> pendingTrails;
        Particle MakeSpark(const glm::dvec3& at, const glm::dvec3& velocity, const glm::vec3& colour);
        void Blast(const Firework& firework, const FireworkBlast& blast);

        struct CriticalEmitter {
            uint64_t entity;
            glm::dvec3 feet;
            double width;
            double height;
            bool enchanted;
            int remaining;
        };

        std::vector<CriticalEmitter> criticalEmitters;
        void SpawnJavaSprite(const java::ParticleBurst& burst, const glm::dvec3& position,
                             const glm::dvec3& velocity);
        void CollectJavaSprite(const Particle& particle, Quad quad, std::vector<Quad>& out) const;
        void EmitCritical(const CriticalEmitter& emitter);
        std::mt19937 rng{0x5EEDu};
        float Rand() {
            return std::uniform_real_distribution<float>(0.0f, 1.0f)(rng);
        }
        int RandInt(int n) {
            return n <= 1 ? 0 : static_cast<int>(rng() % static_cast<uint32_t>(n));
        }
        void Base(Particle& p, const glm::dvec3& at, const glm::dvec3& velArg);
        void Step(Particle& p, const WorldAccess& world);
        void Ambient(const WorldAccess& world, const glm::dvec3& around);
        std::vector<std::pair<glm::dvec3, glm::dvec3>> pendingSmoke;
        std::vector<std::optional<blocks::AmbientParticles>> ambientBlocks;
    };

}
