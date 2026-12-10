#include "Animation/NodeValueDecoder.h"

#include "Core/Common/StringBuilder.h"
#include "Core/Text/ColorCode.h"

#include <cmath>

namespace schuimm::animation {

using json::element;
using json::Json;

namespace {

Status readLimited(const json::Decoder& decoder, const Json& value, const std::string& path, double limit, float& out)
{
    double number = 0.0;
    SCHUIMM_JSON_TRY(decoder.readNumber(value, path, number));
    if (std::fabs(number) > limit) {
        return decoder.fail(path, concat("must be from ", -limit, " to ", limit, ", found ", number));
    }
    out = static_cast<float>(number);
    return {};
}

} // namespace

Status readNodeValue(const json::Decoder& decoder, NodeProperty property, const Json& value, const std::string& path,
                     KeyValue& out)
{
    switch (property) {
    case NodeProperty::Sprite: return decoder.fail(path, "a sprite is not a plain value");
    case NodeProperty::Position: return decoder.readPoint(value, path, out.vector);
    case NodeProperty::Rotation: return readLimited(decoder, value, path, maxNodeRotation, out.scalar);
    case NodeProperty::Scale: {
        if (!value.is_array() || value.size() != 2) {
            return decoder.fail(path, concat("expected a scale [x, y], found ", json::describeValue(value)));
        }
        SCHUIMM_JSON_TRY(readLimited(decoder, value[0], element(path, 0), maxNodeScale, out.vector.x));
        SCHUIMM_JSON_TRY(readLimited(decoder, value[1], element(path, 1), maxNodeScale, out.vector.y));
        return {};
    }
    case NodeProperty::Opacity: {
        double number = 0.0;
        SCHUIMM_JSON_TRY(decoder.readNumber(value, path, number));
        if (number < 0.0 || number > 1.0) return decoder.fail(path, concat("must be from 0 to 1, found ", number));
        out.scalar = static_cast<float>(number);
        return {};
    }
    case NodeProperty::Tint: {
        std::string code;
        SCHUIMM_JSON_TRY(decoder.readString(value, path, code));
        const auto parsed = parseColorCode(code);
        if (!parsed || code.size() != 7) {
            return decoder.fail(path, concat("'", code, "' is not an opaque colour: write \"#RRGGBB\" (opacity is its "
                                             "own property)"));
        }
        out.tint = tintColor(*parsed);
        return {};
    }
    case NodeProperty::Visible:
    case NodeProperty::FlipX:
    case NodeProperty::FlipY: {
        bool flag = false;
        SCHUIMM_JSON_TRY(decoder.readBool(value, path, flag));
        out.integer = flag ? 1 : 0;
        return {};
    }
    case NodeProperty::DrawOrder: return decoder.readInteger(value, path, -maxDrawOrder, maxDrawOrder, out.integer);
    }
    return decoder.fail(path, "unknown property");
}

void applyNodeValue(NodeProperty property, const KeyValue& value, NodeValues& values) noexcept
{
    switch (property) {
    case NodeProperty::Sprite: break;
    case NodeProperty::Position: values.position = value.vector; break;
    case NodeProperty::Rotation: values.rotation = value.scalar; break;
    case NodeProperty::Scale: values.scale = value.vector; break;
    case NodeProperty::Opacity: values.opacity = value.scalar; break;
    case NodeProperty::Tint: values.tint = value.tint; break;
    case NodeProperty::Visible: values.visible = value.integer != 0; break;
    case NodeProperty::FlipX: values.flipX = value.integer != 0; break;
    case NodeProperty::FlipY: values.flipY = value.integer != 0; break;
    case NodeProperty::DrawOrder: values.drawOrder = value.integer; break;
    }
}

} // namespace schuimm::animation
