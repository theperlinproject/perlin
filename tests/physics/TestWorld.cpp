#include "TestWorld.hpp"
BlockShape TestWorld::Query(int x, int y, int z) const {
    return fn(x, y, z);
}

bool TestWorld::CollisionChunkReady(int x, int z) const {
    return ready ? ready(x, z) : true;
}

bds::TerrainHeightLimits TestWorld::CollisionHeightLimits() const {
    return limits;
}
bool Near(double a, double b, double eps) {
    return std::fabs(a - b) <= eps;
}

BlockShape Full() {
    BlockShape s;
    s.boxes.push_back({0, 0, 0, 1, 1, 1});
    return s;
}

BlockShape Slab(double h) {
    BlockShape s;
    s.boxes.push_back({0, 0, 0, 1, h, 1});
    return s;
}
