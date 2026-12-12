#pragma once
#include <array>
#include <cstdint>
#include <string_view>
#include <functional>
#include <memory>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace perlin::molang {
    struct Value {
        double n = 0;
        std::string s;
        bool isString = false;
        static Value Num(double v) {
            Value r;
            r.n = v;
            return r;
        }
        static Value Str(std::string v) {
            Value r;
            r.s = std::move(v);
            r.isString = true;
            return r;
        }
        bool Truthy() const {
            return isString ? !s.empty() : n != 0.0;
        }
    };
    using Args = std::vector<Value>;

    bool ItemUseQuery(std::string_view name, const Args& args, Value& out, bool usingItem, bool offhand,
                      float usedTicks, float maxTicks);

    // Hot query names resolved once per parsed expression, so hosts can
    // switch on a number instead of comparing strings for every evaluation.
    // The numbering is global (host independent); unknown names are Unknown.
    enum class QueryCode : int16_t {
        Unknown = -1,
        AnimTime,
        LifeTime,
        ModifiedDistanceMoved,
        WalkDistance,
        ModifiedMoveSpeed,
        GroundSpeed,
        VerticalSpeed,
        DeltaTime,
        FrameAlpha,
        YawSpeed,
        TimeOfDay,
        IsOnGround,
        IsAlive,
        IsMoving,
        IsFirstPerson,
        HeadXRotation,
        HeadYRotation,
        BodyYRotation,
        Count
    };
    QueryCode ResolveQuery(std::string_view name);

    struct Host {
        virtual ~Host() = default;
        virtual bool Query(const std::string& name, const Args& args, Value& out) {
            (void)name;
            (void)args;
            (void)out;
            return false;
        }
        // Same result as Query(name, ...); `code` is ResolveQuery(name).
        // Override to answer common queries without string comparisons.
        virtual bool QueryFast(QueryCode code, const std::string& name, const Args& args, Value& out) {
            (void)code;
            return Query(name, args, out);
        }
        virtual bool Volatile(const std::string&) const {
            return true;
        }
        virtual bool Context(const std::string& name, Value& out) {
            (void)name;
            (void)out;
            return false;
        }
    };

    using ArrayTable = std::map<std::string, std::vector<Value>, std::less<>>;

    using VariableTable = std::unordered_map<std::string, Value>;
    inline constexpr std::array<std::string_view, 12> ParticleVariableNames = {
        "emitter_age",       "emitter_lifetime",  "emitter_random_1",  "emitter_random_2",
        "emitter_random_3",  "emitter_random_4",  "particle_age",      "particle_lifetime",
        "particle_random_1", "particle_random_2", "particle_random_3", "particle_random_4"};

    struct Scope {
        Host* host = nullptr;
        VariableTable variables;
        // Borrowed only during a synchronous particle evaluation. Writes and
        // curve results remain local and override the fixed slots/base table.
        const VariableTable* particleBase = nullptr;
        std::array<double, 12> particleSlots{};
        void BorrowParticleVariables(const VariableTable& base, const std::array<double, 12>& slots) {
            variables.clear();
            particleBase = &base;
            particleSlots = slots;
        }
        Value ReadVariable(const std::string& name, int slot = -1) const {
            if (!variables.empty()) {
                const auto it = variables.find(name);
                if (it != variables.end())
                    return it->second;
            }
            if (particleBase) {
                if (slot >= 0)
                    return Value::Num(particleSlots[static_cast<size_t>(slot)]);
                const auto it = particleBase->find(name);
                if (it != particleBase->end())
                    return it->second;
            }
            return Value::Num(0);
        }
        double NumberVariable(const std::string& name, int slot = -1) const {
            if (!variables.empty()) {
                const auto it = variables.find(name);
                if (it != variables.end())
                    return it->second.n;
            }
            if (particleBase) {
                if (slot >= 0)
                    return particleSlots[static_cast<size_t>(slot)];
                const auto it = particleBase->find(name);
                if (it != particleBase->end())
                    return it->second.n;
            }
            return 0;
        }
        std::unordered_map<std::string, Value> temps;
        std::unordered_map<std::string, std::vector<Value>> arrays;
        std::shared_ptr<const ArrayTable> sharedArrays;
        // Render-controller arrays are immutable after parsing. Owning a shared
        // reference also preserves the previous controller's arrays between
        // condition evaluations and across resource-pack replacement.
        void UseArrays(const std::shared_ptr<const ArrayTable>& table) {
            arrays.clear();
            sharedArrays = table;
        }
        const std::vector<Value>* FindArray(const std::string& name) const {
            if (sharedArrays) {
                const auto it = sharedArrays->find(name);
                return it == sharedArrays->end() ? nullptr : &it->second;
            }
            const auto it = arrays.find(name);
            return it == arrays.end() ? nullptr : &it->second;
        }
        bool cacheQueries = false;
        std::unordered_map<const void*, Value> queryCache;
        double stateTime = 0;
        double keyFrameLerpTime = 0;
        double thisValue = 0;
        double thisVec[3] = {0, 0, 0};
    };

    class Expr {
    public:
        static std::shared_ptr<Expr> Parse(const std::string& text);
        static std::shared_ptr<Expr> Constant(double v);

        Value Eval(Scope& scope) const;
        double Number(Scope& scope) const;
        bool IsConstant() const;
        bool Ok() const {
            return ok;
        }

        struct Node;

    private:
        std::shared_ptr<Node> root;
        bool ok = true;
    };
}
