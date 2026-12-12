#pragma once
#include <functional>
#include <string>

namespace perlin::ios {

    using DocumentSelected = std::function<void(const char*)>;
    bool PickDocument(const std::string& kind, DocumentSelected done);
}
