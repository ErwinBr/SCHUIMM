#pragma once

#include "Resource/Json/JsonDecoder.h"
#include "Room/SpeechStyle.h"

namespace schuimm::room {

// Reads a `speech` object: font, color, outline_color, outline_width, offset and (when
// `actor`) animation. The animation is checked against the actor's animations by the caller.
[[nodiscard]] Status readSpeechStyle(const json::Decoder& decoder, const json::Json& value, std::string_view path,
                                     bool actor, SpeechStyle& style);
// A colour code ("#RRGGBB" or "#RRGGBBAA").
[[nodiscard]] Status readColorCode(const json::Decoder& decoder, const json::Json& value, std::string_view path,
                                   std::uint32_t& out);

} // namespace schuimm::room
