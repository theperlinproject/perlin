#include "client/systems/audio/SoundSystem.hpp"
#include "util/Env.hpp"

#include "util/JsonValue.hpp"
#include "util/FileIo.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <utility>
#include "util/Log.hpp"

namespace perlin::audio {
    namespace fs = std::filesystem;
    using Json = json::Value;

    namespace {
        std::string ShortName(const std::string& id) {
            const size_t colon = id.find(':');
            return colon == std::string::npos ? id : id.substr(colon + 1);
        }

        // Air, liquids and markers are never stepped on, hit or placed with a sound.
        bool SilentBlock(std::string_view name) {
            static constexpr std::string_view silent[] = {
                "",     "air",          "cave_air",      "void_air",      "water", "flowing_water",
                "lava", "flowing_lava", "bubble_column", "structure_void"};
            return std::ranges::contains(silent, name) || name.starts_with("light_block");
        }

        template <class Map>
        const Map::mapped_type* FindLayered(const Map& packs, const Map& vanilla, const std::string& name) {
            if (const auto it = packs.find(name); it != packs.end())
                return &it->second;
            const auto it = vanilla.find(name);
            return it == vanilla.end() ? nullptr : &it->second;
        }
    }

    const SoundDefinition* SoundSystem::FindDefinition(const std::string& name) const {
        return FindLayered(definitions, vanilla.definitions, name);
    }

    const std::string* SoundSystem::FindBlockType(const std::string& name) const {
        return FindLayered(blockSoundType, vanilla.blockSoundType, name);
    }

    size_t SoundSystem::DefinitionCount() const {
        const auto replaced = std::ranges::count_if(definitions, [this](const auto& entry) {
            return vanilla.definitions.contains(entry.first);
        });
        return definitions.size() + vanilla.definitions.size() - static_cast<size_t>(replaced);
    }

    void SoundSystem::LoadDefinitionsText(const std::string& text) {
        Json doc;
        std::string error;
        if (!Json::Parse(text, doc, error))
            return;
        const Json* list = doc.Find("sound_definitions");
        if (!list)
            list = &doc; // Older Bedrock packs used the root directly.
        if (!list->IsObject())
            return;
        for (const auto& [name, def] : list->ObjectOrEmpty()) {
            const Json* sounds = def.Find("sounds");
            if (!sounds || !sounds->IsArray())
                continue;
            SoundDefinition d;
            if (const Json* c = def.Find("category"); c && c->IsString())
                d.category = c->StringOrEmpty();
            if (const Json* m = def.Find("min_distance"); m && m->IsNumber())
                d.minDistance = static_cast<float>(m->NumberOr());
            if (const Json* m = def.Find("max_distance"); m && m->IsNumber())
                d.maxDistance = static_cast<float>(m->NumberOr());
            for (const Json& s : sounds->ArrayOrEmpty()) {
                SoundDefinition::Entry e;
                if (s.IsString())
                    e.file = s.StringOrEmpty();
                else if (s.IsObject()) {
                    if (const Json* n = s.Find("name"); n && n->IsString())
                        e.file = n->StringOrEmpty();
                    if (const Json* v = s.Find("volume"); v && v->IsNumber())
                        e.volume = static_cast<float>(v->NumberOr());
                    SoundRange(s.Find("pitch"), e.pitchLo, e.pitchHi);
                    if (const auto* spatial = s.Find("is3D"); spatial && spatial->IsBool())
                        e.positional = spatial->BoolOr();
                    if (const Json* w = s.Find("weight"); w && w->IsNumber())
                        e.weight = std::max(1.0f, static_cast<float>(w->NumberOr()));
                    if (const Json* stream = s.Find("stream"); stream && stream->IsBool())
                        e.stream = stream->BoolOr();
                }
                if (!e.file.empty() && std::isfinite(e.volume) && e.volume >= 0 && std::isfinite(e.weight))
                    d.entries.push_back(std::move(e));
            }
            definitions[name] = std::move(d);
        }
    }

    void SoundSystem::LoadSoundsText(const std::string& text) {
        Json doc;
        std::string error;
        if (!Json::Parse(text, doc, error))
            return;
        auto merged = std::make_shared<SoundEvents>(*events);
        merged->Load(doc);
        events = std::move(merged);
    }

