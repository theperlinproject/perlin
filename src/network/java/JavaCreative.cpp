#include "network/java/JavaCreative.hpp"

#include "network/java/1.8.9/JavaCreative189.hpp"
#include "network/java/JavaWindows.hpp"

namespace perlin::java {
    namespace {
        Slot CatalogStack(const creative189::Entry& entry) {
            if (entry.ench == 255)
                return EncodeSlot(entry.id, 1, entry.meta, nullptr);

            auto enchantment = Nbt::MakeCompound();
            enchantment.Set("lvl", Nbt::MakeShort(entry.level));
            enchantment.Set("id", Nbt::MakeShort(entry.ench));

            auto list = Nbt::MakeList(Nbt::Compound);
            list.list.push_back(std::move(enchantment));
            auto tag = Nbt::MakeCompound();
            tag.Set("StoredEnchantments", std::move(list));
            return EncodeSlot(entry.id, 1, entry.meta, &tag);
        }
    }

    std::vector<Slot> BuildCreativeTab(int tab, int shieldId) {
        if (tab < 0 || tab >= static_cast<int>(std::size(creative189::kTabs)))
            return {};

        const auto& group = creative189::kTabs[tab];
        std::vector<Slot> items;
        items.reserve(group.count + 1);
        for (int i = 0; i < group.count; ++i)
            items.push_back(CatalogStack(creative189::kEntries[group.first + i]));

        if (shieldId > 0 && (group.key == std::string_view("itemGroup.combat") ||
                             group.key == std::string_view("itemGroup.search")))
            items.push_back(MakeStack(shieldId, 1, 0));

        return items;
    }
}
