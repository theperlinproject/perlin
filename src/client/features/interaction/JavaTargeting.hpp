#pragma once
#include <cstdint>
namespace perlin {
    class GameSession;
}
namespace perlin::interaction::targeting {
    bool BorderContains(GameSession& live, int x, int z);
    uint16_t RawAt(GameSession& live, int x, int y, int z);

}