    void SoundSystem::LoadJavaSoundsText(const std::string& text) {
        Json doc;
        std::string error;
        if (!Json::Parse(text, doc, error) || !doc.IsObject())
            return;
        for (const auto& [name, value] : doc.ObjectOrEmpty()) {
            const auto* sounds = value.Find("sounds");
            if (!sounds || !sounds->IsArray())
                continue;
            if (name.find(':') != std::string::npos && !name.starts_with("minecraft:"))
                continue;
            auto& def = javaDefinitions[ShortName(name)];
            if (const auto* replace = value.Find("replace"); replace && replace->BoolOr(false))
                def.entries.clear();
            if (const auto* category = value.Find("category"); category && category->IsString())
                def.category = category->StringOrEmpty();
            for (const auto& sound : sounds->ArrayOrEmpty()) {
                SoundDefinition::Entry entry;
                if (sound.IsString()) {
                    entry.file = sound.StringOrEmpty();
                } else if (sound.IsObject()) {
                    if (const auto* n = sound.Find("name"); n && n->IsString())
                        entry.file = n->StringOrEmpty();
                    if (const auto* v = sound.Find("volume"); v && v->IsNumber())
                        entry.volume = static_cast<float>(v->NumberOr());
                    SoundRange(sound.Find("pitch"), entry.pitchLo, entry.pitchHi);
                    if (const auto* w = sound.Find("weight"); w && w->IsNumber())
                        entry.weight = static_cast<float>(w->NumberOr());
                    if (const auto* t = sound.Find("type"); t && t->StringOr("") == "event")
                        entry.eventReference = true;
                    if (const auto* d = sound.Find("attenuation_distance"); d && d->IsNumber())
                        entry.attenuationDistance = static_cast<float>(d->NumberOr());
                }
                // The existing Java texture-pack loader mounts the minecraft namespace.
                // Do not accidentally resolve a different namespace to a minecraft file.
                if (entry.file.starts_with("minecraft:"))
                    entry.file.erase(0, 10);
                if (entry.file.empty() || entry.file.find(':') != std::string::npos ||
                    !std::isfinite(entry.volume) || entry.volume < 0 || !std::isfinite(entry.weight) ||
                    entry.weight <= 0)
                    continue;
                if (!entry.eventReference)
                    entry.file = "sounds/" + entry.file;
                def.entries.push_back(std::move(entry));
            }
        }
    }

    void SoundSystem::LoadBlocksText(const std::string& text) {
        Json doc;
        std::string error;
        if (!Json::Parse(text, doc, error) || !doc.IsObject())
            return;
        for (const auto& [name, def] : doc.ObjectOrEmpty())
            if (def.IsObject())
                if (const Json* s = def.Find("sound"); s && s->IsString())
                    blockSoundType[name] = s->StringOrEmpty();
    }

    void SoundSystem::Configure(const std::string& newRoot, const std::vector<std::string>& packs,
                                PackAssets assets) {
        if (configured && root == newRoot && packRoots == packs &&
            localAssets.generation == assets.generation && localAssets.layerCount == assets.layerCount)
            return;
        configured = true;
        root = newRoot;
        packRoots = packs;
        localAssets = std::move(assets);
        warned.clear();
        definitions.clear();
        javaDefinitions.clear();
        events = std::make_shared<SoundEvents>();
        blockSoundType.clear();
        DropSamples();
        const auto load = [&](const auto& read, bool java = false) {
            std::string text;
            if (java) {
                if (read("sounds.json", text))
                    LoadJavaSoundsText(text);
                return;
            }
            if (read("sounds/sound_definitions.json", text))
                LoadDefinitionsText(text);
            if (read("sounds.json", text))
                LoadSoundsText(text);
            if (read("blocks.json", text))
                LoadBlocksText(text);
        };
        const auto loadDirectory = [&](const std::string& directory) {
            load([&](const char* path, std::string& text) {
                return file::Read(fs::path(directory) / path, text);
            });
        };
        if (vanilla.root != root || vanilla.definitions.empty()) {
            if (!root.empty())
                loadDirectory(root);
            vanilla = {root, std::exchange(definitions, {}), events, std::exchange(blockSoundType, {})};
        }
        events = vanilla.events;
        if (localAssets.read)
            for (uint32_t i = localAssets.layerCount; i > 0; --i) {
                load(
                    [&](const char* path, std::string& text) {
                        std::vector<uint8_t> bytes;
                        if (!localAssets.read(i - 1, path, bytes))
                            return false;
                        text.assign(bytes.begin(), bytes.end());
                        return true;
                    },
                    localAssets.javaLayer && localAssets.javaLayer(i - 1));
            }
        for (auto it = packRoots.rbegin(); it != packRoots.rend(); ++it)
            loadDirectory(*it);
        Log("audio", "{} sound definitions, {} block sound types, {} entities with sounds",
            DefinitionCount() + javaDefinitions.size(), events->BlockCount(), events->EntityCount());
    }

