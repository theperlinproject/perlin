#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace perlin {
    class GameSession;
}

namespace perlin::screen {

    enum class Id : uint8_t {
        Title,
        Disconnect,
        Loading,
        Replay,
        Credits,
        Death,
        Form,
        Inventory,
        Pause,
        Bed,
        Chat,
        Asset,
        Emotes,
    };

    inline constexpr std::size_t kScreenCount = static_cast<std::size_t>(Id::Emotes) + 1;

    // For the log.
    constexpr std::string_view Name(Id id) {
        constexpr std::array<std::string_view, kScreenCount> names = {
            "title screen", "disconnect screen", "loading screen", "replay screen", "credits", "death screen",
            "form",         "inventory",         "pause menu",     "bed screen",    "chat",    "asset screen",
            "emotes"};
        return names[static_cast<std::size_t>(id)];
    }

    inline constexpr std::array<Id, kScreenCount> kUpdateOrder = {
        Id::Title,     Id::Disconnect, Id::Loading, Id::Replay, Id::Credits, Id::Death,  Id::Form,
        Id::Inventory, Id::Pause,      Id::Bed,     Id::Chat,   Id::Asset,   Id::Emotes,
    };

    constexpr bool UpdateOrderIsPermutation() {
        std::array<bool, kScreenCount> seen{};
        for (Id id : kUpdateOrder) {
            if (seen[static_cast<std::size_t>(id)])
                return false;
            seen[static_cast<std::size_t>(id)] = true;
        }
        for (bool b : seen)
            if (!b)
                return false;
        return true;
    }
    static_assert(UpdateOrderIsPermutation(), "kUpdateOrder must list every screen::Id exactly once");

    struct Frame;

    enum class Claim : uint8_t { None, Frame };

    struct Traits {
        bool coversGame = true;
    };

    class Manager;

    class Screen {
    public:
        explicit Screen(Id id, Traits traits = {}) : id(id), traits(traits) {}
        virtual ~Screen() = default;
        Screen(const Screen&) = delete;
        Screen& operator=(const Screen&) = delete;

        Id GetId() const {
            return id;
        }
        const Traits& GetTraits() const {
            return traits;
        }

        virtual bool IsOpen() const {
            return open;
        }
        virtual Claim Update(Frame& frame) = 0;
        // Finishes what the player was doing. The manager closes the screen.
        virtual void Leave(GameSession*) {}

    private:
        friend class Manager;
        Id id;
        Traits traits;
        bool open = false;
    };

}
