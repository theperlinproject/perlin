#pragma once
#include <array>
#include <cstdint>
#include <map>
#include <tuple>
#include <vector>

namespace perlin {
    class Level;

    // A piece of a beacon's light with one colour. The pieces stand on each other, from the beacon up.
    struct BeamSegment {
        int height = 0;
        std::array<float, 3> color{1.0f, 1.0f, 1.0f};
        bool operator==(const BeamSegment&) const = default;
    };

    struct BeaconShape {
        int layers = 0;
        std::vector<BeamSegment> beam; // empty while something shuts out the light
    };

    // The layers of metal or gems below a beacon, and the colours that the glass above gives its light.
    BeaconShape ShapeOfBeacon(const Level& level, int x, int y, int z);

    // The shapes of the beacons in view, looked at again every four seconds like the game does.
    class BeaconShapes {
    public:
        const BeaconShape& At(const Level& level, int x, int y, int z, double seconds);

    private:
        struct Known {
            BeaconShape shape;
            double looked = 0, used = 0;
        };
        std::map<std::tuple<int, int, int>, Known> known;
        uint64_t world = 0;
    };
}
