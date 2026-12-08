#include "Script/Runtime/Value.h"

#include "Script/Bytecode/Module.h"
#include "Script/Runtime/Completion.h"

#include "Script/Bytecode/Semantics.h"

#include "Core/Image/Image.h"

#include <algorithm>
#include <stdexcept>

namespace schuimm::script {

bool equalReferences(const Value& left, const Value& right) noexcept
{
    if (left.is(ScriptType::Interface) && right.is(ScriptType::Interface)) return left.asReference() == right.asReference();
    if (left.is(ScriptType::Sound) && right.is(ScriptType::Sound)) return left.asReference() == right.asReference();
    if (left.is(ScriptType::Room) && right.is(ScriptType::Room)) return left.asReference() == right.asReference();
    if (left.is(ScriptType::Image) && right.is(ScriptType::Image)) {
        const ImageObject* a = left.asImage();
        const ImageObject* b = right.asImage();
        if (a == nullptr || b == nullptr) return a == b;
        return &a->image() == &b->image();
    }
    if (!left.matches(ScriptType::Entity) || !right.matches(ScriptType::Entity)) return false;
    const ObjectRef a = left.asReference();
    const ObjectRef b = right.asReference();
    return (a.isNull() && b.isNull()) || (left.type() == right.type() && a == b);
}

namespace {
std::int64_t liveStrings = 0;
std::int64_t liveArrays = 0;
std::int64_t liveImages = 0;

bool equalElements(const Value& left, const Value& right) noexcept
{
    if (left.matches(ScriptType::Entity) || left.is(ScriptType::Interface) || left.is(ScriptType::Sound) || left.is(ScriptType::Room) ||
        left.is(ScriptType::Image)) {
        return equalReferences(left, right);
    }
    if (left.type() != right.type()) return false;
    switch (left.type()) {
    case ScriptType::Bool: return left.asBool() == right.asBool();
    case ScriptType::Int: return left.asInt() == right.asInt();
    case ScriptType::Float: return left.asFloat() == right.asFloat();
    case ScriptType::String: return left.asString() == right.asString();
    case ScriptType::Vec2: return left.vec2X() == right.vec2X() && left.vec2Y() == right.vec2Y();
    case ScriptType::Enum: return left.enumIndex() == right.enumIndex() && left.enumOrdinal() == right.enumOrdinal();
    case ScriptType::Coroutine: return left.asCoroutine() == right.asCoroutine();
    case ScriptType::Operation: return left.asOperation() == right.asOperation();
    default: return false;
    }
}

std::string displayArray(const ArrayObject& array, const Module* module)
{
    std::string result = "[";
    const auto elements = array.values();
    for (std::size_t i = 0; i < elements.size(); ++i) {
        if (i != 0) result += ", ";
        result += module != nullptr ? toDisplayString(elements[i], *module) : toDisplayString(elements[i]);
    }
    return result + "]";
}
} // namespace

StringObject::StringObject(std::string text)
    : text_(std::move(text))
{
    ++liveStrings;
}

StringObject::~StringObject() { --liveStrings; }

StringObject* StringObject::create(std::string text) { return new StringObject(std::move(text)); }

void StringObject::release() noexcept
{
    if (--references_ == 0) {
        delete this;
    }
}

std::int64_t StringObject::liveCount() noexcept { return liveStrings; }

ImageObject::ImageObject(std::shared_ptr<const Image> image)
    : image_(std::move(image))
{
    ++liveImages;
}

ImageObject::~ImageObject() { --liveImages; }

ImageObject* ImageObject::create(std::shared_ptr<const Image> image)
{
    if (!image) throw std::invalid_argument("An image object needs pixels");
    return new ImageObject(std::move(image));
}

void ImageObject::release() noexcept
{
    if (--references_ == 0) delete this;
}

std::int64_t ImageObject::liveCount() noexcept { return liveImages; }

Value Value::fromImage(std::shared_ptr<const Image> image)
{
    if (!image) return nullImage();
    Value v;
    v.image_ = ImageObject::create(std::move(image));
    v.type_ = ScriptType::Image;
    return v;
}

Value Value::nullImage() noexcept
{
    Value v;
    v.type_ = ScriptType::Image;
    v.image_ = nullptr;
    return v;
}

ArrayObject::ArrayObject(TypeRef element, std::vector<Value> values)
    : element_(element)
    , values_(std::move(values))
{
    ++liveArrays;
}

ArrayObject::~ArrayObject() { --liveArrays; }

void ArrayObject::release() noexcept
{
    if (--references_ == 0) delete this;
}

std::int64_t ArrayObject::liveCount() noexcept { return liveArrays; }

Value ArrayObject::copy() const { return Value::fromArray(element_, values_); }

bool ArrayObject::contains(const Value& value) const noexcept
{
    return value.matches(element_) &&
           std::any_of(values_.begin(), values_.end(), [&](const Value& candidate) { return equalElements(candidate, value); });
}

bool ArrayObject::set(std::size_t index, const Value& value)
{
    if (index >= values_.size() || !value.matches(element_)) return false;
    values_[index] = value;
    return true;
}

bool ArrayObject::append(const Value& value)
{
    if (!value.matches(element_)) return false;
    values_.push_back(value);
    return true;
}

bool ArrayObject::insert(std::size_t index, const Value& value)
{
    if (index > values_.size() || !value.matches(element_)) return false;
    values_.insert(values_.begin() + static_cast<std::ptrdiff_t>(index), value);
    return true;
}

bool ArrayObject::remove(std::size_t index)
{
    if (index >= values_.size()) return false;
    values_.erase(values_.begin() + static_cast<std::ptrdiff_t>(index));
    return true;
}

Value Value::fromArray(TypeRef element, std::vector<Value> values)
{
    if (!isArrayElement(element.kind) || element.elementKind != ScriptType::None ||
        (element.kind != ScriptType::Enum && element.enumIndex != 0) ||
        std::any_of(values.begin(), values.end(), [&](const Value& value) { return !value.matches(element); })) {
        throw std::invalid_argument("Invalid script array element type or value");
    }
    Value result;
    result.array_ = new ArrayObject(element, std::move(values));
    result.type_ = ScriptType::Array;
    return result;
}

bool Value::matches(TypeRef declared) const noexcept
{
    switch (declared.kind) {
    case ScriptType::Any: return type_ != ScriptType::None;
    case ScriptType::Entity: return isEntityReference(type_);
    case ScriptType::Enum: return type_ == ScriptType::Enum && enum_.index == declared.enumIndex;
    case ScriptType::Array: return type_ == ScriptType::Array && array_->elementType() == declared.elementType();
    default: return type_ == declared.kind;
    }
}

void Value::copyPayload(const Value& other) noexcept
{
    type_ = other.type_;
    switch (type_) {
    case ScriptType::Bool: bool_ = other.bool_; break;
    case ScriptType::Int: int_ = other.int_; break;
    case ScriptType::Float: float_ = other.float_; break;
    case ScriptType::String: string_ = other.string_; break;
    case ScriptType::Object:
    case ScriptType::Actor:
    case ScriptType::Item:
    case ScriptType::Layer:
    case ScriptType::Interface:
    case ScriptType::Sound: object_ = other.object_; break;
    case ScriptType::Room: object_ = other.object_; break;
    case ScriptType::Vec2: vec2_ = other.vec2_; break;
    case ScriptType::Enum: enum_ = other.enum_; break;
    case ScriptType::Coroutine: coroutine_ = other.coroutine_; break;
    case ScriptType::Operation: operation_ = other.operation_; break;
    case ScriptType::Array: array_ = other.array_; break;
    case ScriptType::Image: image_ = other.image_; break;
    default: vec2_ = {0.0, 0.0}; break;
    }
}

void Value::retainPayload() const noexcept
{
    if (type_ == ScriptType::String) {
        string_->retain();
    } else if (type_ == ScriptType::Operation && operation_ != nullptr) {
        operation_->retain();
    } else if (type_ == ScriptType::Array) {
        array_->retain();
    } else if (type_ == ScriptType::Image && image_ != nullptr) {
        image_->retain();
    }
}

Value::Value(const Value& other) noexcept
{
    copyPayload(other);
    retainPayload();
}

Value::Value(Value&& other) noexcept
{
    copyPayload(other);
    other.type_ = ScriptType::None;
    other.vec2_ = {0.0, 0.0};
}

Value& Value::operator=(const Value& other) noexcept
{
    if (this != &other) {
        other.retainPayload(); // Before reset(): other may hold the last reference via this.
        reset();
        copyPayload(other);
    }
    return *this;
}

Value& Value::operator=(Value&& other) noexcept
{
    if (this != &other) {
        reset();
        copyPayload(other);
        other.type_ = ScriptType::None;
        other.vec2_ = {0.0, 0.0};
    }
    return *this;
}

void Value::reset() noexcept
{
    if (type_ == ScriptType::String) {
        string_->release();
    } else if (type_ == ScriptType::Operation && operation_ != nullptr) {
        operation_->release();
    } else if (type_ == ScriptType::Array) {
        array_->release();
    } else if (type_ == ScriptType::Image && image_ != nullptr) {
        image_->release();
    }
    type_ = ScriptType::None;
    vec2_ = {0.0, 0.0};
}

Value Value::fromCoroutine(CoroutineHandle handle) noexcept
{
    Value v;
    v.type_ = ScriptType::Coroutine;
    v.coroutine_ = handle;
    return v;
}

Value Value::fromOperation(const CompletionRef& operation) noexcept
{
    Value v;
    v.type_ = ScriptType::Operation;
    v.operation_ = CompletionRef(operation).detach();
    return v;
}

Value Value::fromBool(bool value) noexcept
{
    Value v;
    v.type_ = ScriptType::Bool;
    v.bool_ = value;
    return v;
}

Value Value::fromInt(std::int64_t value) noexcept
{
    Value v;
    v.type_ = ScriptType::Int;
    v.int_ = value;
    return v;
}

Value Value::fromFloat(double value) noexcept
{
    Value v;
    v.type_ = ScriptType::Float;
    v.float_ = value;
    return v;
}

Value Value::fromObject(ObjectRef object) noexcept
{
    Value v;
    v.type_ = ScriptType::Object;
    v.object_ = object.id;
    return v;
}

Value Value::fromSound(ObjectRef playback) noexcept
{
    Value v;
    v.type_ = ScriptType::Sound;
    v.object_ = playback.id;
    return v;
}

Value Value::fromRoom(ObjectRef room) noexcept
{
    Value v;
    v.type_ = ScriptType::Room;
    v.object_ = room.id;
    return v;
}

Value Value::fromInterface(ObjectRef scene) noexcept
{
    Value v;
    v.type_ = ScriptType::Interface;
    v.object_ = scene.id;
    return v;
}

Value Value::fromItem(ObjectRef item) noexcept
{
    Value v;
    v.type_ = ScriptType::Item;
    v.object_ = item.id;
    return v;
}

Value Value::fromLayer(ObjectRef layer) noexcept
{
    Value v;
    v.type_ = ScriptType::Layer;
    v.object_ = layer.id;
    return v;
}

Value Value::fromActor(ObjectRef actor) noexcept
{
    Value v;
    v.type_ = ScriptType::Actor;
    v.object_ = actor.id;
    return v;
}

Value Value::fromVec2(double x, double y) noexcept
{
    Value v;
    v.type_ = ScriptType::Vec2;
    v.vec2_ = {x, y};
    return v;
}

Value Value::fromEnum(std::uint16_t enumIndex, std::uint32_t ordinal) noexcept
{
    Value v;
    v.type_ = ScriptType::Enum;
    v.enum_ = {enumIndex, ordinal};
    return v;
}

Value Value::fromString(std::string text) { return adoptString(StringObject::create(std::move(text))); }

Value Value::adoptString(StringObject* string) noexcept
{
    Value v;
    v.type_ = ScriptType::String;
    v.string_ = string;
    return v;
}

std::string toDisplayString(const Value& value)
{
    switch (value.type()) {
    case ScriptType::Bool: return formatBool(value.asBool());
    case ScriptType::Int: return formatInt(value.asInt());
    case ScriptType::Float: return formatFloat(value.asFloat());
    case ScriptType::String: return std::string(value.asString());
    case ScriptType::Object: return "object#" + std::to_string(value.asObject().id);
    case ScriptType::Actor: return "actor#" + std::to_string(value.asReference().id);
    case ScriptType::Item: return "item#" + std::to_string(value.asReference().id);
    case ScriptType::Layer: return "layer#" + std::to_string(value.asReference().id);
    case ScriptType::Interface: return "interface#" + std::to_string(value.asReference().id);
    case ScriptType::Sound: return "sound#" + std::to_string(value.asReference().id);
    case ScriptType::Room: return "room#" + std::to_string(value.asReference().id);
    case ScriptType::Vec2: return "vec2(" + formatFloat(value.vec2X()) + ", " + formatFloat(value.vec2Y()) + ")";
    case ScriptType::Enum: return "enum#" + std::to_string(value.enumIndex()) + "." + std::to_string(value.enumOrdinal());
    case ScriptType::Coroutine:
        return value.asCoroutine().isValid() ? "coroutine#" + std::to_string(value.asCoroutine().index) + "." +
                                                   std::to_string(value.asCoroutine().generation)
                                             : std::string("coroutine#null");
    case ScriptType::Operation:
        return value.asOperation() != nullptr ? std::string("operation(") + toString(value.asOperation()->state()) + ")"
                                              : std::string("operation#null");
    case ScriptType::Array: return displayArray(value.asArray(), nullptr);
    case ScriptType::Image:
        return value.asImage() != nullptr ? "image(" + std::to_string(value.asImage()->image().width()) + "x" +
                                                std::to_string(value.asImage()->image().height()) + ")"
                                          : std::string("image#null");
    default: return "None";
    }
}

std::string toDisplayString(const Value& value, const Module& module)
{
    if (value.is(ScriptType::Array)) return displayArray(value.asArray(), &module);
    if (value.is(ScriptType::Enum) && value.enumIndex() < module.enums.size()) {
        const EnumEntry& entry = module.enums[value.enumIndex()];
        if (value.enumOrdinal() < entry.members.size()) {
            return module.string(entry.nameIndex) + "." + module.string(entry.members[value.enumOrdinal()]);
        }
    }
    return toDisplayString(value);
}

} // namespace schuimm::script
