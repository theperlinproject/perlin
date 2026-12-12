#include <string_view>
#include "client/systems/attachable/MolangNode.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <random>

namespace perlin::molang {
    using namespace std::string_view_literals;
    namespace {
        using Node = Expr::Node;
        constexpr double kPi = 3.14159265358979323846;

        std::mt19937& Rng() {
            static std::mt19937 rng(0x5eed);
            return rng;
        }

        struct ReturnSignal {
            bool hit = false;
            Value value;
        };

        Value Eval(const Node& n, Scope& s, ReturnSignal& ret);

        double EvalNum(const Node& n, Scope& s, ReturnSignal& ret);

        Value Call(const Node& n, Scope& s, ReturnSignal& ret) {
            const std::string& name = n.text;
            double av[4] = {0, 0, 0, 0};
            Args args;
            if (n.isMath) {
                for (size_t i = 0; i < n.kids.size(); i++) {
                    const double v = EvalNum(*n.kids[i], s, ret);
                    if (i < 4)
                        av[i] = v;
                }
            } else {
                args.reserve(n.kids.size());
                for (const auto& k : n.kids)
                    args.push_back(Eval(*k, s, ret));
            }
            const auto a = [&](size_t i) {
                return i < 4 ? av[i] : 0.0;
            };
            if (n.isMath) {
                const std::string& f = n.key;
                const double deg = kPi / 180.0;
                switch (n.mathOp) {
                case Node::M_sin:
                    return Value::Num(std::sin(a(0) * deg));
                case Node::M_cos:
                    return Value::Num(std::cos(a(0) * deg));
                case Node::M_asin:
                    return Value::Num(std::asin(a(0)) / deg);
                case Node::M_acos:
                    return Value::Num(std::acos(a(0)) / deg);
                case Node::M_atan:
                    return Value::Num(std::atan(a(0)) / deg);
                case Node::M_atan2:
                    return Value::Num(std::atan2(a(0), a(1)) / deg);
                case Node::M_abs:
                    return Value::Num(std::fabs(a(0)));
                case Node::M_sqrt:
                    return Value::Num(std::sqrt(std::max(0.0, a(0))));
                case Node::M_exp:
                    return Value::Num(std::exp(a(0)));
                case Node::M_ln:
                    return Value::Num(std::log(a(0)));
                case Node::M_pow:
                    return Value::Num(std::pow(a(0), a(1)));
                case Node::M_floor:
                    return Value::Num(std::floor(a(0)));
                case Node::M_ceil:
                    return Value::Num(std::ceil(a(0)));
                case Node::M_round:
                    return Value::Num(std::round(a(0)));
                case Node::M_trunc:
                    return Value::Num(std::trunc(a(0)));
                case Node::M_min:
                    return Value::Num(std::min(a(0), a(1)));
                case Node::M_max:
                    return Value::Num(std::max(a(0), a(1)));
                case Node::M_mod:
                    return Value::Num(a(1) != 0 ? std::fmod(a(0), a(1)) : 0.0);
                case Node::M_clamp:
                    return Value::Num(std::min(std::max(a(0), a(1)), a(2)));
                case Node::M_lerp:
                    return Value::Num(a(0) + (a(1) - a(0)) * a(2));
                case Node::M_lerprotate: {
                    double d = std::fmod(a(1) - a(0), 360.0);
                    if (d > 180)
                        d -= 360;
                    if (d < -180)
                        d += 360;
                    return Value::Num(a(0) + d * a(2));
                }
                case Node::M_min_angle: {
                    double v = std::fmod(a(0), 360.0);
                    if (v >= 180)
                        v -= 360;
                    if (v < -180)
                        v += 360;
                    return Value::Num(v);
                }
                case Node::M_pi:
                    return Value::Num(kPi);
                case Node::M_random:
                    return Value::Num(a(0) +
                                      (a(1) - a(0)) * std::uniform_real_distribution<double>(0, 1)(Rng()));
                case Node::M_random_integer: {
                    const int lo = static_cast<int>(a(0)), hi = static_cast<int>(std::max(a(0), a(1)));
                    return Value::Num(std::uniform_int_distribution<int>(lo, hi)(Rng()));
                }
                case Node::M_die_roll:
                case Node::M_die_roll_integer: {
                    double sum = 0;
                    for (int i = 0; i < static_cast<int>(a(0)); i++)
                        sum += a(1) + (a(2) - a(1)) * std::uniform_real_distribution<double>(0, 1)(Rng());
                    return Value::Num(n.mathOp == Node::M_die_roll ? sum : std::floor(sum));
                }
                case Node::M_sign:
                    return Value::Num(a(0) > 0 ? 1.0 : a(0) < 0 ? -1.0 : 0.0);
                case Node::M_copy_sign:
                    return Value::Num(std::copysign(std::fabs(a(0)), a(1)));
                case Node::M_inverse_lerp:
                    return Value::Num(a(1) == a(0) ? 0.0 : (a(2) - a(0)) / (a(1) - a(0)));
                case Node::M_sinh:
                    return Value::Num(std::sinh(a(0)));
                case Node::M_cosh:
                    return Value::Num(std::cosh(a(0)));
                case Node::M_tanh:
                    return Value::Num(std::tanh(a(0)));
                case Node::M_ease: {
                    const double t = std::clamp(a(2), 0.0, 1.0);
                    const std::string_view k = std::string_view(f).substr(5);
                    auto in = [&](std::string_view n, double x) {
                        if (n == "sine"sv)
                            return 1 - std::cos(x * kPi / 2);
                        if (n == "quad"sv)
                            return x * x;
                        if (n == "cubic"sv)
                            return x * x * x;
                        if (n == "quart"sv)
                            return x * x * x * x;
                        if (n == "quint"sv)
                            return x * x * x * x * x;
                        if (n == "expo"sv)
                            return x == 0 ? 0.0 : std::pow(2.0, 10 * x - 10);
                        if (n == "circ"sv)
                            return 1 - std::sqrt(1 - x * x);
                        if (n == "back"sv)
                            return 2.70158 * x * x * x - 1.70158 * x * x;
                        if (n == "elastic"sv)
                            return x == 0 || x == 1 ? x
                                                    : -std::pow(2.0, 10 * x - 10) *
                                                          std::sin((x * 10 - 10.75) * (2 * kPi / 3));
                        if (n == "bounce"sv) {
                            const double y = 1 - x;
                            double r;
                            if (y < 1 / 2.75)
                                r = 7.5625 * y * y;
                            else if (y < 2 / 2.75) {
                                const double z = y - 1.5 / 2.75;
                                r = 7.5625 * z * z + 0.75;
                            } else if (y < 2.5 / 2.75) {
                                const double z = y - 2.25 / 2.75;
                                r = 7.5625 * z * z + 0.9375;
                            } else {
                                const double z = y - 2.625 / 2.75;
                                r = 7.5625 * z * z + 0.984375;
                            }
                            return 1 - r;
                        }
                        return x;
                    };
                    double w = t;
                    if (k.starts_with("in_out_")) {
                        const std::string_view n = k.substr(7);
                        w = t < 0.5 ? in(n, t * 2) / 2 : 1 - in(n, (1 - t) * 2) / 2;
                    } else if (k.starts_with("in_")) {
                        w = in(k.substr(3), t);
                    } else if (k.starts_with("out_")) {
                        w = 1 - in(k.substr(4), 1 - t);
                    }
                    return Value::Num(a(0) + (a(1) - a(0)) * w);
                }
                case Node::M_hermite_blend: {
                    const double t = a(0);
                    return Value::Num(3 * t * t - 2 * t * t * t);
                }
                default:
                    break;
                }
                return Value::Num(0);
            }
            if (name == "query.state_time"sv || name == "context.state_time"sv)
                return Value::Num(s.stateTime);
            if (name == "query.key_frame_lerp_time"sv)
                return Value::Num(s.keyFrameLerpTime);
            if (s.host && n.varKind == Node::VQuery) {
                Value out;
                if (s.host->QueryFast(n.query, n.key, args, out))
                    return out;
            }
            return Value::Num(0);
        }

