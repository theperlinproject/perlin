#pragma once
#include "util/JsonValue.hpp"
#include "client/ui/JsonUi.hpp"
#include "client/systems/resources/FontKind.hpp"
#include "client/systems/sprites/UiTextureMeta.hpp"

#include <algorithm>
#include <array>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace perlin::ui {
    struct FactoryItem {
        std::string id;
        Vars vars;
        std::string collection;
        int index = -1;
        std::string identity;
        double age = 0;
    };

    class UiData {
    public:
        virtual ~UiData() = default;
        virtual bool Global(const std::string& name, json::Value& out) const = 0;
        virtual int CollectionSize(const std::string& collection) const {
            return 0;
        }
        virtual bool CollectionValue(const std::string& collection, int index, const std::string& binding,
                                     json::Value& out) const {
            return false;
        }
        virtual std::vector<FactoryItem> Factory(const std::string& name) const {
            return {};
        }
    };

    struct AnimHost {
        struct Rec {
            double start = 0;
            uint64_t seen = 0;
            bool finished = false;
            std::string destroyName, transitionEvent;
            double lastTick = 0, stepElapsed = 0, activation = 0, transitionUntil = 0;
            std::string ownerKey;
            size_t step = 0;
            bool started = false;
            uint64_t playSerial = 0, resetSerial = 0;
            std::unordered_map<std::string, json::Value> written, initial;
        };
        double now = 0;
        uint64_t epoch = 0;
        bool animating = false;
        std::unordered_map<std::string, Rec> recs;
        struct BindingRec {
            json::Value value;
            uint64_t seen = 0, updated = 0;
            bool hasValue = false, visible = false, previousVisible = false;
        };
        std::unordered_map<std::string, BindingRec> bindingRecs;
        std::unordered_map<std::string, double> events;
        std::unordered_map<std::string, uint64_t> eventSerials;
        uint64_t nextEventSerial = 0;
        std::string rootKey;
        std::unordered_set<std::string> destroyed;
        std::unordered_set<std::string> destroyedSeen;
        double TransitionRemaining(const std::string& event) const {
            const auto serial = eventSerials.find(event);
            if (serial == eventSerials.end())
                return 0;
            if (event == "screen.exit_pop") {
                const auto end = eventSerials.find("screen.exit_end");
                if (end != eventSerials.end() && end->second > serial->second)
                    return 0;
            }
            double remaining = 0;
            for (const auto& [key, rec] : recs)
                if (rec.transitionEvent == event && rec.playSerial == serial->second && rec.started &&
                    !rec.finished && rec.seen == epoch)
                    remaining = std::max(remaining, rec.transitionUntil - now);
            return remaining;
        }
        bool TransitionActive(const std::string& event) const {
            return TransitionRemaining(event) > 0;
        }
        void Fire(const std::string& name) {
            if (name.empty())
                return;
            events[name] = now;
            eventSerials[name] = ++nextEventSerial;
            animating = true;
        }
    };

    struct UiServices {
        float scrollOffset = 0;
        std::function<std::shared_ptr<Node>(DeferredFactory&)> factoryTemplate;
        std::function<json::Value(const std::string& ref, const std::string& ns)> animDef;
        AnimHost* anim = nullptr;
        std::function<float(const std::string& text, float scale, FontKind font)> textWidth;
        std::function<float(float scale, FontKind font)> lineHeight;
        std::function<bool(const std::string& texture, int& width, int& height)> textureSize;
        std::function<bool(const std::string& texture, int& width, int& height)> textureBaseSize;
        std::function<std::shared_ptr<const AsepriteAnimation>(const std::string& texture)> textureAnimation;
        std::function<std::string(const std::string& key)> localize;
    };

    struct LNode {
        const Node* src = nullptr;
        std::string type;
        std::string id;
        bool visible = true, enabled = true;
        // A finite authored transition can temporarily leave this control or its descendants
        // absent from the emitted scene. Do not treat that as a missing form template.
        bool layoutAnimationPending = false;
        std::string instanceKey;
        double initialAnimationAge = 0;
        json::Value bag = json::Value::MakeObject();
        json::Value p = json::Value::MakeObject();
        float x = 0, y = 0, w = 0, h = 0;
        float ax = 0, ay = 0;
        // Populated only for a native scroll_view thumb.
        float scrollTrackTop = 0, scrollTrackHeight = 0, scrollMax = 0;
        float scrollTrackX = 0, scrollTrackWidth = 0;
        int layer = 0;
        float alpha = 1.0f;
        float descendantAlpha = 1.0f;
        std::string collection;
        int index = -1;
        int rawChatIndex = -1;
        std::string text;
        std::vector<std::unique_ptr<LNode>> kids;

        // A node belongs to a single evaluation. Repeated identical measure passes
        // (common with deeply nested percent-sized panels) need not walk its subtree again.
        bool measured = false;
        std::array<float, 7> measureInputs{};
        bool dependsW = false, dependsH = false;
        bool fromFactory = false;
        bool needSibW = false, needSibH = false;
        int textLines = 1;
        float textWidth = 0;
        std::vector<std::string> lines;

        std::string Str(const char* key, const std::string& fallback = {}) const {
            const json::Value* v = p.Find(key);
            return v && v->IsString() ? v->string : fallback;
        }
        double Num(const char* key, double fallback) const {
            const json::Value* v = p.Find(key);
            return v && v->IsNumber() ? v->number : fallback;
        }
        bool Bool(const char* key, bool fallback) const {
            const json::Value* v = p.Find(key);
            if (!v)
                return fallback;
            if (v->IsBool())
                return v->boolean;
            if (v->IsNumber())
                return v->number != 0;
            return fallback;
        }
        const json::Value* Get(const char* key) const {
            return p.Find(key);
        }
    };

    std::unique_ptr<LNode> EvaluateTree(const Node& root, const UiData& data, const UiServices& services,
                                        float guiW, float guiH);
}
