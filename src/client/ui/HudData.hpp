#pragma once
#include "client/systems/hud/HudState.hpp"
#include "client/ui/UiLayout.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace perlin::ui {
    // Keep reads for the lifetime of the evaluated tree. An incremental pass can
    // reuse a control without asking the host for its bindings again.
    struct HudBindingReads {
        bool sidebarTitle = false, playerNames = false, scores = false;
        bool bossNames = false, bossProgress = false;
        bool chat = false, helper = false;
        bool operator==(const HudBindingReads&) const = default;
    };

    class HudData final : public UiData {
    public:
        explicit HudData(const HudState& state) : s(state) {}

        static constexpr std::string_view kTipBackground = "$item_text_background_alpha";
        // See TipBackground.
        std::optional<double> tipBackground;

        bool Global(const std::string& name, json::Value& out) const override;
        int CollectionSize(const std::string& collection) const override;
        bool CollectionValue(const std::string& collection, int index, const std::string& binding,
                             json::Value& out) const override;
        std::vector<FactoryItem> Factory(const std::string& name) const override;
        const HudBindingReads& Reads() const {
            return reads;
        }
        void ResetReads() {
            reads = {};
        }

    private:
        const HudState& s;
        mutable HudBindingReads reads;
    };

    void PrepareHudBindings(Node& node);
    // Leaves out what stands in the panels of the HUD that are hidden, and returns how many can be.
    size_t DeferHiddenPanels(Node& root);
    Vars EngineRootVariables();
    // Bedrock fills $container_title with the container's raw name: there is no title binding.
    Vars ChestTitleVariables(const std::string& title);

    // The parts of the state that bindings read, in the order of the signature.
    enum class HudPart : uint8_t {
        Player,
        Hotbar,
        ItemName,
        ActionBar,
        Tip,
        Title,
        Fades,
        BossBars,
        Lists,
        Count
    };
    // The opacity that the interface files give the background of a tip.
    std::optional<double> TipBackground(UiLibrary& library);
    std::string_view HudPartName(HudPart part);

    struct HudSignatures {
        uint64_t layout = 0;
        uint64_t scene = 0;
        // Each contains the ones before it: the first that differs is what changed.
        std::array<uint64_t, static_cast<size_t>(HudPart::Count)> parts{};

        HudPart FirstChange(const HudSignatures& before) const {
            const auto at = std::ranges::mismatch(parts, before.parts).in1;
            return static_cast<HudPart>(at - parts.begin());
        }
    };
    HudSignatures ComputeHudSignatures(const HudState& s, const HudBindingReads* reads = nullptr);
    inline uint64_t HudSignature(const HudState& s) {
        return ComputeHudSignatures(s).scene;
    }
}
