#include "Room/InteractionPointLoader.h"

#include "Core/Common/StringBuilder.h"

namespace schuimm::room {

Status readInteractionPoint(const json::Decoder& decoder, const json::Json& value, std::string_view path,
                            InteractionPoint& point)
{
    using json::member;
    SCHUIMM_JSON_TRY(decoder.readJsonObject(value, path));
    SCHUIMM_JSON_TRY(decoder.onlyKnown(value, path, {"offset", "direction"}));
    if (const auto* offset = decoder.optional(value, "offset")) {
        Vec2 stored;
        SCHUIMM_JSON_TRY(decoder.readPoint(*offset, member(path, "offset"), stored));
        point.offset = stored;
    }
    if (const auto* direction = decoder.optional(value, "direction")) {
        const auto directionPath = member(path, "direction");
        std::string name;
        SCHUIMM_JSON_TRY(decoder.readString(*direction, directionPath, name));
        point.direction = parseFacing(name);
        if (!point.direction) return decoder.fail(directionPath, concat("unknown facing '", name, "'"));
    }
    return {};
}

} // namespace schuimm::room
