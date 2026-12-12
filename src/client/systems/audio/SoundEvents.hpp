#pragma once

#include "util/JsonValue.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>

namespace perlin::audio {
    struct EventSound {
        std::string sound;
        float volumeLo = 1, volumeHi = 1, pitchLo = 1, pitchHi = 1;
        bool babyVariant = false;
        uint64_t layer = 0;
        bool Valid() const {
            return !sound.empty() && !sound.starts_with("missing.");
        }
    };

    inline std::string EventKey(const std::string& id) {
        std::string out;
        const size_t colon = id.find(':');
        for (unsigned char c : std::string_view(id).substr(colon == std::string::npos ? 0 : colon + 1))
            if (std::isalnum(c))
                out.push_back(static_cast<char>(std::tolower(c)));
        return out;
    }

    inline void SoundRange(const json::Value* value, float& lo, float& hi) {
        if (!value)
            return;
        const auto valid = [](double n) {
            return std::isfinite(n) && n >= 0 && n <= 10000;
        };
        if (value->IsNumber() && valid(value->number)) {
            lo = hi = static_cast<float>(value->number);
        } else if (value->IsArray() && value->array.size() >= 2 && value->array[0].IsNumber() &&
                   value->array[1].IsNumber() && valid(value->array[0].number) &&
                   valid(value->array[1].number)) {
            lo = static_cast<float>(value->array[0].number);
            hi = static_cast<float>(value->array[1].number);
            if (lo > hi)
                std::swap(lo, hi);
        }
    }

    // Keep each event's original fields until all layers have been loaded. A pack can change
    // group defaults, inherited events or individual mappings without copying vanilla's table.
    class SoundEvents {
        using Json = json::Value;
        struct RawEvent {
            Json value;
            uint64_t layer = 0;
        };
        struct GroupFields {
            Json volume, pitch;
            std::string base;
            std::unordered_map<std::string, RawEvent> events;
        };
        struct Group : GroupFields {
            std::unordered_map<std::string, GroupFields> variants;
        };
        using Groups = std::unordered_map<std::string, Group>;
        Groups blocks, interactiveBlocks, entities, interactiveEntities;
        std::unordered_map<std::string, EventSound> named, individual;
        uint64_t layer = 0;

        static std::string EntityKey(std::string_view name) {
            return std::string(name.starts_with("minecraft:") ? name.substr(10) : name);
        }
        static void ApplyDefaults(const GroupFields& group, EventSound& out) {
            SoundRange(&group.volume, out.volumeLo, out.volumeHi);
            SoundRange(&group.pitch, out.pitchLo, out.pitchHi);
        }
        static void ApplyDefaults(const Json& group, EventSound& out) {
            SoundRange(group.Find("volume"), out.volumeLo, out.volumeHi);
            SoundRange(group.Find("pitch"), out.pitchLo, out.pitchHi);
        }
        static bool ParseEvent(const Json& event, EventSound& out, std::string_view material = {}) {
            const Json* value = &event;
            if (value->IsObject() && !value->Find("sound")) {
                const Json* choice = material.empty() ? nullptr : value->Find(material);
                if (!choice)
                    choice = value->Find("default");
                if (!choice)
                    return false;
                value = choice;
            }
            if (value->IsString()) {
                out.sound = value->string;
                return true; // Empty strings are intentional silence, not missing entries.
            }
            if (!value->IsObject())
                return false;
            const Json* sound = value->Find("sound");
            if (!sound || !sound->IsString())
                return false;
            out.sound = sound->string;
            ApplyDefaults(*value, out);
            return true;
        }
        void MergeFields(GroupFields& target, const Json& source) {
            if (!source.IsObject())
                return;
            if (const auto* v = source.Find("volume"))
                target.volume = *v;
            if (const auto* p = source.Find("pitch"))
                target.pitch = *p;
            if (const auto* b = source.Find("base"); b && b->IsString())
                target.base = b->string;
            if (const auto* events = source.Find("events"); events && events->IsObject())
                for (const auto& [name, event] : events->object)
                    target.events[EventKey(name)] = {event, layer};
        }
        void MergeGroup(Group& target, const Json& source) {
            if (!source.IsObject())
                return;
            MergeFields(target, source);
            if (const auto* events = source.Find("events"); events && events->IsObject())
                for (const auto& [name, event] : events->object) {
                    const auto key = EventKey(name);
                    // A higher layer's generic event also overrides a lower layer's variant.
                    for (auto& [_, variant] : target.variants)
                        variant.events.erase(key);
                }
            if (const auto* variants = source.Find("variants"))
                if (const auto* map = variants->Find("map"); map && map->IsObject())
                    for (const auto& [name, variant] : map->object)
                        MergeFields(target.variants[name], variant);
        }
        void MergeGroups(Groups& dest, const Json* source, bool entity = false) {
            if (!source || !source->IsObject())
                return;
            for (const auto& [name, group] : source->object)
                if (group.IsObject())
                    MergeGroup(dest[entity ? EntityKey(name) : name], group);
        }
        void MergeEntities(Groups& dest, const Json* source) {
            if (!source)
                return;
            if (const auto* defaults = source->Find("defaults"))
                MergeGroup(dest["*"], *defaults);
            MergeGroups(dest, source->Find("entities"), true);
        }
        static const Group* Lookup(const Groups& groups, const std::string& name) {
            const auto it = groups.find(name);
            return it == groups.end() ? nullptr : &it->second;
        }
        static bool FindEvent(const GroupFields& group, const std::string& key, EventSound& out,
                              std::string_view material) {
            const auto it = group.events.find(key);
            if (it == group.events.end() || !ParseEvent(it->second.value, out, material))
                return false;
            out.layer = it->second.layer;
            return true;
        }
        static bool FindInGroup(const Groups& groups, const std::string& name, const std::string& key,
                                EventSound& out, bool baby, std::string_view material, int depth = 0) {
            const auto* group = Lookup(groups, name);
            if (!group || depth >= 32) // Protect against cyclic base chains.
                return false;
            EventSound defaults = out;
            ApplyDefaults(*group, defaults);
            const auto findVariant = [&](const char* name) -> const GroupFields* {
                const auto it = group->variants.find(name);
                return it == group->variants.end() ? nullptr : &it->second;
            };
            const GroupFields* variant = baby ? findVariant("baby") : nullptr;
            bool babyVariant = variant != nullptr;
            if (!variant)
                variant = findVariant("default");
            if (!variant && !baby)
                variant = findVariant("adult");
            if (variant) {
                EventSound selected = defaults;
                ApplyDefaults(*variant, selected);
                if (FindEvent(*variant, key, selected, material)) {
                    selected.babyVariant = babyVariant;
                    out = selected;
                    return true;
                }
            }
            if (FindEvent(*group, key, defaults, material)) {
                out = defaults;
                return true;
            }
            if (!group->base.empty() && group->base != name)
                return FindInGroup(groups, group->base, key, out, baby, material, depth + 1);
            return false;
        }
        void MergeIndividual(std::unordered_map<std::string, EventSound>& dest, const Json* group,
                             const char* field, bool normalize) {
            if (!group)
                return;
            if (const auto* list = group->Find(field); list && list->IsObject())
                for (const auto& [name, event] : list->object) {
                    EventSound value;
                    ApplyDefaults(*group, value);
                    if (ParseEvent(event, value)) {
                        value.layer = layer;
                        dest[normalize ? EventKey(name) : name] = std::move(value);
                    }
                }
        }
        static bool PreferInteractive(bool ordinaryFound, const EventSound& ordinary, bool interactiveFound,
                                      const EventSound& interactive, EventSound& out) {
            if (interactiveFound && (!ordinaryFound || interactive.layer >= ordinary.layer)) {
                out = interactive;
                return true;
            }
            if (ordinaryFound) {
                out = ordinary;
                return true;
            }
            return false;
        }

