#pragma once
// Client-side logic of the Java 1.8.9 screens that vanilla drives with custom payloads or
// container properties: enchanting (C11), anvil renaming (MC|ItemName), beacon effects
// (MC|Beacon), villager trades (MC|TrList / MC|TrSel and InventoryMerchant's result),
// book editing and signing (MC|BEdit / MC|BSign) and command blocks (MC|AdvCdm).
// Everything here is pure data handling so it can be checked without a client.
#include "network/java/JavaInventory.hpp"

#include <algorithm>
#include <cctype>
#include <span>
#include <cstdio>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace perlin::java {
    // ---------------------------------------------------------------- NBT tree
    struct NbtField;
    struct Nbt {
        enum Type : uint8_t {
            End = 0,
            Byte,
            Short,
            Int,
            Long,
            Float,
            Double,
            ByteArray,
            String,
            List,
            Compound,
            IntArray
        };
        uint8_t type = End;
        int64_t i = 0;
        double d = 0;
        std::string s;
        std::vector<uint8_t> bytes;
        std::vector<int32_t> ints;
        uint8_t listType = End;
        std::vector<Nbt> list;
        std::vector<NbtField> compound; // a vector of an incomplete type, completed below

        static inline Nbt MakeString(std::string v);
        static inline Nbt MakeShort(int v);
        static inline Nbt MakeCompound();
        static inline Nbt MakeList(uint8_t element);
        inline const Nbt* Find(std::string_view key) const;
        inline Nbt* Find(std::string_view key);
        // NBTTagCompound.setTag replaces an existing key in place.
        inline void Set(std::string key, Nbt value);
        inline bool operator==(const Nbt& o) const;
    };
    struct NbtField {
        std::string key;
        Nbt value;
    };
    inline Nbt Nbt::MakeString(std::string v) {
        Nbt n;
        n.type = String;
        n.s = std::move(v);
        return n;
    }
    inline Nbt Nbt::MakeShort(int v) {
        Nbt n;
        n.type = Short;
        n.i = static_cast<int16_t>(v);
        return n;
    }
    inline Nbt Nbt::MakeCompound() {
        Nbt n;
        n.type = Compound;
        return n;
    }
    inline Nbt Nbt::MakeList(uint8_t element) {
        Nbt n;
        n.type = List;
        n.listType = element;
        return n;
    }
    inline const Nbt* Nbt::Find(std::string_view key) const {
        for (const auto& f : compound)
            if (f.key == key)
                return &f.value;
        return nullptr;
    }
    inline Nbt* Nbt::Find(std::string_view key) {
        for (auto& f : compound)
            if (f.key == key)
                return &f.value;
        return nullptr;
    }
    inline void Nbt::Set(std::string key, Nbt value) {
        if (Nbt* at = Find(key)) {
            *at = std::move(value);
            return;
        }
        compound.push_back(NbtField{std::move(key), std::move(value)});
    }
    inline bool Nbt::operator==(const Nbt& o) const {
        if (type != o.type)
            return false;
        switch (type) {
        case Byte:
        case Short:
        case Int:
        case Long:
            return i == o.i;
        case Float:
        case Double:
            return d == o.d;
        case ByteArray:
            return bytes == o.bytes;
        case IntArray:
            return ints == o.ints;
        case String:
            return s == o.s;
        case List:
            if (listType != o.listType || list.size() != o.list.size())
                return false;
            for (size_t k = 0; k < list.size(); ++k)
                if (!(list[k] == o.list[k]))
                    return false;
            return true;
        case Compound: {
            // NBTTagCompound.equals compares the tag maps, independent of order.
            if (compound.size() != o.compound.size())
                return false;
            for (const auto& f : compound) {
                const Nbt* w = o.Find(f.key);
                if (!w || !(*w == f.value))
                    return false;
            }
            return true;
        }
        default:
            return true;
        }
    }

    // DataInput.readUTF / DataOutput.writeUTF use modified UTF-8.
    inline std::string FromModifiedUtf8(std::span<const uint8_t> in) {
        std::string out;
        out.reserve(in.size());
        std::u16string units;
        for (size_t at = 0; at < in.size();) {
            const uint8_t a = in[at];
            char16_t c = 0;
            if (a < 0x80) {
                c = a;
                at += 1;
            } else if ((a & 0xE0) == 0xC0 && at + 1 < in.size()) {
                c = static_cast<char16_t>(((a & 0x1F) << 6) | (in[at + 1] & 0x3F));
                at += 2;
            } else if ((a & 0xF0) == 0xE0 && at + 2 < in.size()) {
                c = static_cast<char16_t>(((a & 0x0F) << 12) | ((in[at + 1] & 0x3F) << 6) |
                                          (in[at + 2] & 0x3F));
                at += 3;
            } else {
                c = u'\uFFFD';
                at += 1;
            }
            units.push_back(c);
        }
        for (size_t k = 0; k < units.size(); ++k) {
            uint32_t cp = units[k];
            if (cp >= 0xD800 && cp < 0xDC00 && k + 1 < units.size() && units[k + 1] >= 0xDC00 &&
                units[k + 1] < 0xE000) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (units[k + 1] - 0xDC00);
                ++k;
            }
            if (cp < 0x80)
                out += static_cast<char>(cp);
            else if (cp < 0x800) {
                out += static_cast<char>(0xC0 | (cp >> 6));
                out += static_cast<char>(0x80 | (cp & 0x3F));
            } else if (cp < 0x10000) {
                out += static_cast<char>(0xE0 | (cp >> 12));
                out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                out += static_cast<char>(0x80 | (cp & 0x3F));
            } else {
                out += static_cast<char>(0xF0 | (cp >> 18));
                out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
                out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                out += static_cast<char>(0x80 | (cp & 0x3F));
            }
        }
        return out;
    }
    // UTF-8 to UTF-16 code units (invalid bytes become U+FFFD).
    inline std::u16string Utf16(std::string_view s) {
        std::u16string out;
        for (size_t at = 0; at < s.size();) {
            const auto b = static_cast<uint8_t>(s[at]);
            uint32_t cp = 0xFFFD;
            size_t len = 1;
            if (b < 0x80)
                cp = b;
            else if ((b & 0xE0) == 0xC0 && at + 1 < s.size()) {
                cp = ((b & 0x1F) << 6) | (s[at + 1] & 0x3F);
                len = 2;
            } else if ((b & 0xF0) == 0xE0 && at + 2 < s.size()) {
                cp = ((b & 0x0F) << 12) | ((s[at + 1] & 0x3F) << 6) | (s[at + 2] & 0x3F);
                len = 3;
            } else if ((b & 0xF8) == 0xF0 && at + 3 < s.size()) {
                cp = ((b & 0x07) << 18) | ((s[at + 1] & 0x3F) << 12) | ((s[at + 2] & 0x3F) << 6) |
                     (s[at + 3] & 0x3F);
                len = 4;
            }
            at += len;
            if (cp >= 0x10000) {
                cp -= 0x10000;
                out.push_back(static_cast<char16_t>(0xD800 + (cp >> 10)));
                out.push_back(static_cast<char16_t>(0xDC00 + (cp & 0x3FF)));
            } else
                out.push_back(static_cast<char16_t>(cp));
        }
        return out;
    }
    inline std::string Utf8(std::u16string_view s) {
        std::string out;
        for (size_t k = 0; k < s.size(); ++k) {
            uint32_t cp = s[k];
            if (cp >= 0xD800 && cp < 0xDC00 && k + 1 < s.size() && s[k + 1] >= 0xDC00 && s[k + 1] < 0xE000) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (s[k + 1] - 0xDC00);
                ++k;
            }
            if (cp < 0x80)
                out += static_cast<char>(cp);
            else if (cp < 0x800) {
                out += static_cast<char>(0xC0 | (cp >> 6));
                out += static_cast<char>(0x80 | (cp & 0x3F));
            } else if (cp < 0x10000) {
                out += static_cast<char>(0xE0 | (cp >> 12));
                out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                out += static_cast<char>(0x80 | (cp & 0x3F));
            } else {
                out += static_cast<char>(0xF0 | (cp >> 18));
                out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
                out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                out += static_cast<char>(0x80 | (cp & 0x3F));
            }
        }
        return out;
    }
    inline std::vector<uint8_t> ToModifiedUtf8(std::string_view s) {
        std::vector<uint8_t> out;
        for (char16_t c : Utf16(s)) {
            if (c != 0 && c < 0x80)
                out.push_back(static_cast<uint8_t>(c));
            else if (c < 0x800) {
                out.push_back(static_cast<uint8_t>(0xC0 | (c >> 6)));
                out.push_back(static_cast<uint8_t>(0x80 | (c & 0x3F)));
            } else {
                out.push_back(static_cast<uint8_t>(0xE0 | (c >> 12)));
                out.push_back(static_cast<uint8_t>(0x80 | ((c >> 6) & 0x3F)));
                out.push_back(static_cast<uint8_t>(0x80 | (c & 0x3F)));
            }
        }
        return out;
    }

    inline bool ReadNbtPayload(Reader& in, uint8_t type, Nbt& out, int depth = 0) {
        if (depth > 512 || !in.ok)
            return false;
        out = {};
        out.type = type;
        switch (type) {
        case Nbt::Byte:
            out.i = static_cast<int8_t>(in.U8());
            break;
        case Nbt::Short:
            out.i = static_cast<int16_t>(in.U16());
            break;
        case Nbt::Int:
            out.i = static_cast<int32_t>(in.U32());
            break;
        case Nbt::Long:
            out.i = static_cast<int64_t>(in.U64());
            break;
        case Nbt::Float:
            out.d = in.F32();
            break;
        case Nbt::Double:
            out.d = in.F64();
            break;
        case Nbt::ByteArray: {
            const auto n = static_cast<int32_t>(in.U32());
            if (n < 0 || static_cast<size_t>(n) > in.Remaining())
                return false;
            auto b = in.Raw(static_cast<size_t>(n));
            out.bytes.assign(b.begin(), b.end());
            break;
        }
        case Nbt::IntArray: {
            const auto n = static_cast<int32_t>(in.U32());
            if (n < 0 || static_cast<size_t>(n) > in.Remaining() / 4)
                return false;
            out.ints.resize(static_cast<size_t>(n));
            for (auto& v : out.ints)
                v = static_cast<int32_t>(in.U32());
            break;
        }
        case Nbt::String: {
            auto b = in.Raw(in.U16());
            out.s = FromModifiedUtf8(b);
            break;
        }
        case Nbt::List: {
            out.listType = in.U8();
            const auto n = static_cast<int32_t>(in.U32());
            if (n < 0 || out.listType > 11 || static_cast<size_t>(n) > in.Remaining() + 1)
                return false;
            out.list.resize(static_cast<size_t>(n));
            for (auto& e : out.list)
                if (!ReadNbtPayload(in, out.listType, e, depth + 1))
                    return false;
            break;
        }
        case Nbt::Compound:
            for (;;) {
                const uint8_t t = in.U8();
                if (!in.ok)
                    return false;
                if (t == Nbt::End)
                    break;
                auto key = FromModifiedUtf8(in.Raw(in.U16()));
                Nbt value;
                if (!ReadNbtPayload(in, t, value, depth + 1))
                    return false;
                out.compound.push_back(NbtField{std::move(key), std::move(value)});
            }
            break;
        default:
            return false;
        }
        return in.ok;
    }
    inline void WriteNbtPayload(Writer& w, const Nbt& n) {
        switch (n.type) {
        case Nbt::Byte:
            w.U8(static_cast<uint8_t>(n.i));
            break;
        case Nbt::Short:
            w.U16(static_cast<uint16_t>(n.i));
            break;
        case Nbt::Int:
            w.U32(static_cast<uint32_t>(n.i));
            break;
        case Nbt::Long:
            w.U64(static_cast<uint64_t>(n.i));
            break;
        case Nbt::Float:
            w.F32(static_cast<float>(n.d));
            break;
        case Nbt::Double:
            w.F64(n.d);
            break;
        case Nbt::ByteArray:
            w.U32(static_cast<uint32_t>(n.bytes.size()));
            w.Raw(n.bytes);
            break;
        case Nbt::IntArray:
            w.U32(static_cast<uint32_t>(n.ints.size()));
            for (int32_t v : n.ints)
                w.U32(static_cast<uint32_t>(v));
            break;
        case Nbt::String: {
            auto b = ToModifiedUtf8(n.s);
            w.U16(static_cast<uint16_t>(std::min<size_t>(b.size(), 65535)));
            w.Raw(std::span<const uint8_t>(b).first(std::min<size_t>(b.size(), 65535)));
            break;
        }
        case Nbt::List: {
            // NBTTagList.write uses the type of its first element (End when empty).
            const uint8_t t = n.list.empty() ? static_cast<uint8_t>(Nbt::End) : n.list.front().type;
            w.U8(t);
            w.U32(static_cast<uint32_t>(n.list.size()));
            for (const auto& e : n.list)
                WriteNbtPayload(w, e);
            break;
        }
        case Nbt::Compound:
            for (const auto& f : n.compound) {
                w.U8(f.value.type);
                auto b = ToModifiedUtf8(f.key);
                w.U16(static_cast<uint16_t>(b.size()));
                w.Raw(b);
                WriteNbtPayload(w, f.value);
            }
            w.U8(Nbt::End);
            break;
        default:
            break;
        }
    }
    // The NBT compound of a slot (PacketBuffer.readItemStackFromBuffer's tag), if any.
    inline std::optional<Nbt> SlotNbt(const Slot& slot) {
        if (slot.encoded.size() <= 5)
            return std::nullopt;
        Reader in{std::span<const uint8_t>(slot.encoded).subspan(5)};
        if (in.U8() != Nbt::Compound)
            return std::nullopt;
        in.Raw(in.U16());
        Nbt root;
        if (!ReadNbtPayload(in, Nbt::Compound, root))
            return std::nullopt;
        return root;
    }
    // PacketBuffer.writeItemStackToBuffer.
    inline Slot EncodeSlot(int id, int count, int damage, const Nbt* tag) {
        Slot s;
        if (id < 0)
            return s;
        s.id = id;
        s.count = count;
        s.damage = damage;
        Writer w;
        w.U16(static_cast<uint16_t>(id));
        w.U8(static_cast<uint8_t>(count));
        w.U16(static_cast<uint16_t>(damage));
        if (tag && tag->type == Nbt::Compound) {
            w.U8(Nbt::Compound);
            w.U16(0);
            WriteNbtPayload(w, *tag);
        } else
            w.U8(0);
        s.encoded = std::move(w.bytes);
        return s;
    }
    inline Slot WithTag(const Slot& base, const Nbt& tag) {
        return EncodeSlot(base.id, base.count, base.damage, &tag);
    }
    // NBTUtil.func_181123_a(template, actual, false).
    inline bool NbtSubset(const Nbt* want, const Nbt* have) {
        if (!want)
            return true;
        if (!have)
            return false;
        if (want->type != have->type)
            return false;
        if (want->type == Nbt::Compound) {
            for (const auto& f : want->compound)
                if (!NbtSubset(&f.value, have->Find(f.key)))
                    return false;
            return true;
        }
        return *want == *have;
    }

    // ---------------------------------------------------------------- enchanting
    // ItemStack.isItemEnchantable for the stacks a client can see (Item.isItemTool:
    // a single damageable stack, or a book; already enchanted stacks are excluded).
    inline bool Enchantable(const Slot& s) {
        if (Empty(s))
            return false;
        // ItemBook.isItemTool is a single book; Item.isItemTool is a single-stack damageable item.
        const bool tool = s.id == 340 ? s.count == 1 : Damageable(s.id) && StackLimit(s.id) == 1;
        if (!tool)
            return false;
        if (const auto tag = SlotNbt(s); tag)
            if (const Nbt* e = tag->Find("ench"); e && e->type == Nbt::List)
                return false;
        return true;
    }
    // ContainerEnchantment.enchantItem on the client: whether GuiEnchantment sends C11.
    inline bool CanEnchant(const Inventory& inv, int option, int playerLevel, bool creative) {
        if (inv.kind != WindowKind::Enchanting || option < 0 || option > 2 || inv.container.size() < 2)
            return false;
        const Slot& item = inv.container[0];
        const Slot& lapis = inv.container[1];
        const int need = option + 1;
        if ((Empty(lapis) || lapis.count < need) && !creative)
            return false;
        const int level = inv.property[option];
        return level > 0 && !Empty(item) && ((playerLevel >= need && playerLevel >= level) || creative);
    }
    // ContainerEnchantment.onCraftMatrixChanged on the client clears the offers when the
    // item slot holds nothing enchantable.
    inline void ClearEnchantOffers(Inventory& inv) {
        if (inv.kind != WindowKind::Enchanting || inv.container.empty())
            return;
        if (!Empty(inv.container[0]) && Enchantable(inv.container[0]))
            return;
        for (int k = 0; k < 3; ++k) {
            inv.property[k] = 0;
            inv.property[4 + k] = -1;
        }
    }

    // ---------------------------------------------------------------- anvil
    // GuiRepair's name field and its MC|ItemName sends.
    struct AnvilName {
        std::string text;  // GuiTextField text (UTF-8)
        std::string shown; // the display name the field was last reset to
        bool customName = false;
        bool enabled = false;
        bool focused = false;
        Slot last; // Container.inventoryItemStacks[0] on the client
        bool known = false;
        static constexpr size_t kMax = 30; // setMaxStringLength(30), in UTF-16 units
    };
    // GuiRepair.renameItem: the unchanged display name of an unnamed item is sent as "".
    inline std::string AnvilPayloadName(const AnvilName& a, bool slotHasStack) {
        if (slotHasStack && !a.customName && a.text == a.shown)
            return {};
        return a.text;
    }
    // ChatAllowedCharacters.isAllowedCharacter.
    inline bool AllowedChar(char32_t c) {
        return c != U'\u00A7' && c >= 32 && c != 127;
    }
    // GuiTextField.writeText: filtered, clipped to the remaining length.
    inline std::string FilterTyped(std::string_view typed, size_t room) {
        std::u16string kept;
        for (char16_t c : Utf16(typed))
            if (AllowedChar(static_cast<char32_t>(c)) && kept.size() < room)
                kept.push_back(c);
        return Utf8(kept);
    }

    // ---------------------------------------------------------------- beacon
    // TileEntityBeacon.effectsList.
    inline constexpr int kBeaconTiers = 4;
    inline const std::vector<int>& BeaconEffects(int tier) {
        static const std::vector<int> lists[kBeaconTiers] = {{1, 3}, {11, 8}, {5}, {10}};
        return lists[std::clamp(tier, 0, kBeaconTiers - 1)];
    }
    struct BeaconButton {
        int id, effect, tier, x, y;
        bool enabled, selected;
    };
    // GuiBeacon.updateScreen: power buttons, relative to the GUI's left and top.
    inline std::vector<BeaconButton> BeaconButtons(int levels, int primary, int secondary) {
        std::vector<BeaconButton> out;
        for (int tier = 0; tier <= 2; ++tier) {
            const auto& list = BeaconEffects(tier);
            const int count = static_cast<int>(list.size()), width = count * 22 + (count - 1) * 2;
            for (int k = 0; k < count; ++k) {
                const int effect = list[static_cast<size_t>(k)];
                BeaconButton b{tier << 8 | effect, effect,        tier, 76 + k * 24 - width / 2,
                               22 + tier * 25,     tier < levels, false};
                if (b.enabled && effect == primary)
                    b.selected = true;
                out.push_back(b);
            }
        }
        const int tier = 3;
        const auto& list = BeaconEffects(tier);
        const int count = static_cast<int>(list.size()) + 1, width = count * 22 + (count - 1) * 2;
        for (int k = 0; k < count - 1; ++k) {
            const int effect = list[static_cast<size_t>(k)];
            BeaconButton b{tier << 8 | effect, effect, tier, 167 + k * 24 - width / 2, 47,
                           tier < levels,      false};
            if (b.enabled && effect == secondary)
                b.selected = true;
            out.push_back(b);
        }
        if (primary > 0) {
            BeaconButton b{tier << 8 | primary, primary, tier, 167 + (count - 1) * 24 - width / 2, 47,
                           tier < levels,       false};
            if (b.enabled && primary == secondary)
                b.selected = true;
            out.push_back(b);
        }
        return out;
    }
    inline Bytes BeaconPayload(int primary, int secondary) {
        Writer w;
        w.U32(static_cast<uint32_t>(primary));
        w.U32(static_cast<uint32_t>(secondary));
        return std::move(w.bytes);
    }

    // ---------------------------------------------------------------- villager trades
    struct Trade {
        Slot buy, second, sell;
        bool hasSecond = false, disabled = false;
        int uses = 0, maxUses = 0;
        // MerchantRecipe.isRecipeDisabled.
        bool Disabled() const {
            return uses >= maxUses;
        }
    };
    // MerchantRecipeList.readFromBuf.
    inline bool ReadTrades(Reader& in, std::vector<Trade>& out) {
        out.clear();
        const int count = in.U8();
        for (int k = 0; k < count && in.ok; ++k) {
            Trade t;
            if (!ReadSlot(in, t.buy) || !ReadSlot(in, t.sell))
                return false;
            t.hasSecond = in.U8() != 0;
            if (t.hasSecond && !ReadSlot(in, t.second))
                return false;
            t.disabled = in.U8() != 0;
            t.uses = static_cast<int32_t>(in.U32());
            t.maxUses = static_cast<int32_t>(in.U32());
            if (t.disabled)
                t.uses = t.maxUses; // setToolUses / compensateToolUses on a disabled recipe
            out.push_back(std::move(t));
        }
        return in.ok;
    }
    // MerchantRecipeList.func_181078_a: same item and damage, with the recipe tag a subset.
    inline bool TradeMatches(const Slot& offered, const Slot& wanted) {
        if (Empty(offered) || Empty(wanted) || offered.id != wanted.id || offered.damage != wanted.damage)
            return false;
        const auto want = SlotNbt(wanted);
        if (!want)
            return true;
        const auto have = SlotNbt(offered);
        return have && NbtSubset(&*want, &*have);
    }
    // MerchantRecipeList.canRecipeBeUsed.
    inline const Trade* UsableTrade(const std::vector<Trade>& list, const Slot& a, const Slot& b, int index) {
        if (index > 0 && index < static_cast<int>(list.size())) {
            const Trade& r = list[static_cast<size_t>(index)];
            if (!TradeMatches(a, r.buy))
                return nullptr;
            if ((!Empty(b) || r.hasSecond) && (!r.hasSecond || !TradeMatches(b, r.second)))
                return nullptr;
            if (a.count < r.buy.count)
                return nullptr;
            if (r.hasSecond && b.count < r.second.count)
                return nullptr;
            return &r;
        }
        for (const Trade& r : list) {
            if (TradeMatches(a, r.buy) && a.count >= r.buy.count &&
                ((!r.hasSecond && Empty(b)) ||
                 (r.hasSecond && TradeMatches(b, r.second) && b.count >= r.second.count)))
                return &r;
        }
        return nullptr;
    }
    // InventoryMerchant.resetRecipeAndSlots: returns the predicted result and the recipe used.
    inline Slot MerchantResult(const std::vector<Trade>& list, const Slot& slot0, const Slot& slot1,
                               int index, int& used) {
        used = -1;
        Slot a = slot0, b = slot1;
        if (Empty(a)) {
            a = b;
            b = {};
        }
        if (Empty(a))
            return {};
        const auto pick = [&](const Trade* r) -> Slot {
            if (!r || r->Disabled())
                return {};
            used = static_cast<int>(r - list.data());
            return r->sell;
        };
        if (const Trade* r = UsableTrade(list, a, b, index); r && !r->Disabled())
            return pick(r);
        if (!Empty(b)) {
            const Trade* r = UsableTrade(list, b, a, index);
            return pick(r);
        }
        return {};
    }
    // SlotMerchantResult.doTrade.
    inline bool DoTrade(const Trade& r, Slot& a, Slot& b) {
        if (!Empty(a) && a.id == r.buy.id) {
            if (r.hasSecond && !Empty(b) && r.second.id == b.id) {
                a = WithCount(a, a.count - r.buy.count);
                b = WithCount(b, b.count - r.second.count);
                if (a.count <= 0)
                    a = {};
                if (b.count <= 0)
                    b = {};
                return true;
            }
            if (!r.hasSecond && Empty(b)) {
                a = WithCount(a, a.count - r.buy.count);
                if (a.count <= 0)
                    a = {};
                return true;
            }
        }
        return false;
    }
    inline Bytes TradeSelectPayload(int index) {
        Writer w;
        w.U32(static_cast<uint32_t>(index));
        return std::move(w.bytes);
    }

    // ---------------------------------------------------------------- books
    struct BookState {
        std::vector<std::string> pages; // plain text (writable) or JSON components (written)
        std::string title, author;
        bool editable = false, modified = false;
        int generation = 0;
        Slot stack;
    };
    inline BookState ReadBook(const Slot& stack) {
        BookState b;
        b.stack = stack;
        b.editable = stack.id == 386;
        if (const auto tag = SlotNbt(stack)) {
            if (const Nbt* pages = tag->Find("pages"); pages && pages->type == Nbt::List)
                for (const auto& p : pages->list)
                    if (p.type == Nbt::String)
                        b.pages.push_back(p.s);
            if (const Nbt* t = tag->Find("title"); t && t->type == Nbt::String)
                b.title = t->s;
            if (const Nbt* a = tag->Find("author"); a && a->type == Nbt::String)
                b.author = a->s;
            if (const Nbt* g = tag->Find("generation"); g && g->type == Nbt::Int)
                b.generation = static_cast<int>(g->i);
        }
        // GuiScreenBook: an editable book always has at least one page.
        if (b.editable && b.pages.empty())
            b.pages.emplace_back();
        return b;
    }
    // IChatComponent.Serializer.componentToJson(new ChatComponentText(s)).
    inline std::string TextComponentJson(std::string_view s) {
        std::string out = "{\"text\":\"";
        for (char c : s) {
            switch (c) {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\t':
                out += "\\t";
                break;
            case '<':
                out += "\\u003c";
                break;
            case '>':
                out += "\\u003e";
                break;
            case '&':
                out += "\\u0026";
                break;
            case '=':
                out += "\\u003d";
                break;
            case '\'':
                out += "\\u0027";
                break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\u%04x", static_cast<unsigned char>(c));
                    out += buf;
                } else
                    out += c;
            }
        }
        out += "\"}";
        return out;
    }
    // GuiScreenBook.sendBookToServer: the channel and payload, or nothing when the book
    // was not modified.
    inline std::optional<std::pair<std::string, Bytes>> BookPayload(const BookState& book, bool sign,
                                                                    std::string_view playerName) {
        if (!book.editable || !book.modified)
            return std::nullopt;
        std::vector<std::string> pages = book.pages;
        while (pages.size() > 1 && pages.back().empty())
            pages.pop_back();
        Nbt tag = SlotNbt(book.stack).value_or(Nbt::MakeCompound());
        Nbt list = Nbt::MakeList(Nbt::String);
        for (const auto& p : pages)
            list.list.push_back(Nbt::MakeString(sign ? TextComponentJson(p) : p));
        tag.Set("pages", std::move(list));
        int item = book.stack.id;
        if (sign) {
            tag.Set("author", Nbt::MakeString(std::string(playerName)));
            std::string title = book.title;
            const auto first = title.find_first_not_of(" \t\n\r\f\v");
            const auto last = title.find_last_not_of(" \t\n\r\f\v");
            title = first == std::string::npos ? std::string() : title.substr(first, last - first + 1);
            tag.Set("title", Nbt::MakeString(std::move(title)));
            item = 387;
        }
        const Slot out = EncodeSlot(item, book.stack.count, book.stack.damage, &tag);
        Bytes payload(out.encoded.begin(), out.encoded.end());
        return std::make_pair(std::string(sign ? "MC|BSign" : "MC|BEdit"), std::move(payload));
    }

    // ---------------------------------------------------------------- command blocks
    struct CommandBlockEdit {
        bool minecart = false;
        int x = 0, y = 0, z = 0;
        int entity = 0;
        std::string command, lastOutput;
        bool trackOutput = true;
    };
    // GuiCommandBlock.actionPerformed (done): MC|AdvCdm.
    inline Bytes CommandBlockPayload(const CommandBlockEdit& e, std::string_view command, bool track) {
        Writer w;
        w.U8(e.minecart ? 1 : 0);
        if (e.minecart)
            w.U32(static_cast<uint32_t>(e.entity));
        else {
            w.U32(static_cast<uint32_t>(e.x));
            w.U32(static_cast<uint32_t>(e.y));
            w.U32(static_cast<uint32_t>(e.z));
        }
        w.String(command);
        w.U8(track ? 1 : 0);
        return std::move(w.bytes);
    }
}