    void SoundSystem::DropSamples() {
        cache.clear();
        cacheOrder.clear();
        cacheBytes = 0;
        // Decodes that were started finish in the background and are ignored.
        decoding.clear();
        pendingVoices.clear();
    }

    std::string SoundSystem::BlockSoundType(const std::string& blockName) const {
        if (const auto* exact = FindBlockType(blockName))
            return *exact;
        if (const auto* bare = FindBlockType(ShortName(blockName)))
            return *bare;
        if (blockResourceKey) {
            if (const auto* legacy = FindBlockType(blockResourceKey(blockName)))
                return *legacy;
        }
        // Many blocks, vanilla bricks included, declare no sound type and use this group.
        return SilentBlock(ShortName(blockName)) ? std::string() : "normal";
    }

    bool SoundSystem::FindBlockEvent(const std::string& soundType, const std::string& event,
                                     EventSound& out) const {
        return events->FindBlock(soundType, event, out);
    }

    bool SoundSystem::FindEntityEvent(const std::string& entityType, const std::string& event,
                                      EventSound& out) const {
        return events->FindEntity(entityType, event, out);
    }

    float SoundSystem::Roll(float lo, float hi) {
        if (hi <= lo)
            return lo;
        return std::uniform_real_distribution<float>(lo, hi)(rng);
    }

    PcmPtr SoundSystem::Load(const std::string& file, bool javaFile) {
        const std::string cacheKey = (javaFile ? "java:" : "") + file;
        if (const auto it = cache.find(cacheKey); it != cache.end())
            return it->second;
        auto result = ResolveSound(file, javaFile, root, packRoots, localAssets);
        StoreCached(cacheKey, result);
        return result;
    }

    PcmPtr SoundSystem::ResolveSound(const std::string& file, bool javaFile, const std::string& root,
                                     const std::vector<std::string>& packRoots,
                                     const PackAssets& localAssets) {
        PcmPtr result;
        const fs::path relative(file);
        if (file.empty() || relative.has_root_path() || file.find_first_of("\\:") != std::string::npos ||
            std::ranges::any_of(relative, [](const fs::path& segment) {
                return segment == "..";
            }))
            return {};
        // Search all formats in the current layer before falling back to the next layer.
        bool undecodable = false;
        const auto trySource = [&](const std::string& source, const auto& read) {
            for (const char* ext : {".fsb", ".ogg", ".wav"}) {
                const std::string path = relative.extension() == ext ? file : file + ext;
                std::vector<uint8_t> bytes;
                if (!read(path, bytes))
                    continue;
                auto pcm = std::make_shared<Pcm>();
                std::string error;
                if (DecodeSound(bytes, ext, *pcm, &error)) {
                    result = std::move(pcm);
                    return;
                }
                undecodable = true;
                Log("audio", "cannot decode {} in {}: {}; trying the next source", path, source, error);
            }
        };
        const auto tryDirectory = [&](const std::string& directory) {
            trySource(directory, [&](const std::string& path, std::vector<uint8_t>& bytes) {
                return file::ReadBytes(fs::path(directory) / path, bytes);
            });
        };
        if (!javaFile)
            for (const auto& directory : packRoots) {
                tryDirectory(directory);
                if (result)
                    break;
            }
        if (localAssets.read)
            for (uint32_t i = 0; !result && i < localAssets.layerCount; ++i) {
                const bool javaLayer = localAssets.javaLayer && localAssets.javaLayer(i);
                if (javaFile && !javaLayer)
                    continue;
                trySource("resource pack " + std::to_string(i + 1),
                          [&](const std::string& path, auto& bytes) {
                              return localAssets.read(i, path, bytes);
                          });
            }
        if (!result && !root.empty())
            tryDirectory(root);
        if (!result && !undecodable)
            Log("audio", "sound file {} not found", file);
        return result;
    }

