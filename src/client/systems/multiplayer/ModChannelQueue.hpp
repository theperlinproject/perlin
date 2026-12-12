#pragma once
#include <cstddef>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace perlin {
    // The network thread publishes bounded messages for the mod host to take in batches.
    class ModChannelQueue {
    public:
        struct Message {
            std::string id, data;
        };
        static constexpr size_t MaxMessages = 256;
        static constexpr size_t MaxBytes = 2u << 20;
        static constexpr size_t MaxPayload = 1u << 20;

        bool Push(std::string_view id, std::string_view data);
        std::vector<Message> Take();
        void Clear();
        size_t Bytes() const;

    private:
        mutable std::mutex mutex;
        std::vector<Message> messages;
        size_t bytes = 0;
    };
}
