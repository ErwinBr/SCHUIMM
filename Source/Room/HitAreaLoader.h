#pragma once

// Shared by the room and actor JSON decoders. Not part of the public resource interface.

#include "Resource/Json/JsonDecoder.h"
#include "Room/HitArea.h"

namespace schuimm::room {

[[nodiscard]] Status readSimplePolygon(const json::Decoder& decoder, const json::Json& value,
                                       std::string_view path, std::vector<Vec2>& points);
[[nodiscard]] Status readHitArea(const json::Decoder& decoder, const json::Json& value,
                                 std::string_view path, std::optional<HitArea>& area);

} // namespace schuimm::room