    public:
        void Load(const Json& doc) {
            ++layer;
            MergeGroups(blocks, doc.Find("block_sounds"));
            MergeEntities(entities, doc.Find("entity_sounds"));
            if (const auto* interactive = doc.Find("interactive_sounds")) {
                MergeGroups(interactiveBlocks, interactive->Find("block_sounds"));
                MergeEntities(interactiveEntities, interactive->Find("entity_sounds"));
            }
            MergeIndividual(individual, doc.Find("individual_event_sounds"), "events", true);
            MergeIndividual(named, doc.Find("individual_named_sounds"), "sounds", false);
        }
        bool FindBlock(const std::string& type, const std::string& event, EventSound& out) const {
            out = {};
            const auto key = EventKey(event);
            EventSound ordinary, interactive;
            const bool ordinaryFound = FindInGroup(blocks, type, key, ordinary, false, {});
            bool interactiveFound = FindInGroup(interactiveBlocks, type, key, interactive, false, {});
            // Some types only declare their base in block_sounds but inherit footsteps as well.
            const Group* group = Lookup(blocks, type);
            for (int depth = 0; !interactiveFound && group && depth < 32; ++depth) {
                if (group->base.empty())
                    break;
                interactiveFound = FindInGroup(interactiveBlocks, group->base, key, interactive, false, {});
                group = Lookup(blocks, group->base);
            }
            return PreferInteractive(ordinaryFound, ordinary, interactiveFound, interactive, out);
        }
        bool FindEntity(const std::string& type, const std::string& event, EventSound& out, bool baby = false,
                        std::string_view material = {}) const {
            out = {};
            const auto key = EventKey(event);
            const auto name = EntityKey(type);
            EventSound ordinary, interactive;
            const bool ordinaryFound = FindInGroup(entities, name, key, ordinary, baby, material);
            const bool interactiveFound =
                FindInGroup(interactiveEntities, name, key, interactive, baby, material);
            if (PreferInteractive(ordinaryFound, ordinary, interactiveFound, interactive, out))
                return true;
            ordinary = {};
            interactive = {};
            const bool defaultFound = FindInGroup(entities, "*", key, ordinary, baby, material);
            const bool defaultInteractiveFound =
                FindInGroup(interactiveEntities, "*", key, interactive, baby, material);
            return PreferInteractive(defaultFound, ordinary, defaultInteractiveFound, interactive, out);
        }
        const EventSound* FindNamed(const std::string& name) const {
            const auto it = named.find(name);
            return it == named.end() ? nullptr : &it->second;
        }
        const EventSound* FindIndividual(const std::string& event) const {
            const auto it = individual.find(EventKey(event));
            return it == individual.end() ? nullptr : &it->second;
        }
        size_t BlockCount() const {
            return blocks.size();
        }
        size_t EntityCount() const {
            return entities.size();
        }
    };
}
