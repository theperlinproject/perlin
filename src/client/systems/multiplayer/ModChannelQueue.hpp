#pragma once
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>
namespace perlin {
    // Session-owned queue. Caller provides synchronization. Bound bytes as well
    // as message count; the old count-only cap allowed up to 1 GiB of payloads.
    class ModChannelQueue {
    public:
        struct Message {
            std::string id, data;
        };
        static constexpr size_t MaxMessages = 256;
        static constexpr size_t MaxBytes = 2u << 20;
        static constexpr size_t MaxPayload = 1u << 20;
        bool Push(std::string_view id, std::string_view data) {
            if (!id.starts_with("perlin:") || id.size() <= 7 || id.size() > 71 || data.size() > MaxPayload)
                return false;
            const size_t cost = id.size() + data.size() + sizeof(Message);
            if (messages.size() >= MaxMessages || cost > MaxBytes - bytes)
                return false;
            messages.push_back({std::string(id), std::string(data)});
            bytes += cost;
            return true;
        }
        std::vector<Message> Take() {
            std::vector<Message> out;
            out.swap(messages);
            bytes = 0;
            return out;
        }
        void Clear() {
            messages.clear();
            bytes = 0;
        }
        size_t Bytes() const {
            return bytes;
        }

    private:
        std::vector<Message> messages;
        size_t bytes = 0;
    };
}
