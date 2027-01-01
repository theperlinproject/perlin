#include "client/systems/particle/ParticleSystem.hpp"
#include "client/systems/gfx/Frustum.hpp"

#include <algorithm>
#include <cmath>
#include <random>
#include <span>

#include <glm/gtc/constants.hpp>

#include "world/level/NearbyBlocks.hpp"
#include "world/level/block/BlockDefinition.hpp"
#include "world/level/block/Blocks.hpp"

namespace perlin::particle {

    namespace {
        uint32_t Pack(const glm::vec3& c, float a) {
            const auto b = [](float v) {
                return static_cast<uint32_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
            };
            return (b(a) << 24) | (b(c.z) << 16) | (b(c.y) << 8) | b(c.x);
        }

        // Java and Bedrock keep both sprites here, so sheets of ported packs fit as well.
        constexpr int kCritColumn = 1, kMagicCritColumn = 2, kCritRow = 4;

        int GenericColumn(int age, int lifetime) {
            const int index = std::clamp(age * 7 / std::max(lifetime, 1), 0, 7);
            return 7 - index;
        }
    }

    void ParticleSystem::Enqueue(const Particle& particle) {
        const int count = density[static_cast<size_t>(particle.kind)].Emit();
        if (!count)
            return;
        particles.push_back(particle);
        for (int i = 1; i < count && particles.size() < 6000; ++i) {
            auto& extra = particles.emplace_back(particle);
            extra.vel += glm::dvec3(Rand() - .5, Rand() - .5, Rand() - .5) * .08;
        }
    }

    void ParticleSystem::Base(Particle& p, const glm::dvec3& at, const glm::dvec3& velArg) {
        p.pos = p.prev = at;
        glm::dvec3 v = velArg + glm::dvec3(Rand() * 2 - 1, Rand() * 2 - 1, Rand() * 2 - 1) * 0.4;
        const double speed = (Rand() + Rand() + 1.0) * 0.15;
        double dist = glm::length(v);
        if (dist < 1e-9)
            dist = 1.0;
        v = v / dist * speed * 0.4;
        v.y += 0.1;
        p.vel = v;
        p.quadSize = 0.1f * (Rand() * 0.5f + 0.5f) * 2.0f;
        p.lifetime = static_cast<int>(4.0f / (Rand() * 0.9f + 0.1f));
    }

    // Native equivalent of minecraft:block_destruct. The hit and destruction
    // events use the same emitter with different radius, count and speed.
    void ParticleSystem::EmitDebris(const TileChoice& choice, const glm::dvec3& origin, bool hit) {
        // Check the effect budget before starting a burst, never halfway through it.
        if (debris.size() > 500)
            return;
        const int count = density[static_cast<size_t>(Kind::Terrain)].Emit(hit ? 1 : 100);
        const double radius = hit ? 0.0 : 0.5;
        for (int i = 0; i < count; ++i) {
            auto& fragment = debris.emplace_back();
            auto& quad = fragment.quad;
            const float sizeRandom = Rand();
            quad.half = 0.0375f * (1.0f + sizeRandom);
            quad.terrainTile = choice.tile;
            quad.lookAtCamera = true;
            quad.u0 = 0.75f * sizeRandom;
            quad.v0 = 0.75f * Rand();
            quad.u1 = quad.u0 + 0.25f;
            quad.v1 = quad.v0 + 0.25f;
            quad.centre = origin + radius * glm::dvec3{Rand() * 2 - 1, Rand() * 2 - 1, Rand() * 2 - 1};
            const glm::dvec3 direction{Rand() * 2 - 1, 1, Rand() * 2 - 1};
            fragment.velocity = glm::normalize(direction) * (4.0 * Rand() * (hit ? 0.7 : 1.0));
            fragment.remaining = 0.2f / (Rand() * 0.9f + 0.1f);
            fragment.tint = choice.tint;
        }
    }

    void ParticleSystem::UpdateDebris(float dt, const WorldAccess& world) {
        if (dt <= 0 || debris.empty())
            return;
        // Bound travel per step so a slow frame can't skip a contact.
        const int steps = std::clamp(static_cast<int>(std::ceil(dt * 40)), 1, 10);
        const double step = dt / steps;
        for (auto& f : debris) {
            f.remaining -= dt;
            if (f.remaining <= 0)
                continue;
            auto& pos = f.quad.centre;
            auto& vel = f.velocity;
            for (int i = 0; i < steps; ++i) {
                vel += (glm::dvec3(0, -9.8, 0) - 0.5 * vel) * step;
                for (int axis = 0; axis < 3; ++axis) {
                    const double next = pos[axis] + vel[axis] * step;
                    auto probe = pos;
                    probe[axis] = next + std::copysign(0.1, vel[axis]);
                    const glm::ivec3 cell(glm::floor(probe));
                    // A remote destruction can arrive before the block update.
                    // Only collide with a face when entering another cell.
                    if (world.solid && cell[axis] != std::floor(pos[axis]) &&
                        world.solid(cell.x, cell.y, cell.z)) {
                        vel[axis] *= -0.1;
                        for (int other = 0; other < 3; ++other)
                            if (other != axis)
                                vel[other] *= std::max(0.0, 1.0 - 5.0 * step);
                    } else {
                        pos[axis] = next;
                    }
                }
            }
        }
        std::erase_if(debris, [](const Fragment& f) {
            return f.remaining <= 0;
        });
    }

    void ParticleSystem::Destroy(int x, int y, int z, uint16_t id) {
        TileChoice choice;
        if (!tileFor || !tileFor(id, x, y, z, -1, choice))
            return;
        if (choice.bedrock)
            return EmitDebris(choice, {x + 0.5, y + 0.5, z + 0.5}, false);
        constexpr int kN = 4;
        for (int i = 0; i < kN; i++)
            for (int j = 0; j < kN; j++)
                for (int k = 0; k < kN; k++) {
                    const double px = x + (i + 0.5) / kN, py = y + (j + 0.5) / kN, pz = z + (k + 0.5) / kN;
                    Particle p;
                    p.kind = Kind::Terrain;
                    Base(p, {px, py, pz}, {px - x - 0.5, py - y - 0.5, pz - z - 0.5});
                    p.gravity = 1.0f;
                    p.colour = glm::vec3(0.6f) * choice.tint;
                    p.quadSize /= 2.0f;
                    p.tile = choice.tile;
                    p.u = Rand() * 3.0f;
                    p.v = Rand() * 3.0f;
                    Enqueue(p);
                }
    }

