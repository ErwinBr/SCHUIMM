#pragma once

#include "Core/Common/Geometry.h"
#include "Core/Image/Image.h"

#include <cstdint>
#include <vector>

namespace schuimm::room {

// One bit per decoded pixel, in row order. Any nonzero source alpha sets the bit.
class AlphaMask {
public:
    explicit AlphaMask(const Image& image);

    [[nodiscard]] Extent2D size() const noexcept { return size_; }
    [[nodiscard]] bool covers(int x, int y) const noexcept;

private:
    Extent2D size_;
    std::vector<std::uint64_t> bits_;
};

} // namespace schuimm::room
