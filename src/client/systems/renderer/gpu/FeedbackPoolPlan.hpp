#pragma once
#include <cstddef>
#include <cstdint>
#include <span>

namespace perlin::gpu {
    // All consumers of a feedback snapshot are recorded before the next
    // pass. Different sources within the same pass must have distinct storage.
    template <class Slot, class Compatible, class SameSource>
    size_t FindFeedbackSlot(std::span<const Slot> slots, uint64_t serial, Compatible compatible,
                            SameSource sameSource) {
        size_t available = slots.size();
        for (size_t i = 0; i < slots.size(); ++i) {
            const Slot& slot = slots[i];
            if (!compatible(slot))
                continue;
            if (slot.serial == serial) {
                if (sameSource(slot))
                    return i;
            } else if (available == slots.size())
                available = i;
        }
        return available;
    }
}