    void ParticleSystem::Crack(int x, int y, int z, int face, uint16_t id) {
        TileChoice choice;
        if (!tileFor || !tileFor(id, x, y, z, face, choice))
            return;
        if (choice.bedrock) {
            glm::dvec3 pos(x, y, z);
            for (int axis = 0; axis < 3; ++axis)
                pos[axis] += choice.lo[axis] + 0.1 + Rand() * (choice.hi[axis] - choice.lo[axis] - 0.2);
            if (face >= 0 && face < 6) {
                constexpr int axes[] = {1, 1, 2, 2, 0, 0};
                const int axis = axes[face];
                pos[axis] =
                    glm::dvec3(x, y, z)[axis] + (face & 1 ? choice.hi[axis] + 0.1 : choice.lo[axis] - 0.1);
            }
            return EmitDebris(choice, pos, true);
        }
        const float r = 0.1f;
        double px = x + Rand() * (1.0 - 2 * r) + r, py = y + Rand() * (1.0 - 2 * r) + r,
               pz = z + Rand() * (1.0 - 2 * r) + r;
        switch (face) {
        case 0:
            py = y - r;
            break;
        case 1:
            py = y + 1.0 + r;
            break;
        case 2:
            pz = z - r;
            break;
        case 3:
            pz = z + 1.0 + r;
            break;
        case 4:
            px = x - r;
            break;
        case 5:
            px = x + 1.0 + r;
            break;
        default:
            break;
        }
        Particle p;
        p.kind = Kind::Terrain;
        Base(p, {px, py, pz}, glm::dvec3(0.0));
        p.gravity = 1.0f;
        p.colour = glm::vec3(0.6f) * choice.tint;
        p.quadSize /= 2.0f;
        p.vel.x *= 0.2;
        p.vel.y = (p.vel.y - 0.1) * 0.2 + 0.1;
        p.vel.z *= 0.2;
        p.quadSize *= 0.6f;
        p.tile = choice.tile;
        p.u = Rand() * 3.0f;
        p.v = Rand() * 3.0f;
        Enqueue(p);
    }

    void ParticleSystem::Spawn(Kind kind, const glm::dvec3& at, const glm::dvec3& velocity, float scale,
                               const glm::vec3& colour) {
        Particle p;
        p.kind = kind;
        switch (kind) {
        case Kind::Smoke:
        case Kind::LargeSmoke: {
            Base(p, at, glm::dvec3(0.0));
            const float s = kind == Kind::LargeSmoke ? 2.5f * scale : scale;
            p.friction = 0.96f;
            p.vel = p.vel * 0.1 + velocity;
            const float f = Rand() * 0.3f;
            p.colour = colour.x >= 0 ? colour : glm::vec3(f);
            p.quadSize *= 0.75f * s;
            p.lifetime = std::max(1, static_cast<int>(8.0f / (Rand() * 0.8f + 0.2f) * s));
            p.gravity = -0.1f;
            p.byAge = true;
            break;
        }
        case Kind::Flame: {
            Base(p, at, glm::dvec3(0.0));
            p.friction = 0.96f;
            p.vel = p.vel * 0.01 + velocity;
            p.pos += glm::dvec3(Rand() - Rand(), Rand() - Rand(), Rand() - Rand()) * 0.05;
            p.prev = p.pos;
            p.lifetime = static_cast<int>(8.0f / (Rand() * 0.8f + 0.2f)) + 4;
            p.quadSize *= scale;
            p.cellX = 0;
            p.cellY = 3;
            p.fullbright = true;
            if (colour.x >= 0)
                p.colour = colour;
            break;
        }
        case Kind::Lava: {
            Base(p, at, glm::dvec3(0.0));
            p.vel = p.vel * 0.8;
            p.vel.y = Rand() * 0.4 + 0.05;
            p.quadSize *= Rand() * 2.0f + 0.2f;
            p.lifetime = static_cast<int>(16.0f / (Rand() * 0.8f + 0.2f));
            p.gravity = 0.75f;
            p.friction = 0.999f;
            p.cellX = 1;
            p.cellY = 3;
            p.fullbright = true;
            break;
        }
        case Kind::Heart:
        case Kind::Angry: {
            Base(p, at, glm::dvec3(0.0));
            p.friction = 0.86f;
            p.vel = p.vel * 0.01 + glm::dvec3(velocity.x, velocity.y + 0.1, velocity.z);
            p.quadSize *= 1.5f * scale;
            p.lifetime = 16;
            p.physics = false;
            p.cellX = kind == Kind::Heart ? 0 : 1;
            p.cellY = 5;
            p.fullbright = true;
            break;
        }
        case Kind::Happy: {
            Base(p, at, glm::dvec3(0.0));
            p.vel = glm::dvec3(Rand() - 0.5, Rand() * 0.2, Rand() - 0.5) * 0.02 + velocity;
            p.friction = 0.9f;
            p.quadSize = 0.1f * (Rand() * 0.5f + 0.5f) * 1.2f;
            p.lifetime = 20 + RandInt(10);
            p.physics = false;
            p.cellX = 2;
            p.cellY = 5;
            p.fullbright = true;
            break;
        }
        case Kind::Note: {
            Base(p, at, glm::dvec3(0.0));
            p.friction = 0.66f;
            p.vel = glm::dvec3(p.vel.x * 0.01, p.vel.y * 0.01 + 0.2, p.vel.z * 0.01) + velocity;
            p.quadSize *= 1.5f;
            p.lifetime = 6;
            p.physics = false;
            p.cellX = 0;
            p.cellY = 4;
            p.fullbright = true;
            const float h = static_cast<float>(velocity.x);
            p.colour = glm::vec3(std::max(0.0f, std::sin((h + 0.0f) * 6.2831853f) * 0.65f + 0.35f),
                                 std::max(0.0f, std::sin((h + 0.33333334f) * 6.2831853f) * 0.65f + 0.35f),
                                 std::max(0.0f, std::sin((h + 0.6666667f) * 6.2831853f) * 0.65f + 0.35f));
            p.vel = glm::dvec3(0, 0.2, 0);
            break;
        }
        case Kind::Bubble: {
            Base(p, at, glm::dvec3(0.0));
            p.quadSize *= Rand() * 0.6f + 0.2f;
            p.vel = p.vel * 0.2 + velocity;
            p.lifetime = static_cast<int>(8.0f / (Rand() * 0.8f + 0.2f));
            p.gravity = -0.05f;
            p.friction = 0.85f;
            p.physics = false;
            p.cellX = 0;
            p.cellY = 2;
            break;
        }
        case Kind::Splash: {
            Base(p, at, glm::dvec3(0.0));
            p.vel = p.vel * 0.3 + velocity;
            p.vel.y = Rand() * 0.2 + 0.1;
            p.gravity = 0.04f;
            p.lifetime = static_cast<int>(8.0f / (Rand() * 0.8f + 0.2f));
            p.cellX = static_cast<int>(rng() % 4);
            p.cellY = 1;
            p.colour = colour.x >= 0 ? colour : glm::vec3(1.0f);
            break;
        }
        case Kind::Poof: {
            Base(p, at, glm::dvec3(0.0));
            p.vel = glm::dvec3(Rand() * 2 - 1, Rand() * 2 - 1, Rand() * 2 - 1) * 0.05 + velocity;
            const float g = Rand() * 0.3f + 0.7f;
            p.colour = colour.x >= 0 ? colour : glm::vec3(g);
            p.quadSize = 0.1f * (Rand() * 0.5f + 0.5f) * 2.0f * scale * 2.0f;
            p.lifetime = static_cast<int>(16.0f / (Rand() * 0.8f + 0.2f)) + 2;
            p.friction = 0.9f;
            p.physics = false;
            p.byAge = true;
            break;
        }
        case Kind::Crit: {
            Base(p, at, glm::dvec3(0.0));
            p.vel = glm::dvec3(Rand() * 2 - 1, Rand() * 2 - 1, Rand() * 2 - 1) * 0.4 * 0.4 + velocity;
            const float b = Rand() * 0.3f + 0.6f;
            p.colour = glm::vec3(b, b * 0.9f, b * 0.8f);
            p.quadSize *= 0.75f;
            p.lifetime = std::max(1, static_cast<int>(6.0f / (Rand() * 0.8f + 0.6f)));
            p.friction = 0.7f;
            p.gravity = 0.5f;
            p.cellX = kCritColumn;
            p.cellY = kCritRow;
            p.fullbright = true;
            break;
        }
        case Kind::Dust: {
            Base(p, at, glm::dvec3(0.0));
            p.vel = glm::dvec3(0.0);
            const float shade = 0.75f + Rand() * 0.25f;
            p.colour = colour.x >= 0 ? colour * shade : glm::vec3(1.0f * shade, 0.0f, 0.0f);
            p.quadSize *= 0.75f * scale;
            p.lifetime = std::max(1, static_cast<int>(8.0f / (Rand() * 0.8f + 0.2f) * scale));
            p.physics = false;
            p.byAge = true;
            break;
        }
        case Kind::Totem: {
            Base(p, at, glm::dvec3(0.0));
            p.vel = velocity;
            p.friction = 0.6f;
            p.gravity = 1.25f;
            p.quadSize *= 0.75f;
            p.lifetime = 60 + RandInt(12);
            p.byAge = true;
            p.cellY = 11;
            p.fullbright = true;
            p.colour = RandInt(4) == 0 ? glm::vec3(0.6f + Rand() * 0.2f, 0.6f + Rand() * 0.3f, Rand() * 0.2f)
                                       : glm::vec3(0.1f + Rand() * 0.2f, 0.4f + Rand() * 0.3f, Rand() * 0.2f);
            break;
        }
        case Kind::Drip: {
            Base(p, at, glm::dvec3(0.0));
            p.vel = glm::dvec3(0.0);
            p.quadSize = 0.06f;
            p.lifetime = 40;
            p.gravity = 0.06f;
            p.cellX = 1;
            p.cellY = 7;
            p.colour = colour.x >= 0 ? colour : glm::vec3(0.2f, 0.4f, 1.0f);
            break;
        }
        default:
            return;
        }
        Enqueue(p);
    }

