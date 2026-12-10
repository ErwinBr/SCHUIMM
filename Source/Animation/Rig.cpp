#include "Animation/Rig.h"

#include <array>

namespace schuimm::animation {

namespace {

constexpr std::array<const char*, nodePropertyCount> propertyNames = {
    "sprite", "position", "rotation", "scale", "opacity", "tint", "visible", "flip_x", "flip_y", "draw_order",
};

} // namespace

const char* nodePropertyName(NodeProperty property) noexcept
{
    const auto index = static_cast<std::size_t>(property);
    return index < propertyNames.size() ? propertyNames[index] : "unknown";
}

std::optional<NodeProperty> parseNodeProperty(std::string_view name) noexcept
{
    for (std::size_t i = 0; i < propertyNames.size(); ++i) {
        if (name == propertyNames[i]) return static_cast<NodeProperty>(i);
    }
    return std::nullopt;
}

TintColor tintColor(std::uint32_t rgba) noexcept
{
    return {static_cast<float>((rgba >> 24) & 0xFFu) / 255.0f, static_cast<float>((rgba >> 16) & 0xFFu) / 255.0f,
            static_cast<float>((rgba >> 8) & 0xFFu) / 255.0f};
}

std::optional<std::size_t> Rig::findNode(std::string_view name) const noexcept
{
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        if (nodes[i].name == name) return i;
    }
    return std::nullopt;
}

} // namespace schuimm::animation
