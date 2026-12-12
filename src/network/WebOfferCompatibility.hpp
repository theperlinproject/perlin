#pragma once
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace perlin::nethernet {
    // Some signaling implementations parse SDP more narrowly than browsers.
    // Keep every candidate, credential, fingerprint and negotiated SCTP field.
    // Strip optional browser-only metadata only for a single data-only offer.
    inline std::string CompatibleWebOffer(std::string_view sdp) {
        std::istringstream input{std::string(sdp)};
        std::vector<std::string> lines;
        std::string line;
        int media = 0;
        bool dataOnly = true;
        while (std::getline(input, line)) {
            while (!line.empty() && line.back() == '\r')
                line.pop_back();
            if (line.starts_with("m=")) {
                ++media;
                dataOnly &=
                    line.starts_with("m=application ") && line.find("webrtc-datachannel") != line.npos;
            }
            if (!line.empty())
                lines.push_back(line);
        }
        if (media != 1 || !dataOnly)
            return std::string(sdp);
        std::string result;
        for (auto& l : lines) {
            if (l == "a=extmap-allow-mixed" || l.starts_with("a=msid-semantic:"))
                continue;
            if (l.starts_with("a=ice-options:")) {
                // Trickle is the standard option used by the native client;
                // the offer is fully gathered, so renomination is unnecessary.
                if (l.find("trickle") != l.npos)
                    l = "a=ice-options:trickle";
                else {
                    result += l + "\r\n";
                    continue;
                }
            }
            if (l.starts_with("a=candidate:")) {
                std::istringstream fields(l);
                std::vector<std::string> tokens;
                for (std::string token; fields >> token;)
                    tokens.push_back(std::move(token));
                if (tokens.size() >= 8 && tokens[6] == "typ" && (tokens.size() - 8) % 2 == 0) {
                    l.clear();
                    for (size_t i = 0; i < 8; ++i)
                        l += (i ? " " : "") + tokens[i];
                    for (size_t i = 8; i + 1 < tokens.size(); i += 2) {
                        if (tokens[i] == "network-id" || tokens[i] == "network-cost" ||
                            tokens[i] == "generation")
                            continue;
                        l += " " + tokens[i] + " " + tokens[i + 1];
                    }
                }
            }
            result += l + "\r\n";
        }
        return result;
    }
}