    size_t ParticleSystem::SpawnJavaBurst(const java::ParticleBurst& p, uint16_t block,
                                          const glm::dvec3& camera, size_t budget) {
        const glm::dvec3 at(p.position[0], p.position[1], p.position[2]);
        const auto delta = at - camera;
        const double limit = p.longDistance ? 256.0 : 32.0;
        if (glm::dot(delta, delta) > limit * limit || particles.size() >= 6000)
            return 0;
        const size_t count = std::min({static_cast<size_t>(p.SpawnCount()), budget, 6000 - particles.size()});
        constexpr int fireworkSpark = 3, magicCrit = 10;
        Kind kind = Kind::Poof;
        float scale = 1;
        glm::vec3 color(-1.f);
        switch (p.id) {
        case 0:
            break;
        case 1:
            scale = 2;
            break;
        case 2:
            scale = 4;
            break;
        case fireworkSpark:
            break;
        case 4:
            kind = Kind::Bubble;
            break;
        case 5:
        case 6:
        case 39:
            kind = Kind::Splash;
            break;
        case 7:
        case 8:
            kind = Kind::Dust;
            color = glm::vec3(.4f, .5f, .6f);
            break;
        case 9:
        case magicCrit:
            kind = Kind::Crit;
            break;
        case 11:
            kind = Kind::Smoke;
            break;
        case 12:
            kind = Kind::LargeSmoke;
            break;
        case 13:
        case 14:
        case 15:
        case 16:
        case 17:
            kind = Kind::Poof;
            scale = .45f;
            color = glm::vec3(.65f, .3f, .8f);
            break;
        case 18:
            kind = Kind::Drip;
            break;
        case 19:
            kind = Kind::Drip;
            color = glm::vec3(1.f, .25f, .02f);
            break;
        case 20:
            kind = Kind::Angry;
            break;
        case 21:
            kind = Kind::Happy;
            break;
        case 22:
            kind = Kind::Dust;
            color = glm::vec3(.4f);
            break;
        case 23:
            kind = Kind::Note;
            break;
        case 24:
        case 25:
            kind = Kind::Poof;
            scale = .35f;
            color = glm::vec3(.6f, .15f, .9f);
            break;
        case 26:
            kind = Kind::Flame;
            break;
        case 27:
            kind = Kind::Lava;
            break;
        case 28:
        case 35:
        case 40:
        case 41:
            return 0; // Require dedicated decal, barrier, item pickup or apparition rendering.
        case 29:
            kind = Kind::Poof;
            break;
        case 30:
            kind = Kind::Dust;
            break;
        case 31:
        case 32:
        case 36:
            kind = Kind::Poof;
            scale = .3f;
            break;
        case 33:
            kind = Kind::Poof;
            scale = .3f;
            color = glm::vec3(.4f, .8f, .2f);
            break;
        case 34:
            kind = Kind::Heart;
            break;
        case 37:
        case 38:
            kind = Kind::Terrain;
            break;
        default:
            return 0;
        }
        if (p.tint) {
            color = glm::vec3((*p.tint)[0], (*p.tint)[1], (*p.tint)[2]);
            scale *= p.scale;
        }

        const glm::dvec3 offset(p.offset[0], p.offset[1], p.offset[2]);
        std::normal_distribution<double> gaussian(0.0, 1.0);
        for (size_t i = 0; i < count; ++i) {
            const auto random = [&]() {
                const double x = gaussian(rng), y = gaussian(rng), z = gaussian(rng);
                return glm::dvec3(x, y, z);
            };
            const glm::dvec3 pos = p.count ? at + random() * offset : at;
            glm::dvec3 vel = p.count ? random() * double(p.speed) : offset * double(p.speed);
            glm::vec3 tint = color;
            if (!p.tint && p.count == 0 && (p.id == 15 || p.id == 16 || p.id == 30)) {
                tint = glm::clamp(glm::vec3(vel), glm::vec3(0), glm::vec3(1));
                if (p.id == 30 && tint.x == 0)
                    tint.x = 1;
                vel = glm::dvec3(0);
            }
            if (p.sprite != java::ParticleSprite::Default) {
                SpawnJavaSprite(p, pos, vel);
                continue;
            }

            if (p.id == fireworkSpark) {
                Enqueue(MakeSpark(pos, vel, glm::vec3(1.0f)));
                continue;
            }

            if (kind == Kind::Terrain) {
                TileChoice choice;
                const int x = int(std::floor(pos.x)), y = int(std::floor(pos.y)), z = int(std::floor(pos.z));
                if (!block || !tileFor || !tileFor(block, x, y, z, -1, choice))
                    continue;
                Particle particle;
                particle.kind = kind;
                Base(particle, pos, vel);
                particle.gravity = 1.f;
                particle.colour = glm::vec3(.6f) * choice.tint;
                particle.quadSize *= .5f;
                particle.tile = choice.tile;
                particle.u = Rand() * 3.f;
                particle.v = Rand() * 3.f;
                Enqueue(particle);
            } else {
                const auto before = particles.size();
                Spawn(kind, pos, vel, scale, tint);
                if (particles.size() == before)
                    continue;

                if (p.id == magicCrit)
                    for (auto j = before; j < particles.size(); ++j)
                        Enchant(particles[j]);
                if (p.endTint) {
                    const auto& end = *p.endTint;
                    for (auto j = before; j < particles.size(); ++j)
                        particles[j].endColour = glm::vec3(end[0], end[1], end[2]);
                }
            }
        }
        return count;
    }

