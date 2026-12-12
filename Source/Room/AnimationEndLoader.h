#pragma once

// Included only from .cpp files of libraries linking Schuimm::Room: the JSON of playback channels,
// completion behaviour and object animations, shared by actor, room and item resources.

#include "Resource/Json/JsonDecoder.h"
#include "Room/AnimationEnd.h"
#include "Room/RoomResource.h"

#include <string>
#include <vector>

namespace schuimm::room {

// "channels": ["expression", "gesture"]: the declared channels besides base (checkChannelNames).
[[nodiscard]] Status readChannels(const json::Decoder& decoder, const json::Json& value, const std::string& path,
                                  std::vector<std::string>& out);
// "on_finish": "hold" or "release".
[[nodiscard]] Status readAnimationEnd(const json::Decoder& decoder, const json::Json& value, const std::string& path,
                                      AnimationEnd& out);
// The animations of a room object, scenery layer or item, beside its other fields:
// animation_resources {name: path}, animations {name: {resource, clip, on_finish}} and
// default_animation (all three required together), and the optional channels. Clip names are
// checked when the clips are resolved (resolveObjectAnimations), against the animation resources.
[[nodiscard]] Status readObjectAnimation(const json::Decoder& decoder, const json::Json& value, const std::string& path,
                                         ObjectAnimationConfig& out);

} // namespace schuimm::room
