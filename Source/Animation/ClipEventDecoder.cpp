#include "Animation/ClipEventDecoder.h"

#include "Core/Common/StringBuilder.h"

#include <algorithm>

namespace schuimm::animation {

using json::element;
using json::member;

Status readClipEvents(const json::Decoder& decoder, const json::Json& value, const std::string& path,
                      std::uint32_t length, bool loop, std::vector<ClipEvent>& events)
{
    SCHUIMM_JSON_TRY(decoder.readArray(value, path));
    if (value.size() > maxClipEvents) {
        return decoder.fail(path, concat("a clip has at most ", maxClipEvents, " events, found ", value.size()));
    }
    events.clear();
    events.reserve(value.size());
    for (std::size_t i = 0; i < value.size(); ++i) {
        const std::string eventPath = element(path, i);
        const json::Json& entry = value[i];
        SCHUIMM_JSON_TRY(decoder.readJsonObject(entry, eventPath));
        SCHUIMM_JSON_TRY(decoder.onlyKnown(entry, eventPath, {"frame", "event"}));
        const json::Json* field = nullptr;
        SCHUIMM_JSON_TRY(decoder.required(entry, eventPath, "frame", field));
        const std::string framePath = member(eventPath, "frame");
        int frame = 0;
        SCHUIMM_JSON_TRY(decoder.readInteger(*field, framePath, 0, static_cast<int>(length), frame));
        if (loop && static_cast<std::uint32_t>(frame) == length) {
            return decoder.fail(framePath, concat("frame ", frame, " is the end of a looping clip, the same moment as "
                                                                   "frame 0: mark frame 0 instead"));
        }
        SCHUIMM_JSON_TRY(decoder.required(entry, eventPath, "event", field));
        const std::string namePath = member(eventPath, "event");
        std::string name;
        SCHUIMM_JSON_TRY(decoder.readString(*field, namePath, name));
        if (!json::isValidIdentifier(name)) {
            return decoder.fail(namePath, concat("invalid event name '", name,
                                                 "' (letters, digits and '_' only, not starting with a digit)"));
        }
        if (name.size() > maxClipEventNameBytes) {
            return decoder.fail(namePath, concat("an event name has at most ", maxClipEventNameBytes, " characters"));
        }
        events.push_back({static_cast<std::uint32_t>(frame), std::move(name)});
    }
    std::ranges::stable_sort(events, {}, &ClipEvent::frame);
    return {};
}

} // namespace schuimm::animation
