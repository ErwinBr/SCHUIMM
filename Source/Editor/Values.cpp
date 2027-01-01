#include "Editor/Values.h"
#include "Core/Image/Image.h"
#include <cmath>

namespace schuimm::editor::visual::values {
using json::Json;
std::unexpected<Error> reject(std::string why) { return makeError(ErrorCode::InvalidArgument,std::move(why)); }
const Json* member(const Json& object,const char* key)
{
    return object.is_object() && object.contains(key) && !object.at(key).is_null() ? &object.at(key) : nullptr;
}
const json::Decoder& reader()
{
    static const json::Decoder decoder("Value");
    return decoder;
}
std::string assetPath(const std::string& written)
{
    const auto path=AssetPath::parse(written);
    return path ? path->string() : written;
}
std::string reason(const Error& error)
{
    constexpr std::string_view prefix="Value: ";
    return error.message.starts_with(prefix) ? error.message.substr(prefix.size()) : error.message;
}
Json coordinate(float value)
{
    double scale=1;
    for (int digits=0;digits<=6;++digits,scale*=10) {
        const double rounded=std::round(double(value)*scale)/scale;
        if (float(rounded)!=value) continue;
        return digits ? Json(rounded) : Json(std::int64_t(rounded));
    }
    return double(value);
}
Json pointOf(Vec2 p) { return Json::array({coordinate(p.x),coordinate(p.y)}); }
Json rectOf(RectI r) { return Json::array({r.x,r.y,r.width,r.height}); }

std::optional<int> integer(const Json* value,int minimum,int maximum)
{
    int out=0;
    if (!value || !reader().readInteger(*value,"",minimum,maximum,out)) return {};
    return out;
}
std::optional<RectI> rectangle(const Json* value)
{
    if (!value || !value->is_array() || value->size()!=4) return {};
    std::array<int,4> n{};
    for (std::size_t i=0;i<4;++i) {
        auto part=integer(&(*value)[i],sourceValue.minimum[i],Image::maxDimension);
        if (!part) return {};
        n[i]=*part;
    }
    return RectI{n[0],n[1],n[2],n[3]};
}
namespace {
float coordinateAt(const Json* value,std::size_t i,float fallback)
{
    float out=0;
    if (!value || !value->is_array() || i>=value->size() || !reader().readCoordinate((*value)[i],"",out)) return fallback;
    return out;
}
std::optional<double> component(const Composite& c,const Json& value,std::size_t i)
{
    if (c.whole) { const auto n=integer(&value,c.minimum[i],Image::maxDimension); return n ? std::optional<double>(*n) : std::nullopt; }
    float n=0;
    return reader().readCoordinate(value,"",n) ? std::optional<double>(n) : std::nullopt;
}
std::string written(const Json& value) { return value.is_string() ? value.get<std::string>() : value.dump(); }
} // namespace
Vec2 pointAt(const Json* value,Vec2 fallback) { return {coordinateAt(value,0,fallback.x),coordinateAt(value,1,fallback.y)}; }

ValuePart scalarPart(const Json* value,int minimum,int maximum)
{
    if (!value) return {};
    return {integer(value,minimum,maximum) ? ValuePart::Valid : ValuePart::Invalid,written(*value)};
}
std::vector<ValuePart> partsOf(const Json* value,const Composite& c)
{
    std::vector<ValuePart> out(c.size);
    for (std::size_t i=0;i<c.size;++i) {
        if (!value && !c.required) { out[i]={ValuePart::Valid,"0"}; continue; }
        if (!value || !value->is_array() || i>=value->size() || (*value)[i].is_null()) continue;
        const auto& part=(*value)[i];
        out[i]={component(c,part,i) ? ValuePart::Valid : ValuePart::Invalid,written(part)};
    }
    return out;
}
bool sound(const Json* value,const Composite& c)
{
    if (!value) return !c.required;
    if (!value->is_array() || value->size()!=c.size) return false;
    for (std::size_t i=0;i<c.size;++i) if (!component(c,(*value)[i],i)) return false;
    return true;
}
void patch(Json& value,std::size_t size,std::size_t i,Json part)
{
    if (!value.is_array()) value=Json::array();
    while (value.size()<size) value.push_back(nullptr);
    value[i]=std::move(part);
}
Status setPoint(Json& value,std::optional<float> x,std::optional<float> y)
{
    for (auto part : {x,y}) if (part && (!std::isfinite(*part) || std::abs(double(*part))>json::maxCoordinate))
        return reject("Enter pivot coordinates within ±1048576.");
    if (x && y) { value=pointOf({*x,*y}); return {}; }
    if (x) patch(value,2,0,coordinate(*x));
    if (y) patch(value,2,1,coordinate(*y));
    return {};
}
Parts check(const std::string& field,const Json* value,const Composite& c,const Add& add)
{
    Parts read;
    if (!value && !c.required) { read.fill(0); return read; }
    if (!value) { add(field,field+": missing required property"); return read; }
    if (auto array=reader().readArray(*value,field); !array) { add(field,reason(array.error())); return read; }
    for (std::size_t i=0;i<c.size;++i) {
        const Json* part=i<value->size() && !(*value)[i].is_null() ? &(*value)[i] : nullptr;
        if (part) read[i]=component(c,*part,i);
        if (read[i]) continue;
        const auto at=json::element(field,i);
        if (!part) { add(at,field+": the "+c.parts[i]+" is missing"); continue; }
        int whole=0;
        float number=0;
        auto status=c.whole ? reader().readInteger(*part,at,c.minimum[i],Image::maxDimension,whole) : reader().readCoordinate(*part,at,number);
        if (!status) add(at+"="+part->dump(),reason(status.error()));
    }
    if (value->size()>c.size)
        add(field+":extra",field+": expected "+std::to_string(c.size)+" values, found "+std::to_string(value->size())+". Remove the others in JSON.");
    return read;
}
std::int64_t Reach::end() const
{
    const auto cell=std::int64_t(size.value_or(1));
    return std::int64_t(start.value_or(0))+(std::int64_t(count.value_or(1))-1)*(cell+std::int64_t(gap.value_or(0)))+cell;
}
bool Reach::reveals(const Reach& now,int limit) const
{
    Reach repaired;
    bool any=false;
    for (auto part : {&Reach::start,&Reach::size,&Reach::gap,&Reach::count})
        if (!(this->*part)) { repaired.*part=now.*part; any=true; }
    return any && repaired.end()<=limit;
}
} // namespace schuimm::editor::visual::values
