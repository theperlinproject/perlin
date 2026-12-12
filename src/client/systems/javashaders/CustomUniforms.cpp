#include "client/systems/javashaders/UniformMath.hpp"
#include "client/systems/javashaders/UniformTable.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <ctime>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <set>

namespace perlin::jshader {
    double Fract(double v) {
        return v - std::floor(v);
    }

    namespace {
        struct Value {
            double v[4] = {0, 0, 0, 0};
            int n = 1;
        };

        struct Node {
            enum class Kind { Number, Variable, Unary, Binary, Call } kind = Kind::Number;
            double number = 0;
            std::string text;
            std::vector<int> children;
        };

        struct Lexer {
            enum class T { End, Number, Ident, Op } type = T::End;
            std::string text;
            double number = 0;
        };

        class Parser {
        public:
            explicit Parser(const std::string& s) : src(s) {
                Next();
            }
            std::vector<Node> pool;
            int Parse() {
                const int root = Expr();
                if (cur.type != Lexer::T::End)
                    error = "unexpected '" + cur.text + "'";
                return root;
            }
            std::string error;

        private:
            const std::string& src;
            size_t pos = 0;
            Lexer cur;

            int Make(Node::Kind k, std::string text = {}, std::vector<int> kids = {}, double number = 0) {
                Node n;
                n.kind = k;
                n.text = std::move(text);
                n.children = std::move(kids);
                n.number = number;
                pool.push_back(std::move(n));
                return static_cast<int>(pool.size()) - 1;
            }

            void Next() {
                while (pos < src.size() && std::isspace(static_cast<unsigned char>(src[pos])))
                    pos++;
                cur = {};
                if (pos >= src.size())
                    return;
                const char c = src[pos];
                if (std::isdigit(static_cast<unsigned char>(c)) ||
                    (c == '.' && pos + 1 < src.size() &&
                     std::isdigit(static_cast<unsigned char>(src[pos + 1])))) {
                    size_t e = pos;
                    while (e < src.size() &&
                           (std::isdigit(static_cast<unsigned char>(src[e])) || src[e] == '.'))
                        e++;
                    if (e < src.size() && (src[e] == 'e' || src[e] == 'E')) {
                        size_t f = e + 1;
                        if (f < src.size() && (src[f] == '+' || src[f] == '-'))
                            f++;
                        if (f < src.size() && std::isdigit(static_cast<unsigned char>(src[f]))) {
                            while (f < src.size() && std::isdigit(static_cast<unsigned char>(src[f])))
                                f++;
                            e = f;
                        }
                    }
                    cur.type = Lexer::T::Number;
                    cur.text = src.substr(pos, e - pos);
                    cur.number = std::atof(cur.text.c_str());
                    if (e < src.size() && (src[e] == 'f' || src[e] == 'F'))
                        e++;
                    pos = e;
                    return;
                }
                if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
                    size_t e = pos;
                    while (e < src.size() && (std::isalnum(static_cast<unsigned char>(src[e])) ||
                                              src[e] == '_' || src[e] == '.'))
                        e++;
                    cur.type = Lexer::T::Ident;
                    cur.text = src.substr(pos, e - pos);
                    pos = e;
                    return;
                }
                cur.type = Lexer::T::Op;
                static const char* two[] = {"&&", "||", "==", "!=", "<=", ">="};
                for (const char* t : two)
                    if (src.compare(pos, 2, t) == 0) {
                        cur.text = t;
                        pos += 2;
                        return;
                    }
                cur.text = std::string(1, c);
                pos++;
            }

            bool IsOp(const char* o) const {
                return cur.type == Lexer::T::Op && cur.text == o;
            }

