#pragma once

// Shared by the room, actor and item JSON decoders. Not part of the public resource interface.

#include "Resource/Json/JsonDecoder.h"

namespace schuimm::room {

// A manual scale (Rooms.md, "Projection and appearance"): a number for both axes, or [x, y],
// each from minManualScale to maxManualScale.
[[nodiscard]] Status readManualScale(const json::Decoder& decoder, const json::Json& value, std::string_view path, Vec2& out);

} // namespace schuimm::room