        double EvalNum(const Node& n, Scope& s, ReturnSignal& ret) {
            switch (n.kind) {
            case Node::Num:
                return n.number;
            case Node::Var:
                if (n.varKind == Node::VVariable)
                    return s.NumberVariable(n.key, n.particleSlot);
                if (n.varKind == Node::VTemp) {
                    const auto it = s.temps.find(n.key);
                    return it == s.temps.end() ? 0.0 : it->second.n;
                }
                return Eval(n, s, ret).n;
            case Node::Binary: {
                switch (n.op) {
                case '+':
                    return EvalNum(*n.kids[0], s, ret) + EvalNum(*n.kids[1], s, ret);
                case '-':
                    return EvalNum(*n.kids[0], s, ret) - EvalNum(*n.kids[1], s, ret);
                case '*':
                    return EvalNum(*n.kids[0], s, ret) * EvalNum(*n.kids[1], s, ret);
                case '/': {
                    const double l = EvalNum(*n.kids[0], s, ret);
                    const double r = EvalNum(*n.kids[1], s, ret);
                    return r != 0 ? l / r : 0.0;
                }
                case '<': {
                    const double l = EvalNum(*n.kids[0], s, ret);
                    return l < EvalNum(*n.kids[1], s, ret) ? 1.0 : 0.0;
                }
                case '>': {
                    const double l = EvalNum(*n.kids[0], s, ret);
                    return l > EvalNum(*n.kids[1], s, ret) ? 1.0 : 0.0;
                }
                case 'l': {
                    const double l = EvalNum(*n.kids[0], s, ret);
                    return l <= EvalNum(*n.kids[1], s, ret) ? 1.0 : 0.0;
                }
                case 'g': {
                    const double l = EvalNum(*n.kids[0], s, ret);
                    return l >= EvalNum(*n.kids[1], s, ret) ? 1.0 : 0.0;
                }
                default:
                    return Eval(n, s, ret).n;
                }
            }
            case Node::Unary:
                if (n.op == '-')
                    return -EvalNum(*n.kids[0], s, ret);
                return Eval(n, s, ret).n;
            case Node::Call:
                return Call(n, s, ret).n;
            default:
                return Eval(n, s, ret).n;
            }
        }

