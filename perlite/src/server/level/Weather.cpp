#include "server/level/Weather.hpp"

#include "network/session/Session.hpp"
#include "server/level/Dimensions.hpp"
#include "server/level/GameRules.hpp"
#include "server/player/PlayerList.hpp"
#include "world/actor/BlockShape.hpp"
#include "world/actor/projectile/WeatherRules.hpp"
#include "world/level/block/Waterlog.hpp"

#include <algorithm>

namespace perlin::server {
    Weather::Weather(const GameRules& rules, const Dimensions& dimensions, const PlayerList& players)
        : rules(rules), dimensions(dimensions), players(players) {}

    void Weather::Set(Kind next, int durationTicks) {
        kind = next;
        ticksLeft = durationTicks;
        for (Session* s : players.InGame())
            s->SendWeather(Raining(), Thundering());
    }

    void Weather::Restore(bool raining, bool thundering) {
        kind = !raining ? Kind::Clear : thundering ? Kind::Thunder : Kind::Rain;
    }

    void Weather::Tick() {
        const bool cycle = rules.Value("doweathercycle") != 0;
        std::uniform_int_distribution<int> clearSpell(12000, 180000), wetSpell(12000, 24000), roll(0, 99);
        if (ticksLeft <= 0) {
            if (cycle)
                ticksLeft = Raining() ? wetSpell(rng) : clearSpell(rng);
            return;
        }
        if (--ticksLeft > 0)
            return;
        if (Raining())
            Set(Kind::Clear, cycle ? clearSpell(rng) : 0);
        else if (cycle)
            Set(roll(rng) < 30 ? Kind::Thunder : Kind::Rain, wetSpell(rng));
    }

    bool Weather::RainAt(int dimension, double x, double y, double z) const {
        const auto* world = dimensions.Loaded(dimension);
        if (dimension != kOverworld || !Raining() || !world)
            return false;
        const BlockPos at = BlockPos::Containing(dimension, x, y, z);
        const auto range = RangeOf(dimension);
        const auto* column = world->Column(at.x >> 4, at.z >> 4);
        if (!column || at.y < range.minY ||
            !weather::RainBiome(column->BlockNetBiome(at.x & 15, std::min(at.y, range.MaxY()), at.z & 15),
                                at.y))
            return false;
        return weather::OpenSky(at.y, range.MaxY(), [&](int above) {
            const uint16_t block = column->Get(at.x & 15, above, at.z & 15);
            return BlockSolid(block) || BlockLiquid(block);
        });
    }

    bool Weather::DryAt(const BlockPos& at) const {
        const auto* world = dimensions.Loaded(at.dimension);
        const auto range = RangeOf(at.dimension);
        const auto* column = world ? world->Column(at.x >> 4, at.z >> 4) : nullptr;
        return at.dimension == kOverworld && column && at.y >= range.minY && at.y <= range.MaxY() &&
               weather::DryBiome(column->BlockNetBiome(at.x & 15, at.y, at.z & 15));
    }

    bool Weather::WetAt(int dimension, double x, double feet, double head, double z) const {
        const auto* world = dimensions.Loaded(dimension);
        const BlockPos low = BlockPos::Containing(dimension, x, feet, z);
        const auto* column = world ? world->Column(low.x >> 4, low.z >> 4) : nullptr;
        if (!column)
            return false;
        const auto range = RangeOf(dimension);
        const int top = std::min(range.MaxY(), static_cast<int>(std::floor(head)));
        for (int y = std::max(range.minY, low.y); y <= top; ++y)
            if (waterlog::IsWater(column->Get(low.x & 15, y, low.z & 15)) ||
                waterlog::IsWater(column->GetLiquid(low.x & 15, y, low.z & 15)))
                return true;
        return RainAt(dimension, x, head, z);
    }
}
