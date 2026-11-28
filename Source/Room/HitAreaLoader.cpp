#include "Room/HitAreaLoader.h"

#include "Core/Common/StringBuilder.h"
#include "Navigation/Polygon.h"

namespace schuimm::room {

Status readSimplePolygon(const json::Decoder& decoder, const json::Json& value, std::string_view path,
                         std::vector<Vec2>& points)
{
    SCHUIMM_JSON_TRY(decoder.readArray(value, path));
    if (value.size() > navigation::maxPolygonVertices) {
        return decoder.fail(path, concat("a polygon has at most ", navigation::maxPolygonVertices,
                                         " points, found ", value.size()));
    }
    points.resize(value.size());
    for (std::size_t i = 0; i < value.size(); ++i) {
        SCHUIMM_JSON_TRY(decoder.readPoint(value[i], json::element(path, i), points[i]));
    }
    if (const auto defect = navigation::findPolygonDefect(points)) {
        return decoder.fail(path, navigation::describe(*defect, points.size()));
    }
    return {};
}

Status readHitArea(const json::Decoder& decoder, const json::Json& value, std::string_view path,
                   std::optional<HitArea>& area)
{
    SCHUIMM_JSON_TRY(decoder.readJsonObject(value, path));
    const json::Json* field = nullptr;
    std::string type;
    SCHUIMM_JSON_TRY(decoder.required(value, path, "type", field));
    SCHUIMM_JSON_TRY(decoder.readString(*field, json::member(path, "type"), type));
    if (type == "rectangle") {
        SCHUIMM_JSON_TRY(decoder.onlyKnown(value, path, {"type", "position", "size"}));
        Vec2 position;
        Vec2 size;
        SCHUIMM_JSON_TRY(decoder.required(value, path, "position", field));
        SCHUIMM_JSON_TRY(decoder.readPoint(*field, json::member(path, "position"), position));
        SCHUIMM_JSON_TRY(decoder.required(value, path, "size", field));
        SCHUIMM_JSON_TRY(decoder.readPoint(*field, json::member(path, "size"), size));
        if (size.x <= 0.0f || size.y <= 0.0f) {
            return decoder.fail(json::member(path, "size"), "width and height must be positive");
        }
        area = RectF{position.x, position.y, size.x, size.y};
    } else if (type == "polygon") {
        SCHUIMM_JSON_TRY(decoder.onlyKnown(value, path, {"type", "points"}));
        SCHUIMM_JSON_TRY(decoder.required(value, path, "points", field));
        std::vector<Vec2> points;
        SCHUIMM_JSON_TRY(readSimplePolygon(decoder, *field, json::member(path, "points"), points));
        area = std::move(points);
    } else {
        return decoder.fail(json::member(path, "type"), concat("unsupported hit area type '", type, "'"));
    }
    return {};
}

} // namespace schuimm::room
