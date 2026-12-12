#pragma once
#include "client/ui/UiLayout.hpp"
#include <limits>

namespace perlin::ui::layout {
    constexpr float kUnknown = std::numeric_limits<float>::quiet_NaN();
    struct Term {
        enum Kind : uint8_t { Px, Pct, PctChildren, PctChildrenMax, PctSibling, PctX, PctY, Fill, Default };
        Kind kind = Px;
        double value = 0;
        int sign = 1;
    };
    // Nearly every authored dimension has one or two terms. Keep those inline;
    // longer expressions still retain their complete sequence of terms.
    class Dim {
    public:
        Dim() = default;
        Dim(std::initializer_list<Term> terms) {
            for (const Term& t : terms)
                push_back(t);
        }
        void push_back(Term t) {
            if (count < local.size())
                local[count] = t;
            else {
                if (count == local.size())
                    overflow.assign(local.begin(), local.end());
                overflow.push_back(t);
            }
            ++count;
        }
        bool empty() const {
            return count == 0;
        }
        const Term* begin() const {
            return count <= local.size() ? local.data() : overflow.data();
        }
        const Term* end() const {
            return begin() + count;
        }

    private:
        std::array<Term, 4> local{};
        std::vector<Term> overflow;
        size_t count = 0;
    };

    struct DimContext {
        float parent = kUnknown;
        float parentX = kUnknown;
        float parentY = kUnknown;
        float children = kUnknown;
        float childrenMax = kUnknown;
        float sibling = kUnknown;
        float fill = kUnknown;
        float intrinsic = kUnknown;
        float defaultValue = kUnknown;
    };

    bool Known(float v);
    Dim ParseDim(const json::Value& v);
    bool EvalDim(const Dim& dim, const DimContext& context, float& out);
    bool UsesKind(const Dim& dim, Term::Kind kind);
    bool UsesParent(const Dim& dim);

}
