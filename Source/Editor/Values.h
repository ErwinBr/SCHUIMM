#pragma once
#include "Editor/Geometry.h"
#include <functional>

// Editor Core only. Reads, checks and changes one value, or one component of an array, at a time
// with the readers of the runtime. Authored data that is wrong stays as it is written until the
// designer changes it.
namespace schuimm::editor::visual {
// One component of an array as it is written, for values that cannot be used as a whole.
struct ValuePart {
    enum State { Missing, Valid, Invalid } state=Missing;
    std::string text;
    bool operator==(const ValuePart&) const = default;
};
struct ValueIssue { std::string key, id, message; };

namespace values {
std::unexpected<Error> reject(std::string why);
// The value of a member, null when it is absent or null.
const json::Json* member(const json::Json& object,const char* key);
const json::Decoder& reader();
// The file that an authored path names, as the project index writes it: "./Art//a.png" is
// "Art/a.png". Text that is not a path of the project stays as it is.
std::string assetPath(const std::string& written);
// The reason of a reader's error, without the name of the source.
std::string reason(const Error&);
inline constexpr auto identifierHint="Use letters, digits and '_', not starting with a digit.";

// Whole pixels are written without a fraction, others with the shortest decimal that reads back
// as the same float.
json::Json coordinate(float value);
json::Json pointOf(Vec2 p);
json::Json rectOf(RectI r);
std::optional<int> integer(const json::Json* value,int minimum,int maximum);
std::optional<RectI> rectangle(const json::Json* value);
// The coordinates that can be read, the others from `fallback`.
Vec2 pointAt(const json::Json* value,Vec2 fallback);

struct Composite {
    const char* name;
    std::size_t size;
    bool required;
    bool whole;                      // Whole pixels, otherwise coordinates.
    std::array<int,4> minimum;
    std::array<const char*,4> parts;
};
inline constexpr Composite sourceValue{"source",4,true,true,{0,0,1,1},{"x","y","width","height"}};
inline constexpr Composite pivotValue{"pivot",2,false,false,{0,0,0,0},{"x","y"}};
ValuePart scalarPart(const json::Json* value,int minimum,int maximum);
std::vector<ValuePart> partsOf(const json::Json* value,const Composite&);
bool sound(const json::Json* value,const Composite&);
// Changes one component and keeps the others as they were written, also when they are wrong.
// Components that do not exist yet become null, which reads as missing.
void patch(json::Json& value,std::size_t size,std::size_t index,json::Json part);
// Checks a pivot's coordinates and writes those that are given.
Status setPoint(json::Json& value,std::optional<float> x,std::optional<float> y);

using Parts=std::array<std::optional<double>,4>;
using Add=std::function<void(const std::string& id,std::string message)>;
// Checks every component on its own. Those that cannot be read are empty in the result. The id of a
// component's issue starts with "field[i]".
Parts check(const std::string& field,const json::Json* value,const Composite&,const Add& add);

// How far an entry reaches along one axis. Absent values cannot be read: they count as the smallest
// allowed value, so that a repair never reveals a problem that could have been reported before.
struct Reach {
    std::optional<double> start, size, gap=0, count=1;
    std::int64_t end() const;
    // `now` only extends past `limit` because of values that were already there.
    bool reveals(const Reach& now,int limit) const;
};
} // namespace values
} // namespace schuimm::editor::visual
