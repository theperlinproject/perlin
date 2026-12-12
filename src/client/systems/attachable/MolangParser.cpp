#include <string_view>
#include "client/systems/attachable/MolangNode.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace perlin::molang {
    using namespace std::string_view_literals;
    namespace {
        using Node = Expr::Node;
        using NodePtr = std::shared_ptr<Node>;

        struct Token {
            enum Type { End, Number, String, Ident, Op } type = End;
            std::string text;
            double number = 0;
        };

        class Lexer {
        public:
            explicit Lexer(const std::string& s) : src(s) {
                Advance();
            }
            const Token& Peek() const {
                return tok;
            }
            Token Take() {
                Token t = tok;
                Advance();
                return t;
            }
            bool Is(const char* op) const {
                return tok.type == Token::Op && tok.text == op;
            }
            bool Accept(const char* op) {
                if (!Is(op))
                    return false;
                Advance();
                return true;
            }

        private:
            void Advance() {
                while (pos < src.size() && std::isspace(static_cast<unsigned char>(src[pos])))
                    pos++;
                tok = {};
                if (pos >= src.size())
                    return;
                const char c = src[pos];
                if (std::isdigit(static_cast<unsigned char>(c)) ||
                    (c == '.' && pos + 1 < src.size() &&
                     std::isdigit(static_cast<unsigned char>(src[pos + 1])))) {
                    char* end = nullptr;
                    tok.number = std::strtod(src.c_str() + pos, &end);
                    pos = static_cast<size_t>(end - src.c_str());
                    if (pos < src.size() && (src[pos] == 'f' || src[pos] == 'F'))
                        pos++;
                    tok.type = Token::Number;
                    return;
                }
                if (c == '\'') {
                    size_t e = src.find('\'', pos + 1);
                    if (e == std::string::npos)
                        e = src.size();
                    tok.type = Token::String;
                    tok.text = src.substr(pos + 1, e - pos - 1);
                    pos = std::min(src.size(), e + 1);
                    return;
                }
                if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
                    size_t e = pos;
                    while (e < src.size() && (std::isalnum(static_cast<unsigned char>(src[e])) ||
                                              src[e] == '_' || src[e] == '.'))
                        e++;
                    tok.type = Token::Ident;
                    tok.text = src.substr(pos, e - pos);
                    for (char& ch : tok.text)
                        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                    pos = e;
                    return;
                }
                static const char* two[] = {"<=", ">=", "==", "!=", "&&", "||", "??"};
                for (const char* t : two)
                    if (src.compare(pos, 2, t) == 0) {
                        tok.type = Token::Op;
                        tok.text = t;
                        pos += 2;
                        return;
                    }
                tok.type = Token::Op;
                tok.text = std::string(1, c);
                pos++;
            }

            const std::string& src;
            size_t pos = 0;
            Token tok;
        };

        NodePtr Make(Node::Kind k) {
            auto n = std::make_shared<Node>();
            n->kind = k;
            return n;
        }

        std::string Normalise(std::string id) {
            struct Alias {
                const char* shortForm;
                const char* longForm;
            };
            static const Alias kAliases[] = {
                {"q.", "query."}, {"v.", "variable."}, {"c.", "context."}, {"t.", "temp."}};
            for (const Alias& a : kAliases)
                if (id.starts_with(a.shortForm))
                    return std::string(a.longForm) + id.substr(std::strlen(a.shortForm));
            return id;
        }

        class Parser {
        public:
            explicit Parser(const std::string& text) : lex(text) {}
            bool failed = false;

            NodePtr Program() {
                auto block = Make(Node::Block);
                while (lex.Peek().type != Token::End) {
                    if (lex.Accept(";"))
                        continue;
                    block->kids.push_back(Statement());
                    if (failed)
                        break;
                    if (!lex.Accept(";") && lex.Peek().type != Token::End) {
                        failed = true;
                        break;
                    }
                }
                return block;
            }

        private:
            NodePtr Statement() {
                if (lex.Peek().type == Token::Ident && lex.Peek().text == "return") {
                    lex.Take();
                    auto r = Make(Node::Return);
                    r->kids.push_back(Expression());
                    return r;
                }
                NodePtr left = Expression();
                if (lex.Is("=")) {
                    lex.Take();
                    if (left->kind != Node::Var) {
                        failed = true;
                        return left;
                    }
                    auto a = Make(Node::Assign);
                    a->text = left->text;
                    a->kids.push_back(Expression());
                    return a;
                }
                return left;
            }

            NodePtr Expression() {
                return Ternary();
            }

            NodePtr Ternary() {
                NodePtr cond = Coalesce();
                if (lex.Accept("?")) {
                    auto t = Make(Node::Ternary);
                    t->kids.push_back(cond);
                    t->kids.push_back(Ternary());
                    if (lex.Accept(":"))
                        t->kids.push_back(Ternary());
                    else
                        t->kids.push_back(Constant(0));
                    return t;
                }
                return cond;
            }

            NodePtr Coalesce() {
                NodePtr l = Or();
                while (lex.Accept("??")) {
                    auto n = Make(Node::Coalesce);
                    n->kids = {l, Or()};
                    l = n;
                }
                return l;
            }

            NodePtr Binary(NodePtr l, char op, NodePtr r) {
                auto n = Make(Node::Binary);
                n->op = op;
                n->kids = {std::move(l), std::move(r)};
                return n;
            }

            NodePtr Or() {
                NodePtr l = And();
                while (lex.Accept("||"))
                    l = Binary(l, '|', And());
                return l;
            }
            NodePtr And() {
                NodePtr l = Equality();
                while (lex.Accept("&&"))
                    l = Binary(l, '&', Equality());
                return l;
            }
            NodePtr Equality() {
                NodePtr l = Relational();
                while (true) {
                    if (lex.Accept("=="))
                        l = Binary(l, '=', Relational());
                    else if (lex.Accept("!="))
                        l = Binary(l, '!', Relational());
                    else
                        return l;
                }
            }
            NodePtr Relational() {
                NodePtr l = Additive();
                while (true) {
                    if (lex.Accept("<="))
                        l = Binary(l, 'l', Additive());
                    else if (lex.Accept(">="))
                        l = Binary(l, 'g', Additive());
                    else if (lex.Accept("<"))
                        l = Binary(l, '<', Additive());
                    else if (lex.Accept(">"))
                        l = Binary(l, '>', Additive());
                    else
                        return l;
                }
            }
            NodePtr Additive() {
                NodePtr l = Multiplicative();
                while (true) {
                    if (lex.Accept("+"))
                        l = Binary(l, '+', Multiplicative());
                    else if (lex.Accept("-"))
                        l = Binary(l, '-', Multiplicative());
                    else
                        return l;
                }
            }
            NodePtr Multiplicative() {
                NodePtr l = Unary();
                while (true) {
                    if (lex.Accept("*"))
                        l = Binary(l, '*', Unary());
                    else if (lex.Accept("/"))
                        l = Binary(l, '/', Unary());
                    else
                        return l;
                }
            }
            NodePtr Unary() {
                if (lex.Accept("-")) {
                    auto n = Make(Node::Unary);
                    n->op = '-';
                    n->kids.push_back(Unary());
                    return n;
                }
                if (lex.Accept("+"))
                    return Unary();
                if (lex.Accept("!")) {
                    auto n = Make(Node::Unary);
                    n->op = '!';
                    n->kids.push_back(Unary());
                    return n;
                }
                return Primary();
            }

            static NodePtr Constant(double v) {
                auto n = Make(Node::Num);
                n->number = v;
                return n;
            }

            NodePtr Primary() {
                Token t = lex.Take();
                switch (t.type) {
                case Token::Number:
                    return Constant(t.number);
                case Token::String: {
                    auto n = Make(Node::Str);
                    n->text = t.text;
                    return n;
                }
                case Token::Ident: {
                    const std::string id = Normalise(t.text);
                    if (lex.Accept("(")) {
                        auto call = Make(Node::Call);
                        call->text = id;
                        if (!lex.Accept(")")) {
                            do {
                                call->kids.push_back(Expression());
                            } while (lex.Accept(","));
                            if (!lex.Accept(")"))
                                failed = true;
                        }
                        return call;
                    }
                    if (lex.Is("[")) {
                        lex.Take();
                        auto idx = Make(Node::Index);
                        idx->text = id;
                        idx->kids.push_back(Expression());
                        if (!lex.Accept("]"))
                            failed = true;
                        return idx;
                    }
                    auto v = Make(Node::Var);
                    v->text = id;
                    return v;
                }
                case Token::Op:
                    if (t.text == "{") {
                        auto block = Make(Node::Block);
                        while (!failed && lex.Peek().type != Token::End && !lex.Is("}")) {
                            if (lex.Accept(";"))
                                continue;
                            block->kids.push_back(Statement());
                            lex.Accept(";");
                        }
                        if (!lex.Accept("}"))
                            failed = true;
                        return block;
                    }
                    if (t.text == "(") {
                        NodePtr e = Expression();
                        if (!lex.Accept(")"))
                            failed = true;
                        return e;
                    }
                    [[fallthrough]];
                default:
                    failed = true;
                    return Constant(0);
                }
            }

            Lexer lex;
        };

        void PrepareVariable(Node& n) {
            const std::string& id = n.text;
            if (id.starts_with("variable.")) {
                n.varKind = Node::VVariable;
                n.key = id.substr(9);
            } else if (id.starts_with("temp.")) {
                n.varKind = Node::VTemp;
                n.key = id.substr(5);
            } else if (id.starts_with("query.")) {
                n.varKind = Node::VQuery;
                n.key = id.substr(6);
                n.query = ResolveQuery(n.key);
            } else if (id.starts_with("context.")) {
                n.varKind = Node::VContext;
                n.key = id.substr(8);
            } else if (id == "this"sv)
                n.varKind = Node::VThis;
            else if (id == "math.pi"sv)
                n.varKind = Node::VPi;
            else if (id == "true"sv)
                n.varKind = Node::VTrue;
            else if (id == "false"sv)
                n.varKind = Node::VFalse;
            else
                n.varKind = Node::VOther;
            if (n.varKind == Node::VVariable)
                for (size_t i = 0; i < ParticleVariableNames.size(); ++i)
                    if (n.key == ParticleVariableNames[i])
                        n.particleSlot = static_cast<int8_t>(i);
        }

        void PrepareNode(Node& n) {
            if (n.kind == Node::Var)
                PrepareVariable(n);
            else if (n.kind == Node::Call) {
                n.isMath = n.text.starts_with("math.");
                if (n.isMath) {
                    n.key = n.text.substr(5);
                    if (n.key == "sin")
                        n.mathOp = Node::M_sin;
                    else if (n.key == "cos")
                        n.mathOp = Node::M_cos;
                    else if (n.key == "asin")
                        n.mathOp = Node::M_asin;
                    else if (n.key == "acos")
                        n.mathOp = Node::M_acos;
                    else if (n.key == "atan")
                        n.mathOp = Node::M_atan;
                    else if (n.key == "atan2")
                        n.mathOp = Node::M_atan2;
                    else if (n.key == "abs")
                        n.mathOp = Node::M_abs;
                    else if (n.key == "sqrt")
                        n.mathOp = Node::M_sqrt;
                    else if (n.key == "exp")
                        n.mathOp = Node::M_exp;
                    else if (n.key == "ln")
                        n.mathOp = Node::M_ln;
                    else if (n.key == "pow")
                        n.mathOp = Node::M_pow;
                    else if (n.key == "floor")
                        n.mathOp = Node::M_floor;
                    else if (n.key == "ceil")
                        n.mathOp = Node::M_ceil;
                    else if (n.key == "round")
                        n.mathOp = Node::M_round;
                    else if (n.key == "trunc")
                        n.mathOp = Node::M_trunc;
                    else if (n.key == "min")
                        n.mathOp = Node::M_min;
                    else if (n.key == "max")
                        n.mathOp = Node::M_max;
                    else if (n.key == "mod")
                        n.mathOp = Node::M_mod;
                    else if (n.key == "clamp")
                        n.mathOp = Node::M_clamp;
                    else if (n.key == "lerp")
                        n.mathOp = Node::M_lerp;
                    else if (n.key == "lerprotate")
                        n.mathOp = Node::M_lerprotate;
                    else if (n.key == "min_angle")
                        n.mathOp = Node::M_min_angle;
                    else if (n.key == "pi")
                        n.mathOp = Node::M_pi;
                    else if (n.key == "random")
                        n.mathOp = Node::M_random;
                    else if (n.key == "random_integer")
                        n.mathOp = Node::M_random_integer;
                    else if (n.key == "die_roll")
                        n.mathOp = Node::M_die_roll;
                    else if (n.key == "die_roll_integer")
                        n.mathOp = Node::M_die_roll_integer;
                    else if (n.key == "sign")
                        n.mathOp = Node::M_sign;
                    else if (n.key == "copy_sign")
                        n.mathOp = Node::M_copy_sign;
                    else if (n.key == "inverse_lerp")
                        n.mathOp = Node::M_inverse_lerp;
                    else if (n.key == "sinh")
                        n.mathOp = Node::M_sinh;
                    else if (n.key == "cosh")
                        n.mathOp = Node::M_cosh;
                    else if (n.key == "tanh")
                        n.mathOp = Node::M_tanh;
                    else if (n.key == "hermite_blend")
                        n.mathOp = Node::M_hermite_blend;
                    else if (n.key.starts_with("ease_"))
                        n.mathOp = Node::M_ease;
                } else if (n.text.starts_with("query.")) {
                    n.varKind = Node::VQuery;
                    n.key = n.text.substr(6);
                    n.query = ResolveQuery(n.key);
                }
            } else if (n.kind == Node::Assign) {
                if (n.text.starts_with("variable.")) {
                    n.varKind = Node::VVariable;
                    n.key = n.text.substr(9);
                } else if (n.text.starts_with("temp.")) {
                    n.varKind = Node::VTemp;
                    n.key = n.text.substr(5);
                }
            }
            for (const auto& kid : n.kids)
                PrepareNode(*kid);
        }

    }

    std::shared_ptr<Expr> Expr::Parse(const std::string& text) {
        auto e = std::make_shared<Expr>();
        Parser parser(text);
        e->root = parser.Program();
        if (parser.failed) {
            e->ok = false;
            e->root = std::make_shared<Node>();
        }
        PrepareNode(*e->root);
        return e;
    }

    std::shared_ptr<Expr> Expr::Constant(double v) {
        auto e = std::make_shared<Expr>();
        e->root = std::make_shared<Node>();
        e->root->number = v;
        return e;
    }
}
