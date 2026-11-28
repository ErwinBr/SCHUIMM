#pragma once

#include "Resource/Json/JsonDecoder.h"
#include "Room/InteractionPoint.h"

namespace schuimm::room {

[[nodiscard]] Status readInteractionPoint(const json::Decoder& decoder, const json::Json& value, std::string_view path,
                                          InteractionPoint& point);

} // namespace schuimm::room
