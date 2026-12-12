#pragma once

// How an entity speaks (`"speech": {...}` in an actor, room object, interface object or item
// resource). Every field is optional: what is left out comes from the game's speech settings
// (GameResource::speech) and, for the position, from the entity's artwork (Speech.md).

#include "Core/Common/Error.h"
#include "Core/Common/Geometry.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace schuimm::room {

struct SpeechStyle {
    std::optional<std::string> font;           // A font id of the game.
    std::optional<std::uint32_t> color;        // 0xRRGGBBAA.
    std::optional<std::uint32_t> outlineColor;
    std::optional<int> outlineWidth;
    std::optional<Vec2> offset;                // From the entity's origin (actors: scaled by their effective scale).
    std::optional<std::string> animation;      // Actors only: played while the actor speaks.
    std::optional<std::string> channel;        // Actors only, with animation: the channel it plays on (base by default).

    friend bool operator==(const SpeechStyle&, const SpeechStyle&) = default;
};

} // namespace schuimm::room
