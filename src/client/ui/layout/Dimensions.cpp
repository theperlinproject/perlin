#include "client/ui/layout/Dimensions.hpp"
#include "client/ui/UiLayout.hpp"
#include "client/ui/BackdropPolicy.hpp"
#include "client/ui/LabelText.hpp"
#include "client/ui/TenFont.hpp"
#include "client/ui/UiExpr.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <bit>
#include <initializer_list>
#include <optional>
#include <unordered_map>

namespace perlin::ui::layout {
    bool Known(float v) {
        return !std::isnan(v);
    }

    Dim ParseDimUncached(const json::Value& v) {
        Dim dim;
        if (v.IsNumber()) {
            dim.push_back({Term::Px, v.number, 1});
            return dim;
        }
        if (!v.IsString())
            return dim;
        const std::string& s = v.string;
        size_t i = 0;
        int sign = 1;
        const auto skip = [&] {
            while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i])))
                i++;
        };
        while (true) {
            skip();
            if (i >= s.size())
                break;
            if (s[i] == '-' && dim.empty()) {
                sign = -1;
                i++;
                skip();
            } else if (s[i] == '+' && dim.empty()) {
                i++;
                skip();
            }
            Term t;
            t.sign = sign;
            if (s.compare(i, 7, "default") == 0) {
                t.kind = Term::Default;
                i += 7;
            } else if (s.compare(i, 4, "fill") == 0) {
                t.kind = Term::Fill;
                i += 4;
            } else {
                size_t j = i;
                while (j < s.size() && (std::isdigit(static_cast<unsigned char>(s[j])) || s[j] == '.'))
                    j++;
                if (j == i)
                    break;
                t.value = std::atof(s.substr(i, j - i).c_str());
                i = j;
                if (i < s.size() && s[i] == '%') {
                    i++;
                    t.kind = Term::Pct;
                    if (s.compare(i, 2, "cm") == 0) {
                        t.kind = Term::PctChildrenMax;
                        i += 2;
                    } else if (s.compare(i, 2, "sm") == 0) {
                        t.kind = Term::PctSibling;
                        i += 2;
                    } else if (i < s.size() && s[i] == 'c') {
                        t.kind = Term::PctChildren;
                        i++;
                    } else if (i < s.size() && s[i] == 'x') {
                        t.kind = Term::PctX;
                        i++;
                    } else if (i < s.size() && s[i] == 'y') {
                        t.kind = Term::PctY;
                        i++;
                    }
                } else if (s.compare(i, 2, "px") == 0) {
                    i += 2;
                }
            }
            dim.push_back(t);
            skip();
            if (i < s.size() && (s[i] == '+' || s[i] == '-')) {
                sign = s[i] == '-' ? -1 : 1;
                i++;
            } else {
                sign = 1;
            }
        }
        return dim;
    }

    Dim ParseDim(const json::Value& v) {
        if (!v.IsString() || v.string.size() > 256)
            return ParseDimUncached(v);
        // Only immutable parsed syntax is shared across screens. The evaluated
        // parent/child sizes remain per node, per frame. Bound memory usage.
        thread_local std::unordered_map<std::string, Dim> parsed;
        if (const auto it = parsed.find(v.string); it != parsed.end())
            return it->second;
        Dim dim = ParseDimUncached(v);
        if (parsed.size() >= 4096)
            parsed.clear();
        parsed.emplace(v.string, dim);
        return dim;
    }

    bool EvalDim(const Dim& dim, const DimContext& c, float& out) {
        double total = 0;
        for (const Term& t : dim) {
            double v = 0;
            switch (t.kind) {
            case Term::Px:
                v = t.value;
                break;
            case Term::Pct:
                if (!Known(c.parent))
                    return false;
                v = t.value / 100.0 * c.parent;
                break;
            case Term::PctChildren:
                if (!Known(c.children))
                    return false;
                v = t.value / 100.0 * c.children;
                break;
            case Term::PctChildrenMax:
                if (!Known(c.childrenMax))
                    return false;
                v = t.value / 100.0 * c.childrenMax;
                break;
            case Term::PctSibling:
                if (!Known(c.sibling))
                    return false;
                v = t.value / 100.0 * c.sibling;
                break;
            case Term::PctX:
                if (!Known(c.parentX))
                    return false;
                v = t.value / 100.0 * c.parentX;
                break;
            case Term::PctY:
                if (!Known(c.parentY))
                    return false;
                v = t.value / 100.0 * c.parentY;
                break;
            case Term::Fill:
                if (Known(c.fill))
                    v = c.fill;
                else if (Known(c.parent))
                    v = c.parent;
                else
                    return false;
                break;
            case Term::Default:
                if (Known(c.intrinsic))
                    v = c.intrinsic;
                else if (Known(c.defaultValue))
                    v = c.defaultValue;
                else
                    return false;
                break;
            }
            total += t.sign * v;
        }
        out = static_cast<float>(total);
        return true;
    }

    bool UsesKind(const Dim& dim, Term::Kind kind) {
        return std::ranges::any_of(dim, [&](const Term& t) {
            return t.kind == kind;
        });
    }
    bool UsesParent(const Dim& dim) {
        return std::ranges::any_of(dim, [](const Term& t) {
            return t.kind == Term::Pct || t.kind == Term::Fill;
        });
    }

}
