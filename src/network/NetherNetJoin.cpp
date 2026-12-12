#include "network/NetherNetJoin.hpp"
#include "util/Json.hpp"

namespace perlin::nethernet {
    std::optional<NetherNetServerInfo> ParseJoinAdvertisement(std::string_view body) {
        // An empty success confirms reachability only. ApplyJoinProfile selects
        // the client version separately and preserves the missing advertisement.
        if (body.find_first_not_of(" \t\r\n") == std::string_view::npos)
            return NetherNetServerInfo{};
        return json::Read<NetherNetServerInfo>(body);
    }
}