    namespace {
        // How an effect of the game is drawn with the particles of the client. The first word that the name
        // contains counts.
        struct NamedBurst {
            std::string_view word;
            Kind kind;
            int count;
            double spread;
        };
        constexpr NamedBurst kNamedBursts[] = {
            {"heart", Kind::Heart, 1, 0.6},         {"angry", Kind::Angry, 1, 0.6},
            {"crop_growth", Kind::Happy, 6, 1.2},   {"happy", Kind::Happy, 6, 1.2},
            {"crit", Kind::Crit, 8, 0.6},           {"large_smoke", Kind::LargeSmoke, 1, 0.3},
            {"campfire", Kind::LargeSmoke, 1, 0.3}, {"explosion", Kind::Poof, 8, 1.2},
            {"death_smoke", Kind::Poof, 8, 1.2},    {"evaporation", Kind::Poof, 8, 1.2},
            {"poof", Kind::Poof, 8, 1.2},           {"smoke", Kind::Smoke, 1, 0.2},
            {"lava", Kind::Lava, 1, 0.3},           {"flame", Kind::Flame, 1, 0.2},
            {"fire", Kind::Flame, 1, 0.2},          {"splash", Kind::Splash, 8, 0.8},
            {"bubble", Kind::Bubble, 2, 0.5},       {"note", Kind::Note, 1, 0.2},
            {"redstone", Kind::Dust, 1, 0.2},       {"dust", Kind::Dust, 1, 0.2},
            {"drip", Kind::Drip, 1, 0.1},           {"totem", Kind::Totem, 1, 0.0},
        };

        const NamedBurst* FindBurst(std::string_view name) {
            if (name.starts_with("minecraft:"))
                name.remove_prefix(10);
            const auto found = std::ranges::find_if(kNamedBursts, [&](const NamedBurst& burst) {
                return name.contains(burst.word);
            });
            return found == std::end(kNamedBursts) ? nullptr : found;
        }
    }

    std::optional<Kind> ParticleSystem::KindNamed(std::string_view name) {
        const auto* burst = FindBurst(name);
        return burst ? std::optional(burst->kind) : std::nullopt;
    }

    bool ParticleSystem::SpawnNamed(const std::string& name, const glm::dvec3& at) {
        const auto* burst = FindBurst(name);
        if (!burst)
            return false;
        if (burst->kind == Kind::Totem) {
            // The Bedrock effect is played at the eyes of a player.
            AddTotem(std::nullopt, at - glm::dvec3(0, 1.62, 0), 0.6f, 1.8f);
            return true;
        }
        const double spread = burst->spread;
        for (int i = 0; i < burst->count; i++)
            Spawn(burst->kind,
                  at + glm::dvec3((Rand() - 0.5) * spread, Rand() * spread * 0.5, (Rand() - 0.5) * spread));
        return true;
    }

    void ParticleSystem::SpawnBurst(Kind kind, const Burst& burst) {
        constexpr size_t kMost = 6000;
        for (uint32_t i = 0; i < burst.count && particles.size() < kMost; ++i) {
            const glm::dvec3 offset(Rand() * 2 - 1, Rand() * 2 - 1, Rand() * 2 - 1);
            const size_t before = particles.size();
            Spawn(kind, burst.at + offset * burst.spread);
            for (size_t made = before; made < particles.size(); ++made) {
                Particle& p = particles[made];
                p.vel = burst.velocity;
                p.colour = glm::vec3(burst.colour);
                p.endColour.reset();
                p.alpha = burst.colour.w;
                p.quadSize *= burst.scale;
                if (burst.lifetime > 0)
                    p.lifetime = burst.lifetime;
            }
        }
    }

