#ifndef __EMSCRIPTEN__
#include "network/FriendWorldDirectory.hpp"
#include "util/Strings.hpp"
#include <cctype>
#include <cstring>
namespace perlin::friendworld::directory {
    std::string QuoteBigIds(const std::string& body) {
        static const char* const kKeys[] = {"\"NetherNetId\"", "\"RakNetGUID\""};
        std::string out = body;
        for (const char* key : kKeys) {
            size_t at = 0;
            while ((at = out.find(key, at)) != std::string::npos) {
                size_t i = at + std::strlen(key);
                while (i < out.size() && (out[i] == ' ' || out[i] == ':'))
                    i++;
                size_t j = i;
                while (j < out.size() && std::isdigit(static_cast<unsigned char>(out[j])))
                    j++;
                if (j > i) {
                    out.insert(j, "\"");
                    out.insert(i, "\"");
                    j += 2;
                }
                at = j;
            }
        }
        return out;
    }

    http::Response Mpsd(const char* method, const std::string& path, const std::string& body,
                        const std::string& authorization, const std::map<std::string, std::string>& extra) {
        std::map<std::string, std::string> headers{{"Authorization", authorization},
                                                   {"x-xbl-contract-version", "107"},
                                                   {"Accept", "application/json"}};
        for (const auto& [k, v] : extra)
            headers[k] = v;
        return http::Request("sessiondirectory.xboxlive.com", 443, true, method, path, body,
                             "application/json", headers, 20);
    }

    std::string Failure(const http::Response& r, const char* what) {
        if (r.status == 0)
            return std::string("could not reach ") + what;
        std::string text = std::string(what) + " answered HTTP " + std::to_string(r.status);
        if (auto doc = json::Document::Parse(r.body)) {
            for (const char* key : {"description", "errorMsg", "message"})
                if (doc->root()[key].isString() && !doc->root()[key].str().empty()) {
                    text += ": " + doc->root()[key].str();
                    break;
                }
        }
        return text;
    }

    bool PickConnection(const json::View custom, Connection& out) {
        bool found = false;
        for (const json::View c : custom["SupportedConnections"].items()) {
            const int type = c["ConnectionType"].integer();
            Connection candidate;
            candidate.type = type;
            if (type == kConnectionJsonRpc)
                candidate.hostNetworkId = str::Lower(c["PmsgId"].str());
            else if (type == kConnectionWebSocket)
                candidate.hostNetworkId = c["RakNetGUID"].text();
            else
                continue;
            if (candidate.hostNetworkId.empty() ||
                candidate.hostNetworkId == "00000000-0000-0000-0000-000000000000")
                continue;
            if (!found || candidate.type == kConnectionJsonRpc) {
                out = candidate;
                found = true;
            }
        }
        return found;
    }

    std::string SessionPath(std::string location) {
        const size_t scheme = location.find("://");
        if (scheme != std::string::npos) {
            const size_t slash = location.find('/', scheme + 3);
            location = slash == std::string::npos ? "/" : location.substr(slash);
        }
        return location;
    }

}
#endif
