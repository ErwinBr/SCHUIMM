#include "Room/AppearanceLoader.h"

#include "Room/EntityAppearance.h"

namespace schuimm::room {

Status readManualScale(const json::Decoder& decoder, const json::Json& value, std::string_view path, Vec2& out)
{
    if (value.is_number()) {
        float scale = 1.0f;
        if (auto status = decoder.readFloatInRange(value, path, minManualScale, maxManualScale, scale); !status) return status;
        out = {scale, scale};
        return {};
    }
    if (!value.is_array() || value.size() != 2) {
        return decoder.fail(path, "a scale is a number, or [x, y] for each axis");
    }
    for (std::size_t axis = 0; axis < 2; ++axis) {
        float scale = 1.0f;
        if (auto status = decoder.readFloatInRange(value[axis], json::element(path, axis), minManualScale, maxManualScale, scale);
            !status) {
            return status;
        }
        (axis == 0 ? out.x : out.y) = scale;
    }
    return {};
}

} // namespace schuimm::room
