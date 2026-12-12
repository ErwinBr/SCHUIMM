#include "Room/SpeechStyleLoader.h"

#include "Core/Common/StringBuilder.h"
#include "Core/Text/ColorCode.h"
#include "Room/TextAppearance.h"

namespace schuimm::room {

Status readColorCode(const json::Decoder& decoder, const json::Json& value, std::string_view path, std::uint32_t& out)
{
    std::string code;
    SCHUIMM_JSON_TRY(decoder.readString(value, path, code));
    const auto parsed = parseColorCode(code);
    if (!parsed) return decoder.fail(path, concat("'", code, "' is not a colour: write \"#RRGGBB\" or \"#RRGGBBAA\""));
    out = *parsed;
    return {};
}

Status readSpeechStyle(const json::Decoder& decoder, const json::Json& value, std::string_view path, bool actor,
                       SpeechStyle& style)
{
    using json::member;
    SCHUIMM_JSON_TRY(decoder.readJsonObject(value, path));
    if (actor) {
        SCHUIMM_JSON_TRY(decoder.onlyKnown(value, path, {"font", "color", "outline_color", "outline_width", "offset", "animation", "channel"}));
    } else {
        SCHUIMM_JSON_TRY(decoder.onlyKnown(value, path, {"font", "color", "outline_color", "outline_width", "offset"}));
    }
    if (const auto* font = decoder.optional(value, "font")) {
        SCHUIMM_JSON_TRY(decoder.readIdentifier(*font, member(path, "font"), style.font.emplace()));
    }
    if (const auto* color = decoder.optional(value, "color")) {
        SCHUIMM_JSON_TRY(readColorCode(decoder, *color, member(path, "color"), style.color.emplace()));
    }
    if (const auto* color = decoder.optional(value, "outline_color")) {
        SCHUIMM_JSON_TRY(readColorCode(decoder, *color, member(path, "outline_color"), style.outlineColor.emplace()));
    }
    if (const auto* width = decoder.optional(value, "outline_width")) {
        SCHUIMM_JSON_TRY(decoder.readInteger(*width, member(path, "outline_width"), 0, maxTextOutlineWidth, style.outlineWidth.emplace()));
    }
    if (const auto* offset = decoder.optional(value, "offset")) {
        SCHUIMM_JSON_TRY(decoder.readPoint(*offset, member(path, "offset"), style.offset.emplace()));
    }
    if (const auto* animation = decoder.optional(value, "animation")) {
        SCHUIMM_JSON_TRY(decoder.readIdentifier(*animation, member(path, "animation"), style.animation.emplace()));
    }
    if (const auto* channel = decoder.optional(value, "channel")) {
        if (!style.animation) return decoder.fail(member(path, "channel"), "a speech channel needs a speech animation");
        SCHUIMM_JSON_TRY(decoder.readIdentifier(*channel, member(path, "channel"), style.channel.emplace()));
    }
    return {};
}

} // namespace schuimm::room