    void SoundSystem::StoreCached(const std::string& cacheKey, const PcmPtr& result) {
        // Large enough that server pack sounds are decoded once, not on every play.
        constexpr size_t kMaxCachedSound = 8u * 1024u * 1024u, kCacheBudget = 96u * 1024u * 1024u;
        const size_t bytes = result ? result->samples.size() * sizeof(int16_t) : 0;
        if (bytes > kMaxCachedSound)
            return;
        if (cache.contains(cacheKey))
            return;
        cache[cacheKey] = result;
        cacheOrder.push_back(cacheKey);
        cacheBytes += bytes;
        while (cacheBytes > kCacheBudget && !cacheOrder.empty()) {
            const auto old = cache.find(cacheOrder.front());
            cacheOrder.pop_front();
            if (old == cache.end() || old->first == cacheKey)
                continue;
            cacheBytes -=
                old->second ? std::min(cacheBytes, old->second->samples.size() * sizeof(int16_t)) : 0;
            cache.erase(old);
        }
    }

    void SoundSystem::PumpPending() {
        if (decoding.empty())
            return;
        for (auto it = decoding.begin(); it != decoding.end();) {
            if (it->second.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
                ++it;
                continue;
            }
            PcmPtr pcm = it->second.get();
            const std::string key = it->first;
            it = decoding.erase(it);
            StoreCached(key, pcm);
            const auto now = std::chrono::steady_clock::now();
            for (auto v = pendingVoices.begin(); v != pendingVoices.end();) {
                if (v->key != key) {
                    ++v;
                    continue;
                }
                PendingVoice pending = std::move(*v);
                v = pendingVoices.erase(v);
                // A sound that would start noticeably late is dropped rather than
                // played out of sync with what caused it.
                if (!pcm || (!pending.late && now - pending.requested > std::chrono::milliseconds(400)))
                    continue;
                Voice voice = std::move(pending.voice);
                voice.pcm = pcm;
                voice.positional = pending.positionalRequested && (!pending.javaFile || pcm->channels == 1);
                const bool global = !voice.positional;
                const glm::dvec3 position = voice.position;
                if (engine.Start(std::move(voice)) != 0 && subtitles)
                    subtitles(pending.definition, position, pending.subtitleVolume, global);
            }
        }
    }

