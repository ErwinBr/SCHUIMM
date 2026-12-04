// Dynamic images (Adventure.md, "Dynamic images"): set_image() and reset_image() of room and
// interface objects.

#include "Adventure/AdventureContext.h"
#include "Core/Common/StringBuilder.h"
#include "Core/Image/Image.h"

#include <cmath>

namespace schuimm::adventure {

namespace {

using script::NativeContext;
using script::NativeResult;
using script::Value;
using Arguments = std::span<const Value>;

bool validDisplaySide(double side) noexcept
{
    return std::isfinite(side) && side > 0.0 && side <= static_cast<double>(room::maxImageDisplaySize);
}

} // namespace

void AdventureContext::addImageNatives(std::unordered_map<std::string, script::NativeImplementation>& natives)
{
    natives["set_image"] = [this](NativeContext&, Arguments a) -> NativeResult {
        auto entity = resolve(a[0]);
        if (!entity) return NativeResult::error(entity.error().message);
        if (entity->object == nullptr) return NativeResult::error("only room and interface objects show images");
        const script::ImageObject* image = a[1].asImage();
        if (image == nullptr) return NativeResult::error("the image is None");
        Vec2 size{static_cast<float>(image->image().width()), static_cast<float>(image->image().height())};
        if (a.size() == 3) {
            const double width = a[2].vec2X();
            const double height = a[2].vec2Y();
            if (!validDisplaySide(width) || !validDisplaySide(height)) {
                return NativeResult::error(concat("the size ", toDisplayString(a[2]), " is not valid: each side must be above 0 and at most ",
                                                  static_cast<int>(room::maxImageDisplaySize), " pixels"));
            }
            size = {static_cast<float>(width), static_cast<float>(height)};
        } else if (!validDisplaySide(static_cast<double>(size.x)) || !validDisplaySide(static_cast<double>(size.y))) {
            return NativeResult::error(concat("the image is larger than ", static_cast<int>(room::maxImageDisplaySize),
                                              " pixels: give a smaller size"));
        }
        entity->object->setImage(image->shared(), size);
        return NativeResult::returnValue();
    };
    natives["reset_image"] = [this](NativeContext&, Arguments a) -> NativeResult {
        auto entity = resolve(a[0]);
        if (!entity) return NativeResult::error(entity.error().message);
        if (entity->object == nullptr) return NativeResult::error("only room and interface objects show images");
        entity->object->resetImage();
        return NativeResult::returnValue();
    };
}

} // namespace schuimm::adventure
