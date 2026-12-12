#pragma once

#include <array>
#include <cstring>

namespace perlin::gpu {
    template <class Matrix> class ViewProjectionCache {
    public:
        const Matrix& Get(const Matrix& projection, const Matrix& view) {
            static_assert(sizeof(Matrix) == sizeof(projection_));
            const auto* p = &projection;
            const auto* v = &view;
            if (!valid_ || std::memcmp(projection_.data(), p, sizeof(projection_)) != 0 ||
                std::memcmp(view_.data(), v, sizeof(view_)) != 0) {
                std::memcpy(projection_.data(), p, sizeof(projection_));
                std::memcpy(view_.data(), v, sizeof(view_));
                product_ = projection * view;
                valid_ = true;
            }
            return product_;
        }

    private:
        std::array<float, 16> projection_{}, view_{};
        Matrix product_{};
        bool valid_ = false;
    };
}