    uint64_t SoundSystem::Play(const std::string& definition, float volume, float pitch,
                               const glm::dvec3& position, bool positional, const EventSound* event,
                               const PlaybackOptions& playback) {
        const std::string javaName =
            definition.starts_with("minecraft:") ? ShortName(definition) : definition;
        const auto java = javaDefinitions.find(javaName);
        const bool javaFile = javaMode && java != javaDefinitions.end();
        const SoundDefinition* found = javaFile ? &java->second : FindDefinition(definition);
        if (!found && definition.starts_with("minecraft:"))
            found = FindDefinition(javaName);
        if (!found || found->entries.empty()) {
            if (!warned["def:" + definition]) {
                warned["def:" + definition] = true;
                if (PERLIN_ENV("PERLIN_AUDIO_DEBUG"))
                    Log("audio", "no sound definition {}", definition);
            }
            return 0;
        }
        if (startHook && !starting) {
            Starting sound{definition, position, volume, pitch, CategoryFor(found->category, definition),
                           fromServer};
            starting = true;
            const bool wanted = startHook(sound);
            starting = false;
            // Callers read 0 as a missing sound and play another one.
            if (!wanted)
                return (uint64_t(1) << 63) | nextPendingId++;
            if (sound.name != definition) {
                starting = true;
                const uint64_t id =
                    PlayNamed(sound.name, position, sound.volume, sound.pitch, positional, playback);
                starting = false;
                return id;
            }
            volume = sound.volume;
            pitch = sound.pitch;
        }
        const SoundDefinition& def = *found;
        const SoundDefinition* current = &def;
        const SoundDefinition::Entry* chosen = nullptr;
        float entryVolume = 1.0f, entryPitch = 1.0f;
        // Event references in Java packs can chain. Resolve without unbounded recursion.
        for (int depth = 0; depth < 32; ++depth) {
            if (current->entries.empty())
                return 0;
            double total = 0;
            for (const auto& e : current->entries)
                total += e.weight;
            if (!(total > 0) || !std::isfinite(total))
                return 0;
            double r = std::uniform_real_distribution<double>(0.0, total)(rng);
            chosen = &current->entries.back();
            for (const auto& e : current->entries) {
                if (r < e.weight) {
                    chosen = &e;
                    break;
                }
                r -= e.weight;
            }
            entryVolume *= chosen->volume;
            entryPitch *= Roll(chosen->pitchLo, chosen->pitchHi);
            if (!chosen->eventReference)
                break;
            const auto referenced = javaDefinitions.find(chosen->file);
            if (referenced == javaDefinitions.end())
                return 0;
            current = &referenced->second;
        }
        if (!chosen || chosen->eventReference || !std::isfinite(entryVolume) || !std::isfinite(entryPitch))
            return 0;
        PumpPending();
        Voice voice;
        const std::string cacheKey = (javaFile ? "java:" : "") + chosen->file;
        // A handle, seek, or loop requires a real voice immediately. Java
        // hurt sounds also use the return value to select a missing-file fallback.
        const bool oneShot = !playback.distinct && !playback.loopCount && !playback.positionSeconds &&
                             !playback.immediate && definition != "game.player.hurt" &&
                             definition != "game.player.die";
        bool deferred = false;
        if (background && !capturing && oneShot && !cache.contains(cacheKey)) {
            if (!decoding.contains(cacheKey)) {
                std::packaged_task<PcmPtr()> task([file = chosen->file, javaFile, base = root,
                                                   dirs = packRoots, assets = localAssets]() -> PcmPtr {
                    try {
                        return ResolveSound(file, javaFile, base, dirs, assets);
                    } catch (...) {
                        return {};
                    }
                });
                auto ready = task.get_future().share();
                if (decodeLane.Run(std::move(task)))
                    decoding.emplace(cacheKey, std::move(ready));
            }
            deferred = decoding.contains(cacheKey);
        }
        if (!deferred) {
            voice.pcm = Load(chosen->file, javaFile);
            if (!voice.pcm)
                return 0;
        }
        float eventVolume = 1.0f, eventPitch = 1.0f;
        if (event) {
            eventVolume = Roll(event->volumeLo, event->volumeHi);
            eventPitch = Roll(event->pitchLo, event->pitchHi);
        }
        voice.volume = std::max(0.0f, volume * eventVolume * entryVolume);
        voice.pitch = std::clamp(pitch * eventPitch * entryPitch, 0.1f, 4.0f);
        voice.category = playback.category.value_or(CategoryFor(def.category, definition));
        const bool positionalRequested =
            positional && chosen->positional && def.category != "ui" && voice.category != Category::Music;
        // Servers file short effects under music. They stay audible for a player who only turned songs off.
        if (!javaFile && voice.category == Category::Music && !chosen->stream &&
            !definition.starts_with("music."))
            voice.category = Category::Master;
        voice.positional = positionalRequested && (deferred || !javaFile || voice.pcm->channels == 1);
        voice.position = position;
        voice.range = (chosen->attenuationDistance > 0 && std::isfinite(chosen->attenuationDistance)
                           ? chosen->attenuationDistance
                           : 16.0f) *
                      std::max(volume * eventVolume * (javaFile ? entryVolume : 1.0f), 1.0f);
        if (def.maxDistance > 0 && std::isfinite(def.maxDistance))
            voice.range = def.maxDistance;
        if (def.minDistance > 0 && std::isfinite(def.minDistance))
            voice.minDistance = std::min(def.minDistance, voice.range);
        else if (def.maxDistance > 0)
            voice.minDistance = 0.0f;
        // Bedrock fades in a straight line only when a definition names nothing but the farthest distance.
        voice.inverse = !javaMode && (def.minDistance > 0 || !(def.maxDistance > 0));
        voice.loop = playback.loopCount < 0;
        voice.repeats = voice.loop ? 0 : static_cast<uint32_t>(playback.loopCount);
        voice.bypassRangeCheck = playback.bypassRangeCheck;
        voice.allowMerge = !playback.distinct;
        if (playback.positionSeconds && std::isfinite(*playback.positionSeconds) &&
            *playback.positionSeconds > 0)
            voice.cursor = std::min(static_cast<double>(*playback.positionSeconds) * voice.pcm->rate,
                                    static_cast<double>(voice.pcm->Frames()));
        voice.name = definition;
        if (voice.volume <= 0.0f && !playback.distinct)
            return false;
        if (deferred) {
            PendingVoice pending;
            pending.key = cacheKey;
            pending.file = chosen->file;
            pending.definition = definition;
            pending.javaFile = javaFile;
            pending.positionalRequested = positionalRequested;
            pending.subtitleVolume = volume * eventVolume;
            pending.late = playback.late;
            pending.requested = std::chrono::steady_clock::now();
            pending.voice = std::move(voice);
            pendingVoices.push_back(std::move(pending));
            // Callers treat 0 as "not played"; a one-shot has no handle to stop.
            return (uint64_t(1) << 63) | nextPendingId++;
        }
        const bool global = !voice.positional;
        const uint64_t id = engine.Start(std::move(voice));
        if (id == 0)
            return false;
        if (subtitles)
            subtitles(definition, position, volume * eventVolume, global);
        return id;
    }

