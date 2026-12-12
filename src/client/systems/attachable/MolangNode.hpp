#pragma once
#include "client/systems/attachable/Molang.hpp"

namespace perlin::molang {
    struct Expr::Node {
        enum Kind {
            Num,
            Str,
            Var,
            Call,
            Index,
            Unary,
            Binary,
            Ternary,
            Coalesce,
            Assign,
            Block,
            Return
        } kind = Num;
        double number = 0;
        std::string text;
        char op = 0;
        std::vector<std::shared_ptr<Node>> kids;
        enum VarKind : int8_t {
            VUnset = -1,
            VVariable,
            VTemp,
            VQuery,
            VContext,
            VThis,
            VPi,
            VTrue,
            VFalse,
            VOther
        };
        mutable int8_t varKind = VUnset;
        int8_t particleSlot = -1;
        mutable int8_t cacheable = -1;
        bool isMath = false;
        enum MathOp : uint8_t {
            Unknown,
            M_sin,
            M_cos,
            M_asin,
            M_acos,
            M_atan,
            M_atan2,
            M_abs,
            M_sqrt,
            M_exp,
            M_ln,
            M_pow,
            M_floor,
            M_ceil,
            M_round,
            M_trunc,
            M_min,
            M_max,
            M_mod,
            M_clamp,
            M_lerp,
            M_lerprotate,
            M_min_angle,
            M_pi,
            M_random,
            M_random_integer,
            M_die_roll,
            M_die_roll_integer,
            M_sign,
            M_copy_sign,
            M_inverse_lerp,
            M_sinh,
            M_cosh,
            M_tanh,
            M_hermite_blend,
            M_ease
        } mathOp = Unknown;
        mutable std::string key;
        QueryCode query = QueryCode::Unknown;
    };
}
