#include "Room/AlphaMask.h"

namespace schuimm::room {

AlphaMask::AlphaMask(const Image& image)
    : size_(image.size())
    , bits_((static_cast<std::size_t>(image.width()) * static_cast<std::size_t>(image.height()) + 63) / 64)
{
    std::size_t index = 0;
    for (int y = 0; y < image.height(); ++y) {
        const auto row = image.row(y);
        for (std::size_t alpha = 3; alpha < row.size(); alpha += 4, ++index) {
            if (row[alpha] != 0) bits_[index / 64] |= std::uint64_t{1} << (index % 64);
        }
    }
}

bool AlphaMask::covers(int x, int y) const noexcept
{
    if (x < 0 || y < 0 || x >= size_.width || y >= size_.height) return false;
    const auto index = static_cast<std::size_t>(y) * static_cast<std::size_t>(size_.width) +
                       static_cast<std::size_t>(x);
    return (bits_[index / 64] & (std::uint64_t{1} << (index % 64))) != 0;
}

} // namespace schuimm::room
