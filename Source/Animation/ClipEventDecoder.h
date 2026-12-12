#pragma once

// Internal to Schuimm::Animation (included only from its .cpp files, like JsonDecoder.h): reads a
// clip's "events" (ClipEvent.h) the same way in every animation format.

#include "Animation/ClipEvent.h"
#include "Core/Common/Error.h"
#include "Resource/Json/JsonDecoder.h"

#include <cstdint>
#include <string>
#include <vector>

namespace schuimm::animation {

// The "events" array at `path` of a clip of `length` timeline frames: each { "frame", "event" }
// with a frame from 0 to length - 1 (looping) or to length (not looping) and an identifier name.
// Sorted by frame; events on the same frame keep their order in the file.
[[nodiscard]] Status readClipEvents(const json::Decoder& decoder, const json::Json& value, const std::string& path,
                                    std::uint32_t length, bool loop, std::vector<ClipEvent>& events);

} // namespace schuimm::animation
