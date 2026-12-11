#pragma once

// Internal to Schuimm::Room (included only from its .cpp files): the JSON of playback channels
// and completion behaviour, shared by actor and room resources.

#include "Resource/Json/JsonDecoder.h"
#include "Room/AnimationEnd.h"

#include <string>
#include <vector>

namespace schuimm::room {

// "channels": ["expression", "gesture"]: the declared channels besides base (checkChannelNames).
[[nodiscard]] Status readChannels(const json::Decoder& decoder, const json::Json& value, const std::string& path,
                                  std::vector<std::string>& out);
// "on_finish": "hold" or "release".
[[nodiscard]] Status readAnimationEnd(const json::Decoder& decoder, const json::Json& value, const std::string& path,
                                      AnimationEnd& out);

} // namespace schuimm::room