    bool ParticleSystem::SpawnLevelEvent(int event, const glm::dvec3& at, int data) {
        (void)data;
        const auto burst = [&](Kind k, int n, double spread, float scale = 1.0f) {
            for (int i = 0; i < n; i++)
                Spawn(k, at + glm::dvec3((Rand() - 0.5) * spread, Rand() * spread, (Rand() - 0.5) * spread),
                      glm::dvec3(0.0), scale);
        };
        switch (event) {
        case 2005:
            burst(Kind::Happy, 15, 1.5);
            return true;
        case 2007:
            burst(Kind::Poof, 20, 1.2);
            return true;
        case 2012:
            burst(Kind::Crit, 16, 0.8);
            return true;
        case 2015:
            burst(Kind::Bubble, 8, 0.8);
            return true;
        case 2016:
        case 2020:
            burst(Kind::Smoke, 6, 0.6);
            return true;
        case 16400: // HugeExplode
            burst(Kind::Poof, 1, 0.0, 1.5f);
            return true;
        case 16401: // HugeExplodeSeed
        case 2025:
        case 2026:
            burst(Kind::Poof, 24, 3.0, 1.5f);
            return true;
        case 16385:
        case 16386:
            burst(Kind::Bubble, 1, 0.1);
            return true;
        case 16387:
            burst(Kind::Crit, 1, 0.1);
            return true;
        case 16389:
            burst(Kind::Smoke, 1, 0.1);
            return true;
        case 16390:
            burst(Kind::Poof, 1, 0.1);
            return true;
        case 16391:
            burst(Kind::Smoke, 1, 0.1);
            return true;
        case 16392:
        case 16393:
        case 16403: // the flame of a mob
            burst(Kind::Flame, 1, 0.1);
            return true;
        case 16394:
            burst(Kind::Lava, 1, 0.1);
            return true;
        case 16395:
            burst(Kind::LargeSmoke, 1, 0.1);
            return true;
        case 16396:
        case 16397:
            burst(Kind::Dust, 1, 0.1);
            return true;
        case 16404:
            burst(Kind::Heart, 1, 0.1);
            return true;
        case 16409:
        case 16410:
        case 16411:
            burst(Kind::Splash, 4, 0.4);
            return true;
        case 16412:
        case 16413:
            burst(Kind::Drip, 1, 0.1);
            return true;
        case 16424:
            burst(Kind::Angry, 1, 0.1);
            return true;
        case 16425:
            burst(Kind::Happy, 1, 0.1);
            return true;
        case 16428:
            burst(Kind::Note, 1, 0.1);
            return true;
        default:
            return false;
        }
    }

    void ParticleSystem::SpawnBlockExplosion(const BlockExplosion& explosion) {
        for (const glm::dvec3& block : explosion.blocks) {
            if (particles.size() >= 6000)
                return;
            const auto puff = MakeExplosionPuff(explosion, block, [this] {
                return static_cast<double>(Rand());
            });
            Spawn(Kind::Poof, puff.puff, puff.velocity);
            Spawn(Kind::Smoke, puff.smoke, puff.velocity);
        }
    }

    void ParticleSystem::Step(Particle& p, const WorldAccess& world) {
        if (p.delay > 0) {
            --p.delay;
            return;
        }

        p.prev = p.pos;
        if (p.age++ >= p.lifetime) {
            p.age = p.lifetime + 1;
            return;
        }

        if (p.vibration) {
            const auto& signal = *p.vibration;
            const auto& pos = signal.position;
            glm::dvec3 target(pos[0], pos[1], pos[2]);
            if (signal.entity) {
                auto entity = world.entityPosition ? world.entityPosition(*signal.entity) : std::nullopt;
                if (!entity) {
                    p.age = p.lifetime + 1;
                    return;
                }

                target = *entity;
                target.y += signal.offset;
            }

            const double remaining = std::max(1, p.lifetime - p.age);
            p.pos += (target - p.pos) / remaining;
            return;
        }

        if (p.javaCritical) {
            p.colour.g *= 0.96f;
            p.colour.b *= 0.9f;
        }

        if (p.kind == Kind::Lava) {
            if (Rand() > static_cast<float>(p.age) / static_cast<float>(p.lifetime))
                pendingSmoke.emplace_back(p.pos, p.vel);
        }
        if (p.kind == Kind::Totem && p.age > p.lifetime / 2)
            p.alpha = 1.0f - static_cast<float>(p.age - p.lifetime / 2) / static_cast<float>(p.lifetime);
        p.vel.y -= 0.04 * p.gravity;
        const auto blocked = [&](double x, double y, double z) {
            return world.solid &&
                   world.solid(static_cast<int>(std::floor(x)), static_cast<int>(std::floor(y)),
                               static_cast<int>(std::floor(z)));
        };
        const double half = 0.1;
        if (p.physics && world.solid) {
            glm::dvec3 d = p.vel;
            p.onGround = false;
            if (d.y != 0) {
                const double ny = p.pos.y + d.y;
                const double probe = d.y < 0 ? ny : ny + 0.2;
                if (blocked(p.pos.x, probe, p.pos.z)) {
                    if (d.y < 0) {
                        p.pos.y = std::floor(probe) + 1.0;
                        p.onGround = true;
                    } else {
                        p.pos.y = std::floor(probe) - 0.2;
                    }
                    p.vel.y = 0;
                } else {
                    p.pos.y = ny;
                }
            }
            for (int axis : {0, 2}) {
                if (d[axis] == 0)
                    continue;
                const double nv = p.pos[axis] + d[axis];
                glm::dvec3 probe = p.pos;
                probe[axis] = nv + (d[axis] > 0 ? half : -half);
                if (blocked(probe.x, p.pos.y + 0.1, probe.z)) {
                    p.pos[axis] =
                        d[axis] > 0 ? std::floor(probe[axis]) - half : std::floor(probe[axis]) + 1.0 + half;
                    p.vel[axis] = 0;
                } else {
                    p.pos[axis] = nv;
                }
            }
        } else {
            p.pos += p.vel;
        }
        if (p.kind == Kind::Flame || p.kind == Kind::Smoke || p.kind == Kind::LargeSmoke) {
            if (p.pos.y == p.prev.y) {
                p.vel.x *= 1.1;
                p.vel.z *= 1.1;
            }
        }
        p.vel *= p.friction;
        if (p.onGround) {
            p.vel.x *= 0.7;
            p.vel.z *= 0.7;
        }
        if (p.fade && p.age > p.lifetime / 2)
            p.colour += (*p.fade - p.colour) * 0.2f;
        if (p.trail && p.age < p.lifetime / 2 && (p.age + p.lifetime) % 2 == 0) {
            Particle spark = MakeSpark(p.pos, glm::dvec3(0.0), p.colour);
            spark.age = spark.lifetime / 2;
            spark.fade = p.fade;
            spark.flicker = p.flicker;
            pendingTrails.push_back(spark);
        }
    }

