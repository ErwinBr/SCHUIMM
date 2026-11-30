// The text natives (Adventure.md, "Text objects"): read and change the text appearance of room
// and interface objects that were authored with one. Changing a property lays the text out again
// on its next use, so measuring right after a change sees the new layout.

#include "Adventure/AdventureContext.h"
#include "Adventure/InterfaceScene.h"
#include "Core/Common/StringBuilder.h"
#include "Core/Text/ColorCode.h"

#include <cmath>

namespace schuimm::adventure {

namespace {

using script::NativeContext;
using script::NativeResult;
using script::Value;
using Arguments = std::span<const Value>;

NativeResult error(const Error& e) { return NativeResult::error(e.message); }

} // namespace

Result<AdventureContext::TextTarget> AdventureContext::resolveText(const Value& reference) const
{
    auto entity = resolve(reference);
    if (!entity) return std::unexpected(entity.error());
    if (entity->object == nullptr || !entity->object->hasText()) {
        return makeError(ErrorCode::InvalidArgument,
                         concat(entity->object != nullptr ? concat("object '", entity->object->id(), "'") : std::string("the entity"),
                                " has no text appearance (give it \"text\" in its resource)"));
    }
    room::TextMetricsProvider* fonts = entity->scene != nullptr ? entity->scene->textMetrics()
                                       : room_ != nullptr       ? room_->textMetrics()
                                                                : nullptr;
    return TextTarget{entity->object, fonts};
}

void AdventureContext::addTextNatives(std::unordered_map<std::string, script::NativeImplementation>& natives)
{
    // A getter reads the current appearance; a setter checks the value, then replaces it.
    const auto getter = [this](auto read) {
        return [this, read](NativeContext&, Arguments a) {
            auto target = resolveText(a[0]);
            if (!target) return error(target.error());
            const room::TextAppearance* text = target->object->text();
            if (text == nullptr) return NativeResult::error("the object has no text appearance");
            return NativeResult::returnValue(read(*text));
        };
    };
    using Change = std::function<std::optional<std::string>(room::TextAppearance&, const Value&, room::TextMetricsProvider*)>;
    const auto setter = [this](Change change) {
        return [this, change](NativeContext&, Arguments a) {
            auto target = resolveText(a[0]);
            if (!target) return error(target.error());
            const room::TextAppearance* current = target->object->text();
            if (current == nullptr) return NativeResult::error("the object has no text appearance");
            room::TextAppearance text = *current;
            if (const auto problem = change(text, a[1], target->fonts)) return NativeResult::error(*problem);
            if (auto status = target->object->setText(std::move(text)); !status) return error(status.error());
            return NativeResult::returnValue();
        };
    };
    const auto colorSetter = [setter](std::uint32_t room::TextAppearance::*field) {
        return setter([field](room::TextAppearance& text, const Value& value, room::TextMetricsProvider*) -> std::optional<std::string> {
            const auto parsed = parseColorCode(value.asString());
            if (!parsed) return concat("'", value.asString(), "' is not a colour: write \"#RRGGBB\" or \"#RRGGBBAA\"");
            text.*field = *parsed;
            return std::nullopt;
        });
    };
    const auto lengthSetter = [setter](float room::TextAppearance::*field, float maximum, const char* what) {
        return setter([field, maximum, what](room::TextAppearance& text, const Value& value,
                                            room::TextMetricsProvider*) -> std::optional<std::string> {
            const double number = value.asFloat();
            if (!std::isfinite(number) || number < 0.0 || number > static_cast<double>(maximum)) {
                return concat("the ", what, " must be between 0 and ", static_cast<int>(maximum), " pixels, not ", number);
            }
            text.*field = static_cast<float>(number);
            return std::nullopt;
        });
    };

    natives["get_text"] = getter([](const room::TextAppearance& text) { return Value::fromString(text.value); });
    natives["set_text"] = setter([](room::TextAppearance& text, const Value& value, room::TextMetricsProvider*) -> std::optional<std::string> {
        text.value = value.asString();
        return std::nullopt;
    });
    natives["get_text_font"] = getter([](const room::TextAppearance& text) { return Value::fromString(text.font); });
    natives["set_text_font"] = setter([](room::TextAppearance& text, const Value& value,
                                         room::TextMetricsProvider* fonts) -> std::optional<std::string> {
        if (fonts == nullptr || fonts->metrics(value.asString()) == nullptr) {
            return concat("unknown font '", value.asString(), "' (declare it in the game's \"fonts\")");
        }
        text.font = value.asString();
        return std::nullopt;
    });
    natives["get_text_color"] = getter([](const room::TextAppearance& text) { return Value::fromString(formatColorCode(text.color)); });
    natives["set_text_color"] = colorSetter(&room::TextAppearance::color);
    natives["get_text_outline_color"] =
        getter([](const room::TextAppearance& text) { return Value::fromString(formatColorCode(text.outlineColor)); });
    natives["set_text_outline_color"] = colorSetter(&room::TextAppearance::outlineColor);
    natives["get_text_outline_width"] = getter([](const room::TextAppearance& text) { return Value::fromInt(text.outlineWidth); });
    natives["set_text_outline_width"] = setter([](room::TextAppearance& text, const Value& value,
                                                  room::TextMetricsProvider*) -> std::optional<std::string> {
        const std::int64_t width = value.asInt();
        if (width < 0 || width > room::maxTextOutlineWidth) {
            return concat("the outline width must be between 0 and ", room::maxTextOutlineWidth, " pixels, not ", width);
        }
        text.outlineWidth = static_cast<int>(width);
        return std::nullopt;
    });
    natives["get_text_max_width"] = getter([](const room::TextAppearance& text) { return Value::fromFloat(static_cast<double>(text.maxWidth)); });
    natives["set_text_max_width"] = lengthSetter(&room::TextAppearance::maxWidth, room::maxTextWidth, "maximum width");
    natives["get_text_line_spacing"] = getter([](const room::TextAppearance& text) { return Value::fromFloat(static_cast<double>(text.lineSpacing)); });
    natives["set_text_line_spacing"] = lengthSetter(&room::TextAppearance::lineSpacing, room::maxLineSpacing, "line spacing");
    natives["get_text_horizontal_alignment"] =
        getter([](const room::TextAppearance& text) { return Value::fromEnum(0, static_cast<std::uint32_t>(text.horizontal)); });
    natives["set_text_horizontal_alignment"] = setter([](room::TextAppearance& text, const Value& value,
                                                         room::TextMetricsProvider*) -> std::optional<std::string> {
        text.horizontal = static_cast<HorizontalAlignment>(value.enumOrdinal());
        return std::nullopt;
    });
    natives["get_text_vertical_alignment"] =
        getter([](const room::TextAppearance& text) { return Value::fromEnum(0, static_cast<std::uint32_t>(text.vertical)); });
    natives["set_text_vertical_alignment"] = setter([](room::TextAppearance& text, const Value& value,
                                                       room::TextMetricsProvider*) -> std::optional<std::string> {
        text.vertical = static_cast<VerticalAlignment>(value.enumOrdinal());
        return std::nullopt;
    });
}

} // namespace schuimm::adventure