        Value Eval(const Node& n, Scope& s, ReturnSignal& ret) {
            switch (n.kind) {
            case Node::Num:
                return Value::Num(n.number);
            case Node::Str:
                return Value::Str(n.text);
            case Node::Var: {
                switch (n.varKind) {
                case Node::VVariable: {
                    return s.ReadVariable(n.key, n.particleSlot);
                }
                case Node::VTemp: {
                    const auto it = s.temps.find(n.key);
                    return it != s.temps.end() ? it->second : Value::Num(0);
                }
                case Node::VQuery: {
                    if (n.key == "state_time")
                        return Value::Num(s.stateTime);
                    if (n.key == "key_frame_lerp_time")
                        return Value::Num(s.keyFrameLerpTime);
                    if (!s.host)
                        return Value::Str(n.text);
                    if (s.cacheQueries) {
                        if (n.cacheable < 0)
                            n.cacheable = s.host->Volatile(n.key) ? 0 : 1;
                        if (n.cacheable == 1) {
                            const auto it = s.queryCache.find(&n);
                            if (it != s.queryCache.end())
                                return it->second;
                            Value out;
                            if (!s.host->QueryFast(n.query, n.key, {}, out))
                                out = Value::Num(0);
                            s.queryCache.emplace(&n, out);
                            return out;
                        }
                    }
                    Value out;
                    if (s.host->QueryFast(n.query, n.key, {}, out))
                        return out;
                    return Value::Num(0);
                }
                case Node::VContext: {
                    if (n.key == "state_time")
                        return Value::Num(s.stateTime);
                    if (!s.host)
                        return Value::Str(n.text);
                    Value out;
                    if (s.host->Context(n.key, out))
                        return out;
                    return Value::Num(0);
                }
                case Node::VThis:
                    return Value::Num(s.thisValue);
                case Node::VPi:
                    return Value::Num(kPi);
                case Node::VTrue:
                    return Value::Num(1);
                case Node::VFalse:
                    return Value::Num(0);
                default:
                    return Value::Str(n.text);
                }
            }
            case Node::Call:
                return Call(n, s, ret);
            case Node::Index: {
                const Value i = Eval(*n.kids[0], s, ret);
                const auto* values = s.FindArray(n.text);
                if (!values || values->empty())
                    return Value::Num(0);
                const long size = static_cast<long>(values->size());
                long idx = static_cast<long>(std::floor(i.n));
                idx = std::clamp(idx, 0L, size - 1);
                return (*values)[static_cast<size_t>(idx)];
            }
            case Node::Unary: {
                const Value v = Eval(*n.kids[0], s, ret);
                return Value::Num(n.op == '-' ? -v.n : (v.Truthy() ? 0.0 : 1.0));
            }
            case Node::Binary: {
                if (n.op == '&') {
                    const Value l = Eval(*n.kids[0], s, ret);
                    return Value::Num(l.Truthy() && Eval(*n.kids[1], s, ret).Truthy() ? 1.0 : 0.0);
                }
                if (n.op == '|') {
                    const Value l = Eval(*n.kids[0], s, ret);
                    return Value::Num(l.Truthy() || Eval(*n.kids[1], s, ret).Truthy() ? 1.0 : 0.0);
                }
                const Value l = Eval(*n.kids[0], s, ret);
                const Value r = Eval(*n.kids[1], s, ret);
                if (n.op == '=' || n.op == '!') {
                    bool eq;
                    if (l.isString || r.isString) {
                        const auto text = [](const Value& v) {
                            std::string t = v.isString ? v.s : std::string();
                            for (char& c : t)
                                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                            return t;
                        };
                        eq = l.isString && r.isString && text(l) == text(r);
                    } else {
                        eq = l.n == r.n;
                    }
                    return Value::Num((n.op == '=') == eq ? 1.0 : 0.0);
                }
                switch (n.op) {
                case '+':
                    return Value::Num(l.n + r.n);
                case '-':
                    return Value::Num(l.n - r.n);
                case '*':
                    return Value::Num(l.n * r.n);
                case '/':
                    return Value::Num(r.n != 0 ? l.n / r.n : 0.0);
                case '<':
                    return Value::Num(l.n < r.n);
                case '>':
                    return Value::Num(l.n > r.n);
                case 'l':
                    return Value::Num(l.n <= r.n);
                case 'g':
                    return Value::Num(l.n >= r.n);
                default:
                    return Value::Num(0);
                }
            }
            case Node::Ternary:
                return Eval(*n.kids[0], s, ret).Truthy() ? Eval(*n.kids[1], s, ret)
                                                         : Eval(*n.kids[2], s, ret);
            case Node::Coalesce: {
                const Value l = Eval(*n.kids[0], s, ret);
                return l.isString && l.s.contains('.') ? Eval(*n.kids[1], s, ret) : l;
            }
            case Node::Assign: {
                const Value v = Eval(*n.kids[0], s, ret);
                if (n.varKind == Node::VVariable)
                    s.variables[n.key] = v;
                else if (n.varKind == Node::VTemp)
                    s.temps[n.key] = v;
                return Value::Num(0);
            }
            case Node::Return: {
                ret.hit = true;
                ret.value = Eval(*n.kids[0], s, ret);
                return ret.value;
            }
            case Node::Block: {
                Value last;
                for (const auto& k : n.kids) {
                    last = Eval(*k, s, ret);
                    if (ret.hit)
                        return ret.value;
                }
                return last;
            }
            }
            return Value::Num(0);
        }

        bool Constant(const Node& n) {
            if (n.kind == Node::Num)
                return true;
            if (n.kind == Node::Block)
                return n.kids.size() == 1 && Constant(*n.kids[0]);
            if (n.kind == Node::Unary)
                return Constant(*n.kids[0]);
            if (n.kind == Node::Binary)
                return Constant(*n.kids[0]) && Constant(*n.kids[1]);
            return false;
        }
    }

    Value Expr::Eval(Scope& scope) const {
        if (!root)
            return Value::Num(0);
        ReturnSignal ret;
        return molang::Eval(*root, scope, ret);
    }

    double Expr::Number(Scope& scope) const {
        if (!root)
            return 0.0;
        ReturnSignal ret;
        return molang::EvalNum(*root, scope, ret);
    }

    bool Expr::IsConstant() const {
        return root && molang::Constant(*root);
    }
}