    // Sparks share the amount setting of the totem, whose particles move and fade the same way.
    ParticleSystem::Particle ParticleSystem::MakeSpark(const glm::dvec3& at, const glm::dvec3& velocity,
                                                       const glm::vec3& colour) {
        Particle p;
        Base(p, at, glm::dvec3(0.0));
        p.kind = Kind::Totem;
        p.vel = velocity;
        p.friction = 0.91f;
        p.gravity = 0.1f;
        p.quadSize *= 0.75f;
        p.lifetime = 48 + RandInt(12);
        p.byAge = true;
        p.cellY = 10;
        p.fullbright = true;
        p.colour = colour;
        return p;
    }

    void ParticleSystem::AddRocketSpark(const glm::dvec3& at, const glm::dvec3& rocketVelocity) {
        std::normal_distribution<double> gaussian(0.0, 0.05);
        const double x = gaussian(rng), y = gaussian(rng), z = gaussian(rng);
        Enqueue(MakeSpark(at, glm::dvec3(x, y, z) - rocketVelocity * 0.5, glm::vec3(1.0f)));
    }

    void ParticleSystem::AddFirework(Firework firework) {
        if (!firework.blasts || firework.blasts->empty()) {
            std::normal_distribution<double> gaussian(0.0, 0.05);
            for (int i = RandInt(3) + 2; i > 0; --i) {
                const double x = gaussian(rng), z = gaussian(rng);
                Spawn(Kind::Poof, firework.at, {x, 0.005, z});
            }
            return;
        }
        if (fireworks.size() < 256)
            fireworks.push_back({std::move(firework)});
    }

    void ParticleSystem::Blast(const Firework& firework, const FireworkBlast& blast) {
        std::normal_distribution<double> gaussian(0.0, 1.0);
        const auto pick = [&](const std::vector<glm::vec3>& colours) {
            return colours[static_cast<size_t>(RandInt(static_cast<int>(colours.size())))];
        };
        const auto spark = [&](const glm::dvec3& velocity) {
            Particle p = MakeSpark(firework.at, velocity, pick(blast.colours));
            if (!blast.fades.empty())
                p.fade = pick(blast.fades);
            p.trail = blast.trail;
            p.flicker = blast.flicker;
            Enqueue(p);
        };
        // Only the shell of the cube of directions, so that the ball is hollow.
        const auto ball = [&](double speed, int size) {
            for (int y = -size; y <= size; ++y)
                for (int x = -size; x <= size; ++x) {
                    const bool side = std::abs(y) == size || std::abs(x) == size;
                    for (int z = -size; z <= size; z += side ? 1 : size * 2) {
                        const glm::dvec3 way(x + (Rand() - Rand()) * 0.5, y + (Rand() - Rand()) * 0.5,
                                             z + (Rand() - Rand()) * 0.5);
                        spark(way / (glm::length(way) / speed + gaussian(rng) * 0.05));
                    }
                }
        };
        // Half of an outline, mirrored and drawn three times around the vertical axis.
        const auto outline = [&](std::span<const glm::dvec2> points, double turn) {
            constexpr double speed = 0.5;
            spark({points[0].x * speed, points[0].y * speed, 0.0});
            const double start = Rand() * glm::pi<double>();
            for (int copy = 0; copy < 3; ++copy) {
                const double angle = start + copy * glm::pi<double>() * turn;
                for (size_t i = 1; i < points.size(); ++i)
                    for (int part = 1; part <= 4; ++part) {
                        const glm::dvec2 at = glm::mix(points[i - 1], points[i], part * 0.25) * speed;
                        const glm::dvec3 way(at.x * std::cos(angle), at.y, at.x * std::sin(angle));
                        spark({-way.x, way.y, -way.z});
                        spark(way);
                    }
            }
        };
        switch (blast.shape) {
            using enum FireworkBlast::Shape;
        case SmallBall:
            ball(0.25, 2);
            break;
        case LargeBall:
            ball(0.5, 4);
            break;
        case Star: {
            static const glm::dvec2 points[] = {{0.0, 1.0},        {0.3455, 0.309},   {0.9511, 0.309},
                                                {0.3796, -0.1265}, {0.6122, -0.8041}, {0.0, -0.3592}};
            outline(points, 0.34);
            break;
        }
        case Creeper: {
            static const glm::dvec2 points[] = {{0.0, 0.2},  {0.2, 0.2},  {0.2, 0.6},  {0.6, 0.6},
                                                {0.6, 0.2},  {0.2, 0.2},  {0.2, 0.0},  {0.4, 0.0},
                                                {0.4, -0.6}, {0.2, -0.6}, {0.2, -0.4}, {0.0, -0.4}};
            outline(points, 0.034);
            break;
        }
        case Burst: {
            const double leanX = gaussian(rng) * 0.05, leanZ = gaussian(rng) * 0.05;
            for (int i = 0; i < 70; ++i) {
                const double x = firework.velocity.x * 0.5 + gaussian(rng) * 0.15 + leanX;
                const double z = firework.velocity.z * 0.5 + gaussian(rng) * 0.15 + leanZ;
                spark({x, firework.velocity.y * 0.5 + Rand() * 0.5, z});
            }
            break;
        }
        }
        Particle flash;
        flash.kind = Kind::Totem;
        flash.pos = flash.prev = firework.at;
        flash.lifetime = 4;
        flash.physics = false;
        flash.fullbright = true;
        flash.flash = true;
        flash.colour = blast.colours.front();
        Enqueue(flash);
    }

    void ParticleSystem::Clear() {
        particles.clear();
        debris.clear();
        totems.clear();
        fireworks.clear();
        criticalEmitters.clear();
    }

    void ParticleSystem::Enchant(Particle& crit) {
        crit.cellX = kMagicCritColumn;
        crit.colour.r *= 0.3f;
        crit.colour.g *= 0.8f;
    }

