#include "Animation/SpriteSheet.h"

#include <algorithm>

namespace schuimm::animation {

const NamedSprite* SpriteSheet::find(std::string_view name) const noexcept
{
    const auto found = std::lower_bound(sprites.begin(), sprites.end(), name,
                                        [](const NamedSprite& sprite, std::string_view n) { return sprite.name < n; });
    if (found == sprites.end() || found->name != name) return nullptr;
    return &*found;
}

std::optional<std::size_t> SpriteSheet::findPage(std::string_view name) const noexcept
{
    const auto found = std::lower_bound(pages.begin(), pages.end(), name,
                                        [](const SpriteSheetPage& page, std::string_view n) { return page.name < n; });
    if (found == pages.end() || found->name != name) return std::nullopt;
    return static_cast<std::size_t>(found - pages.begin());
}

} // namespace schuimm::animation
