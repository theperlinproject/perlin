#include "client/systems/particle/ParticleSystem.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace perlin::particle {
    namespace {
        using Sprite = java::ParticleSprite;
        constexpr int cell = 32;
        constexpr std::array<int, 8> frames{0, 7, 4, 11, 1, 16, 8, 1};

        float Band(float distance, float width) {
            return std::clamp((width - std::abs(distance)) * 24.f, 0.f, 1.f);
        }

        // Original pixel masks. The sheet has one row per effect, with unused
        // cells kept transparent to avoid bleeding between different cycles.
        float Coverage(Sprite sprite, float x, float y, float t) {
            const float radius = std::sqrt(x * x + y * y);
            const float angle = std::atan2(y, x);
            switch (sprite) {
            case Sprite::SculkCharge: {
                const float arc = 0.53f + 0.13f * std::cos(3 * angle - t * 5);
                const float glow = Band(radius - arc, 0.14f);
                const float core = Band(std::abs(x) + std::abs(y), 0.34f - 0.2f * t);
                return std::max(glow, core) * (1.f - 0.7f * t);
            }
            case Sprite::SculkPop: {
                const float rays = std::abs(std::cos(angle * 4));
                return Band(radius - 0.15f - 0.6f * t, 0.18f) * rays * rays * (1.f - 0.75f * t);
            }
            case Sprite::SculkSoul: {
                const float sway = 0.14f * std::sin(y * 6 + t * 7);
                const float width = 0.48f + 0.32f * y;
                const float flame = Band((x - sway) / width, 1.f - std::abs(y + 0.04f));
                return flame * (0.7f + 0.3f * std::cos(t * 9)) * (1.f - t * t);
            }
            case Sprite::Shriek: {
                const float wave = 0.76f + 0.08f * std::cos(4 * angle);
                return std::max(Band(radius - wave, 0.08f), 0.55f * Band(radius - wave + 0.23f, 0.06f));
            }
            case Sprite::SonicBoom: {
                const float edge = 0.12f + 0.76f * t;
                const float shock = Band(radius - edge, 0.17f - 0.09f * t);
                const float echo = Band(radius - edge + 0.25f, 0.08f);
                return std::max(shock, echo * 0.6f) * (1.f - t * t);
            }
            case Sprite::Sweep: {
                const float arc = y + 0.31f - 0.72f * x * x;
                const float taper = std::max(0.f, 1.f - x * x);
                const float moving = Band(x + 0.75f - 1.5f * t, 1.05f);
                return Band(arc, 0.25f * taper) * moving * (1.f - t * t);
            }
            case Sprite::Vibration:
                return Band(std::abs(x) + std::abs(y) - 0.66f, 0.12f);

            default:
                return 0;
            }
        }
    }

    std::vector<uint8_t> JavaParticlePixels() {
        std::vector<uint8_t> pixels(javaSheetWidth * javaSheetHeight * 4);
        for (size_t row = 1; row < frames.size(); ++row) {
            for (int frame = 0; frame < frames[row]; ++frame) {
                const float t = float(frame) / std::max(1, frames[row] - 1);
                for (int y = 0; y < cell; ++y) {
                    for (int x = 0; x < cell; ++x) {
                        const float u = (x + 0.5f) * 2 / cell - 1;
                        const float v = (y + 0.5f) * 2 / cell - 1;
                        const float alpha = Coverage(Sprite(row), u, v, t);
                        const size_t index = 4 * ((row * cell + y) * javaSheetWidth + frame * cell + x);
                        pixels[index] = 255;
                        pixels[index + 1] = 255;
                        pixels[index + 2] = 255;
                        pixels[index + 3] = uint8_t(std::clamp(alpha, 0.f, 1.f) * 255);
                    }
                }
            }
        }

        return pixels;
    }

    void ParticleSystem::SpawnJavaSprite(const java::ParticleBurst& burst, const glm::dvec3& position,
                                         const glm::dvec3& velocity) {
        Particle p;
        p.kind = Kind::Dust;
        p.sprite = burst.sprite;
        p.pos = p.prev = position;
        p.fullbright = true;
        p.physics = false;

        switch (p.sprite) {
        case Sprite::SculkCharge:
        case Sprite::SculkPop:
        case Sprite::SculkSoul:
            Base(p, position, velocity);
            p.friction = 0.96f;
            p.colour = {0.24f, 0.96f, 0.92f};
            if (p.sprite == Sprite::SculkSoul) {
                p.quadSize *= 1.5f;
                p.vel = p.vel * double(0.01f) + velocity;
                p.lifetime = int(8.0 / (Rand() * 0.8 + 0.2)) + 4;
                for (int axis = 0; axis < 3; ++axis) {
                    const float first = Rand();
                    p.pos[axis] += (first - Rand()) * 0.05f;
                }
            } else {
                p.vel = velocity;
                if (p.sprite == Sprite::SculkCharge) {
                    p.roll = burst.roll;
                    p.quadSize *= 1.5f;
                    p.lifetime = 8 + RandInt(12);
                } else {
                    p.lifetime = 6 + RandInt(4);
                }
            }
            break;

        case Sprite::Shriek:
            p.delay = burst.delay;
            p.lifetime = 30;
            p.quadSize = 0.85f;
            p.vel.y = 0.1;
            break;

        case Sprite::SonicBoom:
            p.lifetime = 16;
            p.quadSize = 1.5f;
            p.colour = glm::vec3(0.42f, 0.98f, 1.f) * (0.4f + Rand() * 0.6f);
            break;

        case Sprite::Sweep:
            p.lifetime = 4;
            p.quadSize = 1.f - float(velocity.x) * 0.5f;
            p.colour = glm::vec3(0.4f + Rand() * 0.6f);
            break;

        case Sprite::Vibration:
            if (!burst.vibration)
                return;

            p.vibration = burst.vibration;
            p.lifetime = burst.vibration->ticks;
            p.quadSize = 0.3f;
            p.colour = {0.6f, 1.f, 0.98f};
            break;

        default:
            return;
        }

        particles.push_back(std::move(p));
    }

    void ParticleSystem::CollectJavaSprite(const Particle& p, Quad quad, std::vector<Quad>& out) const {
        const int row = int(p.sprite);
        const int frame = int(int64_t(p.age) * (frames[row] - 1) / std::max(1, p.lifetime));
        quad.terrainTile = javaParticleSheet;
        quad.u0 = (frame * cell + 0.5f) / javaSheetWidth;
        quad.v0 = (row * cell + 0.5f) / javaSheetHeight;
        quad.u1 = ((frame + 1) * cell - 0.5f) / javaSheetWidth;
        quad.v1 = ((row + 1) * cell - 0.5f) / javaSheetHeight;
        quad.roll = p.roll;

        if (p.sprite == Sprite::Shriek) {
            quad.shriekFace = 1;
            out.push_back(quad);
            quad.shriekFace = -1;
        }

        out.push_back(quad);
    }
}