    void ParticleSystem::EmitCritical(const CriticalEmitter& emitter) {
        for (int i = 0; i < 16 && particles.size() < 6000; ++i) {
            const double x = Rand() * 2 - 1;
            const double y = Rand() * 2 - 1;
            const double z = Rand() * 2 - 1;
            if (x * x + y * y + z * z > 1)
                continue;

            const glm::dvec3 offset{x * emitter.width / 4, (0.5 + y / 4) * emitter.height,
                                    z * emitter.width / 4};
            Particle p;
            Base(p, emitter.feet + offset, glm::dvec3(0));
            p.kind = Kind::Crit;
            p.javaCritical = true;
            p.physics = false;
            p.friction = 0.7f;
            p.gravity = 0.5f;
            p.vel = p.vel * double(0.1f) + glm::dvec3(x, y + 0.2, z) * 0.4;
            p.colour = glm::vec3(Rand() * 0.3f + 0.6f);
            p.quadSize *= 0.75f;
            p.lifetime = std::max(1, int(6.0 / (Rand() * 0.8 + 0.6)));
            p.cellX = kCritColumn;
            p.cellY = kCritRow;
            Step(p, {});

            if (emitter.enchanted)
                Enchant(p);

            Enqueue(p);
        }
    }

    void ParticleSystem::AddJavaCrit(uint64_t entity, const glm::dvec3& feet, float width, float height,
                                     bool enchanted) {
        if (criticalEmitters.size() >= 256 || width <= 0 || height <= 0)
            return;

        criticalEmitters.push_back({entity, feet, width, height, enchanted, 2});
        EmitCritical(criticalEmitters.back());
    }

    void ParticleSystem::AddTotem(std::optional<uint64_t> entity, const glm::dvec3& feet, float width,
                                  float height) {
        if (totems.size() < 256 && width > 0 && height > 0)
            totems.push_back({entity, feet, width, height});
    }

    void ParticleSystem::EmitTotem(TotemEmitter& emitter) {
        for (int i = 0; i < 16; i++) {
            const double x = Rand() * 2.0 - 1.0, y = Rand() * 2.0 - 1.0, z = Rand() * 2.0 - 1.0;
            if (x * x + y * y + z * z > 1.0)
                continue;
            const glm::dvec3 offset(x / 4.0 * emitter.width, (0.5 + y / 4.0) * emitter.height,
                                    z / 4.0 * emitter.width);
            Spawn(Kind::Totem, emitter.feet + offset, glm::dvec3(x, y + 0.2, z));
        }
        emitter.emitted++;
    }

    void ParticleSystem::Tick(const WorldAccess& world, const glm::dvec3& around) {
        // Keep emission order while retiring simultaneous expirations in one pass.
        size_t kept = 0;
        for (auto& emitter : criticalEmitters) {
            const auto feet = world.entityPosition ? world.entityPosition(emitter.entity) : std::nullopt;
            if (!feet)
                continue;
            emitter.feet = *feet;
            EmitCritical(emitter);
            if (--emitter.remaining != 0) {
                if (&criticalEmitters[kept] != &emitter)
                    criticalEmitters[kept] = std::move(emitter);
                ++kept;
            }
        }
        criticalEmitters.resize(kept);

        for (Particle& p : particles)
            Step(p, world);
        // Java adds new particles after the others have moved, so they are first seen where they started.
        std::erase_if(totems, [&](TotemEmitter& totem) {
            if (totem.entity && world.entityPosition)
                totem.feet = world.entityPosition(*totem.entity).value_or(totem.feet);
            if (totem.emitted == 0)
                EmitTotem(totem);
            EmitTotem(totem);
            return totem.emitted >= 30;
        });
        std::erase_if(fireworks, [&](FireworkShow& show) {
            if (!show.waits)
                Blast(show.firework, (*show.firework.blasts)[show.shown++]);
            show.waits = !show.waits;
            return show.shown >= show.firework.blasts->size();
        });
        for (const Particle& spark : pendingTrails)
            if (particles.size() < 6000)
                particles.push_back(spark);
        pendingTrails.clear();
        for (const auto& [at, vel] : pendingSmoke)
            Spawn(Kind::Smoke, at, vel);
        pendingSmoke.clear();
        particles.erase(std::remove_if(particles.begin(), particles.end(),
                                       [](const Particle& p) {
                                           return p.age > p.lifetime;
                                       }),
                        particles.end());
        if (particles.size() > 6000)
            particles.erase(particles.begin(),
                            particles.begin() + static_cast<long>(particles.size() - 6000));
        Ambient(world, around);
    }

    void ParticleSystem::Ambient(const WorldAccess& world, const glm::dvec3& around) {
        // Servers and mods can move the player anywhere, also where blocks have no whole coordinates.
        constexpr double edge = 3.2e7;
        if (!world.level ||
            !(std::abs(around.x) <= edge && std::abs(around.y) <= edge && std::abs(around.z) <= edge))
            return;
        auto& pal = BlockRegistry::Instance();
        const int cx = static_cast<int>(std::floor(around.x)), cy = static_cast<int>(std::floor(around.y)),
                  cz = static_cast<int>(std::floor(around.z));
        const NearbyBlocks nearby(*world.level, cx, cy, cz);
        for (int i = 0; i < 667; i++) {
            const int x = cx + RandInt(16) - RandInt(16), y = cy + RandInt(16) - RandInt(16),
                      z = cz + RandInt(16) - RandInt(16);
            const uint16_t id = nearby.Get(x, y, z);
            if (id == 0)
                continue;
            if (id >= ambientBlocks.size())
                ambientBlocks.resize(static_cast<size_t>(id) + 256);
            auto& ambient = ambientBlocks[id];
            if (!ambient)
                ambient = blocks::find(pal.Name(id)).ambient;
            if (*ambient == blocks::AmbientParticles::None)
                continue;
            const double bx = x + 0.5, bz = z + 0.5;
            using enum blocks::AmbientParticles;
            switch (*ambient) {
            case Torch:
            case SoulTorch: {
                double ox = 0, oz = 0, oy = 0.7;
                const std::string facing = pal.StateString(id, "torch_facing_direction", "top");
                if (facing != "top" && facing != "unknown") {
                    oy = 0.92;
                    ox = facing == "east" ? 0.27 : facing == "west" ? -0.27 : 0;
                    oz = facing == "south" ? 0.27 : facing == "north" ? -0.27 : 0;
                }
                const glm::dvec3 at(bx + ox, y + oy, bz + oz);
                Spawn(Kind::Smoke, at);
                const auto start = particles.size();
                Spawn(Kind::Flame, at);
                if (*ambient == SoulTorch)
                    for (auto j = start; j < particles.size(); ++j) {
                        particles[j].cellX = 2;
                        particles[j].cellY = 3;
                    }
                break;
            }
            case RedstoneTorch: {
                Spawn(Kind::Dust,
                      {bx + (Rand() - 0.5) * 0.2, y + 0.7 + (Rand() - 0.5) * 0.2, bz + (Rand() - 0.5) * 0.2});
                break;
            }
            case Lava: {
                if (nearby.Get(x, y + 1, z) == 0 && RandInt(100) == 0)
                    Spawn(Kind::Lava, {x + Rand(), y + 1.0, z + Rand()});
                break;
            }
            case Fire: {
                for (int n = 0; n < 3; n++)
                    Spawn(Kind::LargeSmoke, {x + Rand(), y + Rand() * 0.5 + 0.5, z + Rand()});
                break;
            }
            case BubbleColumn: {
                if (pal.StateInt(id, "drag_down", 0) == 0) {
                    Spawn(Kind::Bubble, {bx, y + 0.1, bz}, glm::dvec3(0.0, 0.2, 0.0));
                    Spawn(Kind::Bubble, {x + Rand(), y + Rand(), z + Rand()}, glm::dvec3(0.0, 0.2, 0.0));
                    break;
                }
                const auto start = particles.size();
                Spawn(Kind::Bubble, {bx, y + 0.8, z + Rand()}, glm::dvec3(0.0, -0.2, 0.0));
                for (auto j = start; j < particles.size(); ++j) {
                    particles[j].gravity = 0.05f;
                    particles[j].colour = glm::vec3(0.75f, 0.8f, 1.0f);
                }
                break;
            }
            default:
                break;
            }
        }
    }