            int Expr() {
                return Or();
            }
            int Or() {
                int l = And();
                while (IsOp("||")) {
                    Next();
                    int r = And();
                    l = Make(Node::Kind::Binary, "||", {l, r});
                }
                return l;
            }
            int And() {
                int l = Cmp();
                while (IsOp("&&")) {
                    Next();
                    int r = Cmp();
                    l = Make(Node::Kind::Binary, "&&", {l, r});
                }
                return l;
            }
            int Cmp() {
                int l = Add();
                while (IsOp("==") || IsOp("!=") || IsOp("<") || IsOp(">") || IsOp("<=") || IsOp(">=")) {
                    std::string op = cur.text;
                    Next();
                    int r = Add();
                    l = Make(Node::Kind::Binary, op, {l, r});
                }
                return l;
            }
            int Add() {
                int l = Mul();
                while (IsOp("+") || IsOp("-")) {
                    std::string op = cur.text;
                    Next();
                    int r = Mul();
                    l = Make(Node::Kind::Binary, op, {l, r});
                }
                return l;
            }
            int Mul() {
                int l = Unary();
                while (IsOp("*") || IsOp("/") || IsOp("%")) {
                    std::string op = cur.text;
                    Next();
                    int r = Unary();
                    l = Make(Node::Kind::Binary, op, {l, r});
                }
                return l;
            }
            int Unary() {
                if (IsOp("-")) {
                    Next();
                    int c = Unary();
                    return Make(Node::Kind::Unary, "-", {c});
                }
                if (IsOp("+")) {
                    Next();
                    return Unary();
                }
                if (IsOp("!")) {
                    Next();
                    int c = Unary();
                    return Make(Node::Kind::Unary, "!", {c});
                }
                return Primary();
            }
            int Primary() {
                if (cur.type == Lexer::T::Number) {
                    const double n = cur.number;
                    Next();
                    return Make(Node::Kind::Number, {}, {}, n);
                }
                if (cur.type == Lexer::T::Ident) {
                    std::string name = cur.text;
                    Next();
                    if (IsOp("(")) {
                        Next();
                        std::vector<int> args;
                        if (!IsOp(")")) {
                            for (;;) {
                                args.push_back(Expr());
                                if (IsOp(",")) {
                                    Next();
                                    continue;
                                }
                                break;
                            }
                        }
                        if (!IsOp(")")) {
                            error = "missing ')'";
                            return Make(Node::Kind::Number);
                        }
                        Next();
                        return Make(Node::Kind::Call, name, args);
                    }
                    return Make(Node::Kind::Variable, name);
                }
                if (IsOp("(")) {
                    Next();
                    int e = Expr();
                    if (!IsOp(")")) {
                        error = "missing ')'";
                        return e;
                    }
                    Next();
                    return e;
                }
                error = "unexpected '" + cur.text + "'";
                if (cur.type != Lexer::T::End)
                    Next();
                return Make(Node::Kind::Number);
            }
        };
    }

    struct CustomUniforms::Impl {
        struct Compiled {
            Def def;
            std::vector<Node> pool;
            int root = 0;
            Value value;
            int stamp = -1;
        };
        std::vector<Compiled> items;
        std::unordered_map<std::string, size_t> byName;
        struct Smooth {
            double current = 0;
            bool init = false;
        };
        std::map<int, Smooth> smooth;
        const FrameState* frame = nullptr;
        const UniformTable* table = nullptr;
        int stamp = 0;
        int depth = 0;

        Value Eval(Compiled& unit, int idx);
        Value Resolve(const std::string& name);
        void Run(Compiled& c);
    };

    CustomUniforms::CustomUniforms() : impl(std::make_unique<Impl>()) {}
    CustomUniforms::~CustomUniforms() = default;
    size_t CustomUniforms::Count() const {
        return impl->items.size();
    }
    bool CustomUniforms::Has(const std::string& name) const {
        return impl->byName.contains(name);
    }

    std::string CustomUniforms::TypeOf(const std::string& name) const {
        const auto it = impl->byName.find(name);
        return it == impl->byName.end() ? std::string() : impl->items[it->second].def.type;
    }

    std::vector<std::string>
    CustomUniforms::Load(const std::vector<std::pair<std::string, std::string>>& props) {
        std::vector<std::string> problems;
        impl->items.clear();
        impl->byName.clear();
        for (const auto& kv : props) {
            const std::string& key = kv.first;
            bool variable = false;
            std::string rest;
            if (key.starts_with("uniform."))
                rest = key.substr(8);
            else if (key.starts_with("variable.")) {
                rest = key.substr(9);
                variable = true;
            } else
                continue;
            const size_t dot = rest.find('.');
            if (dot == std::string::npos) {
                problems.push_back("bad custom uniform key " + key);
                continue;
            }
            Impl::Compiled c;
            c.def.type = rest.substr(0, dot);
            c.def.name = rest.substr(dot + 1);
            c.def.source = kv.second;
            c.def.variable = variable;
            Parser parser(kv.second);
            c.root = parser.Parse();
            if (!parser.error.empty()) {
                problems.push_back(key + ": " + parser.error);
                continue;
            }
            c.pool = std::move(parser.pool);
            impl->byName[c.def.name] = impl->items.size();
            impl->items.push_back(std::move(c));
        }
        return problems;
    }

    Value CustomUniforms::Impl::Resolve(const std::string& name) {
        Value out;
        const auto it = byName.find(name);
        if (it != byName.end()) {
            Compiled& c = items[it->second];
            if (c.stamp != stamp) {
                if (depth > 32)
                    return out;
                c.stamp = stamp;
                depth++;
                Run(c);
                depth--;
            }
            return c.value;
        }
        if (const size_t dot = name.find('.');
            dot != std::string::npos && dot + 2 == name.size() && byName.contains(name.substr(0, dot))) {
            const Value whole = Resolve(name.substr(0, dot));
            const char c = name[dot + 1];
            const int idx = (c == 'x' || c == 'r' || c == 's')   ? 0
                            : (c == 'y' || c == 'g' || c == 't') ? 1
                            : (c == 'z' || c == 'b' || c == 'p') ? 2
                                                                 : 3;
            out.v[0] = idx < whole.n ? whole.v[idx] : 0.0;
            return out;
        }
        if (name == "true") {
            out.v[0] = 1;
            return out;
        }
        if (name == "false") {
            out.v[0] = 0;
            return out;
        }
        if (name == "pi") {
            out.v[0] = 3.14159265358979323846;
            return out;
        }
        UniformTable::Context ctx;
        PackDrawState draw;
        ctx.frame = frame;
        ctx.draw = &draw;
        float tmp[16] = {};
        int comps = 0;
        std::string base = name, swizzle;
        const size_t dot = name.find('.');
        if (dot != std::string::npos) {
            base = name.substr(0, dot);
            swizzle = name.substr(dot + 1);
        }
        if (table->Evaluate(base, ctx, tmp, comps)) {
            if (swizzle.empty()) {
                out.v[0] = tmp[0];
                for (int i = 1; i < std::min(comps, 4); i++)
                    out.v[i] = tmp[i];
                out.n = std::min(comps, 4);
            } else if (swizzle.size() == 3 && std::isdigit(static_cast<unsigned char>(swizzle[0])) &&
                       swizzle[1] == '.' && std::isdigit(static_cast<unsigned char>(swizzle[2]))) {
                const int dim = comps >= 16 ? 4 : comps >= 9 ? 3 : 2;
                const int col = swizzle[0] - '0', row = swizzle[2] - '0';
                const int idx = col * dim + row;
                out.v[0] = col < dim && row < dim && idx < comps ? tmp[idx] : 0.0;
            } else {
                const char c = swizzle[0];
                const int idx = (c == 'x' || c == 'r' || c == 's')   ? 0
                                : (c == 'y' || c == 'g' || c == 't') ? 1
                                : (c == 'z' || c == 'b' || c == 'p') ? 2
                                                                     : 3;
                out.v[0] = idx < comps ? tmp[idx] : 0.0;
            }
        }
        return out;
    }

    void CustomUniforms::Impl::Run(Compiled& c) {
        c.value = Eval(c, c.root);
    }

    Value CustomUniforms::Impl::Eval(Compiled& unit, int idx) {
        const Node& n = unit.pool[static_cast<size_t>(idx)];
        Value r;
        auto num = [&](int child) {
            return Eval(unit, child).v[0];
        };
        switch (n.kind) {
        case Node::Kind::Number:
            r.v[0] = n.number;
            return r;
        case Node::Kind::Variable:
            return Resolve(n.text);
        case Node::Kind::Unary: {
            const double a = num(n.children[0]);
            r.v[0] = n.text == "-" ? -a : (a == 0.0 ? 1.0 : 0.0);
            return r;
        }
        case Node::Kind::Binary: {
            const double a = num(n.children[0]);
            if (n.text == "&&") {
                r.v[0] = (a != 0.0 && num(n.children[1]) != 0.0) ? 1.0 : 0.0;
                return r;
            }
            if (n.text == "||") {
                r.v[0] = (a != 0.0 || num(n.children[1]) != 0.0) ? 1.0 : 0.0;
                return r;
            }
            const double b = num(n.children[1]);
            const std::string& o = n.text;
            if (o == "+")
                r.v[0] = a + b;
            else if (o == "-")
                r.v[0] = a - b;
            else if (o == "*")
                r.v[0] = a * b;
            else if (o == "/")
                r.v[0] = b == 0.0 ? 0.0 : a / b;
            else if (o == "%")
                r.v[0] = b == 0.0 ? 0.0 : std::fmod(a, b);
            else if (o == "==")
                r.v[0] = a == b;
            else if (o == "!=")
                r.v[0] = a != b;
            else if (o == "<")
                r.v[0] = a < b;
            else if (o == ">")
                r.v[0] = a > b;
            else if (o == "<=")
                r.v[0] = a <= b;
            else if (o == ">=")
                r.v[0] = a >= b;
            return r;
        }
        case Node::Kind::Call: {
            const std::string& f = n.text;
            const size_t argc = n.children.size();
            if (f == "if") {
                size_t i = 0;
                for (; i + 1 < argc; i += 2)
                    if (num(n.children[i]) != 0.0)
                        return Eval(unit, n.children[i + 1]);
                if (i < argc)
                    return Eval(unit, n.children[i]);
                return r;
            }
            if (f == "vec2" || f == "vec3" || f == "vec4") {
                const int want = f[3] - '0';
                r.n = want;
                for (int i = 0; i < want; i++)
                    r.v[i] = i < static_cast<int>(argc) ? num(n.children[static_cast<size_t>(i)]) : 0.0;
                return r;
            }
            std::vector<double> a;
            a.reserve(n.children.size());
            for (int c : n.children)
                a.push_back(num(c));
            auto arg = [&](size_t i) {
                return i < a.size() ? a[i] : 0.0;
            };
            if (f == "in") {
                r.v[0] = 0;
                for (size_t i = 1; i < a.size(); i++)
                    if (a[0] == a[i])
                        r.v[0] = 1;
                return r;
            }
            if (f == "smooth") {
                int id = 0;
                size_t base = 0;
                if (a.size() >= 4) {
                    id = static_cast<int>(a[0]);
                    base = 1;
                } else
                    id = idx * 131 + static_cast<int>(reinterpret_cast<std::uintptr_t>(&unit) & 0xffff);
                const double target = arg(base);
                const double up = arg(base + 1), down = a.size() > base + 2 ? arg(base + 2) : arg(base + 1);
                Smooth& s = smooth[id];
                if (!s.init) {
                    s.init = true;
                    s.current = target;
                }
                const double time = target > s.current ? up : down;
                const double dt = frame ? frame->frameTime : 0.016;
                const double k = time <= 0.0 ? 1.0 : 1.0 - std::exp(-dt / time);
                s.current += (target - s.current) * k;
                r.v[0] = s.current;
                return r;
            }
            if (f == "min") {
                double m = arg(0);
                for (size_t i = 1; i < a.size(); i++)
                    m = std::min(m, a[i]);
                r.v[0] = m;
                return r;
            }
            if (f == "max") {
                double m = arg(0);
                for (size_t i = 1; i < a.size(); i++)
                    m = std::max(m, a[i]);
                r.v[0] = m;
                return r;
            }
            if (f == "sin")
                r.v[0] = std::sin(arg(0));
            else if (f == "cos")
                r.v[0] = std::cos(arg(0));
            else if (f == "tan")
                r.v[0] = std::tan(arg(0));
            else if (f == "asin")
                r.v[0] = std::asin(arg(0));
            else if (f == "acos")
                r.v[0] = std::acos(arg(0));
            else if (f == "atan")
                r.v[0] = std::atan(arg(0));
            else if (f == "atan2")
                r.v[0] = std::atan2(arg(0), arg(1));
            else if (f == "sinh")
                r.v[0] = std::sinh(arg(0));
            else if (f == "cosh")
                r.v[0] = std::cosh(arg(0));
            else if (f == "tanh")
                r.v[0] = std::tanh(arg(0));
            else if (f == "sqrt")
                r.v[0] = std::sqrt(std::max(0.0, arg(0)));
            else if (f == "exp")
                r.v[0] = std::exp(arg(0));
            else if (f == "log")
                r.v[0] = std::log(arg(0));
            else if (f == "log10")
                r.v[0] = std::log10(arg(0));
            else if (f == "pow")
                r.v[0] = std::pow(arg(0), arg(1));
            else if (f == "abs")
                r.v[0] = std::fabs(arg(0));
            else if (f == "floor")
                r.v[0] = std::floor(arg(0));
            else if (f == "ceil")
                r.v[0] = std::ceil(arg(0));
            else if (f == "round")
                r.v[0] = std::floor(arg(0) + 0.5);
            else if (f == "trunc")
                r.v[0] = std::trunc(arg(0));
            else if (f == "frac")
                r.v[0] = Fract(arg(0));
            else if (f == "signum")
                r.v[0] = arg(0) > 0 ? 1.0 : (arg(0) < 0 ? -1.0 : 0.0);
            else if (f == "fmod")
                r.v[0] = arg(1) == 0.0 ? 0.0 : arg(0) - arg(1) * std::floor(arg(0) / arg(1));
            else if (f == "clamp")
                r.v[0] = std::min(std::max(arg(0), arg(1)), arg(2));
            else if (f == "lerp")
                r.v[0] = arg(0) + (arg(1) - arg(0)) * arg(2);
            else if (f == "toRad")
                r.v[0] = arg(0) * 3.14159265358979323846 / 180.0;
            else if (f == "toDeg")
                r.v[0] = arg(0) * 180.0 / 3.14159265358979323846;
            else if (f == "random")
                r.v[0] = static_cast<double>(std::rand()) / RAND_MAX;
            else if (f == "equals")
                r.v[0] = std::fabs(arg(0) - arg(1)) <= arg(2);
            else if (f == "between")
                r.v[0] = arg(0) >= arg(1) && arg(0) <= arg(2);
            else if (f == "float" || f == "int")
                r.v[0] = f == "int" ? std::trunc(arg(0)) : arg(0);
            return r;
        }
        }
        return r;
    }

    void CustomUniforms::Evaluate(const FrameState& state, const UniformTable& table) {
        impl->frame = &state;
        impl->table = &table;
        impl->stamp++;
        impl->depth = 0;
        for (Impl::Compiled& c : impl->items) {
            if (c.stamp == impl->stamp)
                continue;
            c.stamp = impl->stamp;
            impl->depth = 1;
            impl->Run(c);
        }
    }

    bool CustomUniforms::Get(const std::string& name, float* out, int& components) const {
        const auto it = impl->byName.find(name);
        if (it == impl->byName.end())
            return false;
        const Impl::Compiled& c = impl->items[it->second];
        const std::string& t = c.def.type;
        int n = 1;
        if (t == "vec2")
            n = 2;
        else if (t == "vec3")
            n = 3;
        else if (t == "vec4")
            n = 4;
        components = n;
        for (int i = 0; i < n; i++)
            out[i] = static_cast<float>(c.value.v[i]);
        if (t == "int")
            out[0] = std::trunc(out[0]);
        if (t == "bool")
            out[0] = out[0] != 0.0f ? 1.0f : 0.0f;
        return true;
    }

}