    std::optional<bool> SoundSystem::KnownAsMusic(const std::string& name) const {
        std::string definition = name;
        if (!javaMode)
            if (const auto* event = events->FindNamed(name); event && event->Valid())
                definition = event->sound;
        const std::string bare = ShortName(definition);
        const auto java = javaDefinitions.find(bare);
        const SoundDefinition* found =
            javaMode && java != javaDefinitions.end() ? &java->second : FindDefinition(definition);
        if (!found)
            found = FindDefinition(bare);
        if (!found || found->entries.empty())
            return std::nullopt;
        return CategoryFor(found->category, definition) == Category::Music;
    }

    uint64_t SoundSystem::PlayNamed(const std::string& name, const glm::dvec3& position, float volume,
                                    float pitch, bool positional, const PlaybackOptions& playback) {
        if (javaMode) {
            const auto key = name.starts_with("minecraft:") ? ShortName(name) : name;
            if (javaDefinitions.contains(key) || FindDefinition(key))
                return Play(name, volume, pitch, position, positional, nullptr, playback);
            // A Java server can send modern registry names while the active sound bank is Bedrock.
            // Prefer an explicit pack event, preserving its pitch, gain and silent overrides.
            struct Alias {
                const char* event;
                const char* fallback;
            };
            static const std::unordered_map<std::string, Alias> aliases = {
                {"block.end_portal_frame.fill", {"EnderEyePlaced", "block.end_portal_frame.fill"}},
                {"block.end_portal.spawn", {"EndPortalCreated", "block.end_portal.spawn"}},
                {"item.bucket.fill", {"BucketFillWater", "bucket.fill_water"}},
                {"item.bucket.fill_lava", {"BucketFillLava", "bucket.fill_lava"}},
                {"item.bucket.empty", {"BucketEmptyWater", "bucket.empty_water"}},
                {"item.bucket.empty_lava", {"BucketEmptyLava", "bucket.empty_lava"}},
                {"block.chest.open", {"ChestOpen", "random.chestopen"}},
                {"block.chest.close", {"ChestClosed", "random.chestclosed"}},
                {"block.ender_chest.open", {"EnderChestOpen", "random.enderchestopen"}},
                {"block.ender_chest.close", {"EnderChestClosed", "random.enderchestclosed"}},
                {"entity.experience_orb.pickup", {"Orb", "random.orb"}},
                {"entity.player.levelup", {"LevelUp", "random.levelup"}},
                {"entity.player.splash", {"Splash", "random.splash"}},
                {"entity.player.swim", {"Swim", "random.swim"}},
                {"entity.generic.explode", {"Explode", "random.explode"}},
                {"entity.item.pickup", {"Pop", "random.pop"}},
                {"entity.arrow.shoot", {"Bow", "random.bow"}},
                {"entity.arrow.hit", {"BowHit", "random.bowhit"}},
                {"item.flintandsteel.use", {"Ignite", "fire.ignite"}},
                {"block.fire.extinguish", {"Fizz", "random.fizz"}},
                {"block.anvil.use", {"AnvilUsed", "random.anvil_use"}},
                {"block.anvil.land", {"AnvilLand", "random.anvil_land"}},
                {"block.glass.break", {"Glass", "random.glass"}},
            };
            if (auto match = aliases.find(key); match != aliases.end()) {
                if (const auto* event = events->FindIndividual(match->second.event))
                    return event->Valid()
                               ? Play(event->sound, volume, pitch, position, positional, event, playback)
                               : 0;
                return Play(match->second.fallback, volume, pitch, position, positional, nullptr, playback);
            }
            if (key.starts_with("block.")) {
                const auto split = key.rfind('.');
                if (split > 6) {
                    const auto material = key.substr(6, split - 6);
                    const auto action = key.substr(split + 1);
                    EventSound event;
                    if ((action == "hit" || action == "break" || action == "place" || action == "step" ||
                         action == "fall") &&
                        FindBlockEvent(material, action, event))
                        return event.Valid()
                                   ? Play(event.sound, volume, pitch, position, positional, &event, playback)
                                   : 0;
                }
            }
        }
        if (!javaMode)
            if (const auto* event = events->FindNamed(name))
                return event->Valid()
                           ? Play(event->sound, volume, pitch, position, positional, event, playback)
                           : 0;
        return Play(name, volume, pitch, position, positional, nullptr, playback);
    }