    void ParticleSystem::Collect(float partial, const WorldAccess& world, std::vector<Quad>& out,
                                 unsigned hiddenKinds) const {
        out.reserve(out.size() + particles.size() + debris.size());
        if (!(hiddenKinds & (1u << static_cast<unsigned>(Kind::Terrain)))) {
            for (const auto& fragment : debris) {
                Quad q = fragment.quad;
                if (world.frustum) {
                    const glm::vec3 c(q.centre);
                    const float r = q.half * 1.415f + .125f;
                    if (!world.frustum->Visible(c.x - r, c.y - r, c.z - r, c.x + r, c.y + r, c.z + r))
                        continue;
                }
                auto colour = fragment.tint;
                if (world.lightLevels) {
                    const auto levels = world.lightLevels(q.centre);
                    q.blockLight = static_cast<int8_t>(levels.x);
                    q.skyLight = static_cast<int8_t>(levels.y);
                } else if (world.light) {
                    colour *= world.light(q.centre);
                }
                q.abgr = Pack(colour, 1);
                out.push_back(q);
            }
        }
        for (const Particle& p : particles) {
            if (p.delay > 0 || (hiddenKinds & (1u << static_cast<unsigned>(p.kind))))
                continue;
            if (p.flicker && p.age >= p.lifetime / 3 && (p.age + p.lifetime) / 3 % 2 != 0)
                continue;

            Quad q;
            q.centre = p.prev + (p.pos - p.prev) * static_cast<double>(partial);
            const float t =
                (static_cast<float>(p.age) + partial) / static_cast<float>(std::max(p.lifetime, 1));
            float size = p.quadSize;
            switch (p.kind) {
            case Kind::Flame:
                size *= 1.0f - t * t * 0.5f;
                break;
            case Kind::Lava:
                size *= 1.0f - t * t;
                break;
            case Kind::Poof:
                size *= 0.5f + t * 0.8f;
                break;
            default:
                break;
            }
            const float flashTime = (static_cast<float>(p.age) + partial - 1.0f) * 0.25f;
            if (p.flash)
                size = 7.1f * std::sin(flashTime * glm::pi<float>());
            q.half = std::max(size, 0.0f);
            if (world.frustum) {
                // Rotation cannot move a corner farther than sqrt(2) half widths.
                const float r = q.half * 1.415f + .125f;
                const glm::vec3 c(q.centre);
                if (!world.frustum->Visible(c.x - r, c.y - r, c.z - r, c.x + r, c.y + r, c.z + r))
                    continue;
            }
            glm::vec3 lit(1.0f);
            if (world.lightLevels) {
                const glm::ivec2 l = p.fullbright ? glm::ivec2(15, 15) : world.lightLevels(q.centre);
                q.blockLight = static_cast<int8_t>(l.x);
                q.skyLight = static_cast<int8_t>(l.y);
            } else if (!p.fullbright && world.light) {
                lit = world.light(q.centre);
            }
            auto colour = p.colour;
            if (p.endColour) {
                const float progress = (float(p.age) + partial) / (float(p.lifetime) + 1.0f);
                colour = glm::mix(colour, *p.endColour, progress);
            }

            float alpha = p.flash ? 0.6f - flashTime * 0.5f : p.alpha;
            if (p.sprite == java::ParticleSprite::Shriek) {
                q.half *= std::clamp(t * 0.75f, 0.f, 1.f);
                alpha *= 1.f - std::clamp(t, 0.f, 1.f);
            }

            q.abgr = Pack(colour * lit, alpha);
            if (p.sprite != java::ParticleSprite::Default) {
                CollectJavaSprite(p, q, out);
                continue;
            }

            if (p.kind == Kind::Terrain) {
                q.terrainTile = p.tile;
                const float cu = std::floor(p.u) / 4.0f, cv = std::floor(p.v) / 4.0f;
                q.u0 = cu;
                q.v0 = cv;
                q.u1 = cu + 0.25f;
                q.v1 = cv + 0.25f;
            } else if (p.flash) {
                q.u0 = 0.25f;
                q.v0 = 0.125f;
                q.u1 = 0.46875f;
                q.v1 = 0.34375f;
            } else {
                int cx = p.cellX, cy = p.cellY;
                if (p.byAge) {
                    cx = GenericColumn(p.age, p.lifetime);
                }
                const float step = 1.0f / 16.0f, inset = 0.0004f;
                q.u0 = cx * step + inset;
                q.v0 = cy * step + inset;
                q.u1 = (cx + 1) * step - inset;
                q.v1 = (cy + 1) * step - inset;
            }
            out.push_back(q);
        }
    }

}