    bool SoundSystem::PlayBlockEvent(const std::string& blockName, const std::string& event,
                                     const glm::dvec3& position, float volumeScale) {
        const std::string type = BlockSoundType(blockName);
        if (type.empty())
            return false;
        EventSound e;
        if (!FindBlockEvent(type, event, e))
            return false;
        return !e.Valid() || e.volumeHi == 0.0f || Play(e.sound, volumeScale, 1.0f, position, true, &e) != 0;
    }

    bool SoundSystem::PlayEntityEvent(const std::string& entityType, const std::string& event,
                                      const glm::dvec3& position, bool baby, float volume) {
        EventSound e;
        if (!events->FindEntity(entityType, event, e, baby))
            return false;
        if (baby && !e.babyVariant && EventKey(event) != "step") {
            e.pitchLo *= 1.4f;
            e.pitchHi *= 1.4f;
        }
        return !e.Valid() || e.volumeHi == 0.0f || Play(e.sound, volume, 1.0f, position, true, &e) != 0;
    }

    bool SoundSystem::PlayLevelSound(const std::string& eventId, const glm::dvec3& position, int32_t extra,
                                     const std::string& entityType, bool baby, bool global) {
        std::string key = EventKey(eventId);
        if (key == "breakblock")
            key = "break";
        else if (key == "placeblock")
            key = "place";
        if (key.empty() || key == "undefined")
            return false;
        const bool positional = !global;
        static const std::unordered_map<std::string, const char*> kDirect = {
            {"endereyeplaced", "block.end_portal_frame.fill"},
            {"endportalcreated", "block.end_portal.spawn"},
            {"bucketfillwater", "bucket.fill_water"},
            {"bucketfilllava", "bucket.fill_lava"},
            {"bucketemptywater", "bucket.empty_water"},
            {"bucketemptylava", "bucket.empty_lava"},
            {"explode", "random.explode"},
            {"thunder", "ambient.weather.thunder"},
            {"lightningimpact", "ambient.weather.lightning.impact"},
            {"bow", "random.bow"},
            {"bowhit", "random.bowhit"},
            {"levelup", "random.levelup"},
            {"pop", "random.pop"},
            {"burp", "random.burp"},
            {"splash", "random.splash"},
            {"swim", "random.swim"},
            {"fizz", "random.fizz"},
            {"extinguishfire", "random.fizz"},
            {"attacknodamage", "game.player.attack.nodamage"},
            {"attackstrong", "game.player.attack.strong"},
            {"drink", "random.drink"},
            {"eat", "random.eat"},
            {"throw", "random.bow"},
            {"glass", "random.glass"},
            {"click", "random.click"},
            {"orb", "random.orb"},
            {"totemused", "random.totem"},
            {"fire", "fire.fire"},
            {"ignite", "fire.ignite"},
            {"teleport", "mob.endermen.portal"},
            {"portal", "portal.portal"},
            {"pop2", "random.pop2"},
            {"anvilbreak", "random.anvil_break"},
            {"anvilland", "random.anvil_land"},
            {"anvilused", "random.anvil_use"},
            {"chestopen", "random.chestopen"},
            {"chestclosed", "random.chestclosed"},
            {"dooropen", "random.door_open"},
            {"doorclose", "random.door_close"},
            {"shulkerboxopen", "random.shulkerbox.open"},
            {"shulkerboxclose", "random.shulkerbox.close"},
            {"enderchestopen", "random.enderchestopen"},
            {"enderchestclosed", "random.enderchestclosed"},
            {"hitnodamage", "game.player.hurt"},
            {"hurt", "game.player.hurt"},
            {"itemspearuse", "item.spear.use"},
            {"itemwoodenspearuse", "item.wooden_spear.use"},
            {"itemstonespearuse", "item.spear.use"},
            {"itemironspearuse", "item.spear.use"},
            {"itemcopperspearuse", "item.spear.use"},
            {"itemgoldenspearuse", "item.spear.use"},
            {"itemdiamondspearuse", "item.spear.use"},
            {"itemnetheritespearuse", "item.spear.use"}};
        if (!entityType.empty() && entityType != ":" && entityType != "minecraft:") {
            if (key == "step" || key == "land" || key == "jump" || key == "fall" || key == "heavystep") {
                EventSound own;
                const std::string material =
                    extra != 0 && blockNamer ? BlockSoundType(blockNamer(extra)) : "";
                if (events->FindEntity(entityType, "step", own, baby, material) && key == "step" &&
                    entityType != "minecraft:player")
                    return !own.Valid() || own.volumeHi == 0.0f ||
                           Play(own.sound, 1.0f, baby && !own.babyVariant ? 1.3f : 1.0f, position, positional,
                                &own) != 0;
                // A splash potion or a horse lands with its own sound, whatever is below it.
                const bool ownEvent = key != "step" && events->HasEntityEvent(entityType, key, baby);
                if (!ownEvent && !material.empty())
                    return PlayBlockEvent(blockNamer(extra), key == "heavystep" ? "step" : key, position);
            }
            if (PlayEntityEvent(entityType, key, position, baby))
                return true;
        }
        const bool blockEvent = key == "break" || key == "place" || key == "hit" || key == "itemuseon" ||
                                key == "step" || key == "land" || key == "jump" || key == "fall" ||
                                key == "heavystep" || key == "dooropen" || key == "doorclose" ||
                                key == "poweron" || key == "poweroff";
        if (blockEvent && extra != 0 && blockNamer) {
            if (PlayBlockEvent(blockNamer(extra), key == "heavystep" ? "step" : key, position))
                return true;
        }
        if (const auto* mapped = events->FindIndividual(eventId))
            return !mapped->Valid() || mapped->volumeHi == 0.0f ||
                   Play(mapped->sound, 1.0f, 1.0f, position, positional, mapped) != 0;
        if (const auto it = kDirect.find(key); it != kDirect.end())
            return Play(it->second, 1.0f, 1.0f, position, positional);
        return Play(eventId, 1.0f, 1.0f, position, positional);
    }
}
