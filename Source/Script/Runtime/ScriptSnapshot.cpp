#include "Script/Runtime/ScriptSnapshot.h"

#include "Core/Common/StringBuilder.h"
#include "Core/Image/Image.h"
#include "Script/Bytecode/Disassembler.h"
#include "Script/Runtime/Coroutine.h"
#include "Script/Runtime/Program.h"

#include <algorithm>
#include <cstring>
#include <set>

namespace schuimm::script::snapshot {

namespace {

constexpr const char* subsystem = "script";
constexpr std::uint32_t noRegister32 = 0xFFFFFFFFu;

Error scriptInvalid(std::string record, std::string field, std::string message)
{
    return invalid(subsystem, std::move(record), std::move(field), std::move(message));
}

Error ineligible(std::string record, std::string message)
{
    return toError(Diagnostic{DiagnosticKind::Ineligible, subsystem, std::move(record), {}, std::move(message)});
}

std::size_t domainIndex(Domain domain) noexcept { return static_cast<std::size_t>(domain); }

std::uint64_t coroutineKey(CoroutineHandle handle) noexcept
{
    return (static_cast<std::uint64_t>(handle.index) << 32) | handle.generation;
}

template <class Key>
SnapshotId assign(std::unordered_map<Key, SnapshotId>& ids, const Key& key, bool& created)
{
    const auto [entry, inserted] = ids.try_emplace(key, static_cast<SnapshotId>(ids.size()));
    created = inserted;
    return entry->second;
}

Value entityValue(ScriptType type, ObjectRef reference)
{
    switch (type) {
    case ScriptType::Actor: return Value::fromActor(reference);
    case ScriptType::Item: return Value::fromItem(reference);
    case ScriptType::Layer: return Value::fromLayer(reference);
    case ScriptType::Interface: return Value::fromInterface(reference);
    case ScriptType::Sound: return Value::fromSound(reference);
    case ScriptType::Room: return Value::fromRoom(reference);
    default: return Value::fromObject(reference);
    }
}

std::string coroutineName(std::size_t index) { return concat("coroutine ", index); }

} // namespace

const char* toString(ResumeKind kind) noexcept
{
    switch (kind) {
    case ResumeKind::NotStarted: return "not started";
    case ResumeKind::AfterNative: return "after a native call";
    case ResumeKind::Preempted: return "preempted";
    }
    return "unknown";
}

std::optional<Domain> referenceDomain(ScriptType type) noexcept
{
    switch (type) {
    case ScriptType::Actor: return Domain::Actor;
    case ScriptType::Object: return Domain::Object;
    case ScriptType::Item: return Domain::Item;
    case ScriptType::Layer: return Domain::Layer;
    case ScriptType::Interface: return Domain::Interface;
    case ScriptType::Sound: return Domain::Sound;
    case ScriptType::Room: return Domain::Room;
    default: return std::nullopt;
    }
}

// --- capture ---------------------------------------------------------------------------------------

ScriptCapture::ScriptCapture(const ScriptScheduler& scheduler, std::shared_ptr<const GlobalState> globals,
                             CaptureMapper& mapper)
    : scheduler_(scheduler)
    , globals_(std::move(globals))
    , mapper_(mapper)
{
    if (!globals_) {
        status_ = std::unexpected(Error{ErrorCode::InvalidArgument, "No global state to capture"});
        return;
    }
    if (const auto reason = scheduler_.snapshotIneligibility()) {
        status_ = std::unexpected(ineligible({}, *reason));
        return;
    }
    // Live coroutines get their ids first, in scheduler order, so values referring to them
    // resolve whenever they are captured.
    for (const std::uint32_t index : scheduler_.order_) {
        const auto& slot = scheduler_.slots_[index];
        if (!slot.used || isTerminal(slot.state)) continue;
        if (slot.state == CoroutineState::Running) {
            status_ = std::unexpected(ineligible(coroutineName(liveSlots_.size()), "is running"));
            return;
        }
        liveCoroutines_.emplace(coroutineKey({index, slot.generation}), static_cast<SnapshotId>(liveSlots_.size()));
        liveSlots_.push_back(index);
    }
}

Reference ScriptCapture::coroutine(CoroutineHandle handle)
{
    if (!handle.isValid()) return Reference::null(Domain::Coroutine);
    const std::uint64_t key = coroutineKey(handle);
    if (const auto found = liveCoroutines_.find(key); found != liveCoroutines_.end()) {
        return Reference::live(Domain::Coroutine, found->second);
    }
    bool created = false;
    return Reference::stale(Domain::Coroutine, assign(staleCoroutines_, key, created));
}

Result<Reference> ScriptCapture::token(const CompletionToken* token)
{
    if (token == nullptr) return Reference::null(Domain::Token);
    bool created = false;
    const SnapshotId id = assign(tokens_, static_cast<const void*>(token), created);
    if (created) {
        pendingTokens_.push_back(token);
        snapshot_.tokens.emplace_back();
    }
    return Reference::live(Domain::Token, id);
}

std::optional<SnapshotId> ScriptCapture::capturedToken(const CompletionToken* token) const
{
    const auto found = tokens_.find(static_cast<const void*>(token));
    if (found == tokens_.end()) return std::nullopt;
    return found->second;
}

Result<Reference> ScriptCapture::image(const std::shared_ptr<const Image>& image)
{
    if (!image) return Reference::null(Domain::Image);
    if (image->format() != PixelFormat::RGBA8) {
        return std::unexpected(ineligible("image", "only RGBA8 images can be captured"));
    }
    bool created = false;
    const SnapshotId id = assign(images_, static_cast<const void*>(image.get()), created);
    if (created) {
        pendingImages_.push_back(image);
        snapshot_.images.emplace_back();
    }
    return Reference::live(Domain::Image, id);
}

Result<Reference> ScriptCapture::behaviour(const std::shared_ptr<BehaviourInstance>& instance)
{
    if (!instance) return Reference::null(Domain::Behaviour);
    if (instance->globals().get() != globals_.get()) {
        return std::unexpected(ineligible("behaviour", "the instance belongs to another session's globals"));
    }
    bool created = false;
    const SnapshotId id = assign(behaviours_, static_cast<const void*>(instance.get()), created);
    if (created) {
        pendingBehaviours_.push_back(instance);
        snapshot_.behaviours.emplace_back();
    }
    return Reference::live(Domain::Behaviour, id);
}

Result<ValueRecord> ScriptCapture::value(const Value& value)
{
    ValueRecord record;
    record.type = value.type();
    switch (value.type()) {
    case ScriptType::None: break;
    case ScriptType::Bool: record.boolValue = value.asBool(); break;
    case ScriptType::Int: record.intValue = value.asInt(); break;
    case ScriptType::Float: record.x = value.asFloat(); break;
    case ScriptType::String: record.text = std::string(value.asString()); break;
    case ScriptType::Vec2:
        record.x = value.vec2X();
        record.y = value.vec2Y();
        break;
    case ScriptType::Enum:
        record.enumIndex = value.enumIndex();
        record.ordinal = value.enumOrdinal();
        break;
    case ScriptType::Actor:
    case ScriptType::Object:
    case ScriptType::Item:
    case ScriptType::Layer:
    case ScriptType::Interface:
    case ScriptType::Sound:
    case ScriptType::Room: {
        const Domain domain = *referenceDomain(value.type());
        if (value.asReference().isNull()) {
            record.reference = Reference::null(domain);
            break;
        }
        auto mapped = mapper_.captureReference(value.type(), value.asReference());
        if (!mapped) return std::unexpected(mapped.error());
        if (mapped->domain != domain || mapped->isNull()) {
            return std::unexpected(scriptInvalid({}, {}, concat("the host mapped a ", toString(value.type()),
                                                                " reference to a ", toString(mapped->domain), " reference")));
        }
        record.reference = *mapped;
        break;
    }
    case ScriptType::Coroutine: record.reference = coroutine(value.asCoroutine()); break;
    case ScriptType::Operation: {
        auto reference = token(value.asOperation());
        if (!reference) return std::unexpected(reference.error());
        record.reference = *reference;
        break;
    }
    case ScriptType::Array: {
        bool created = false;
        const ArrayObject* array = &value.asArray();
        const SnapshotId id = assign(arrays_, static_cast<const void*>(array), created);
        if (created) {
            pendingArrays_.push_back(array);
            snapshot_.arrays.emplace_back();
        }
        record.reference = Reference::live(Domain::Array, id);
        break;
    }
    case ScriptType::Image: {
        auto reference = image(value.asImage() != nullptr ? value.asImage()->shared() : nullptr);
        if (!reference) return std::unexpected(reference.error());
        record.reference = *reference;
        break;
    }
    default:
        return std::unexpected(scriptInvalid({}, {}, concat("a value of type ", toString(value.type()), " cannot be captured")));
    }
    return record;
}

Result<CoroutineRecord> ScriptCapture::captureCoroutine(std::size_t index)
{
    const auto& slot = scheduler_.slots_[index];
    const Coroutine& co = *slot.coroutine;
    const std::string name = concat("coroutine '", slot.function, "'");
    if (co.globals_.get() != globals_.get() || co.program_.get() != globals_->program().get()) {
        return std::unexpected(ineligible(name, "runs with global variables of its own"));
    }
    const Module& module = co.program_->module();
    CoroutineRecord record;
    record.suspendable = co.suspension_ == Suspension::Allowed;
    auto behaviourReference = behaviour(co.instance_);
    if (!behaviourReference) return std::unexpected(behaviourReference.error());
    record.behaviour = *behaviourReference;
    for (const CallFrame& frame : co.frames_) {
        record.frames.push_back({frame.function, frame.ip, frame.base, frame.returnRegister});
    }
    record.registers.reserve(co.registers_.size());
    for (const Value& value : co.registers_) {
        auto captured = this->value(value);
        if (!captured) return std::unexpected(captured.error());
        record.registers.push_back(std::move(*captured));
    }
    const CallFrame& innermost = co.frames_.back();
    const auto& code = module.functions[innermost.function].code;
    if (co.frames_.size() == 1 && innermost.ip == 0) {
        record.resume = ResumeKind::NotStarted;
    } else if (innermost.ip > 0 && innermost.ip <= code.size() && code[innermost.ip - 1].opcode == Opcode::CallNative) {
        record.resume = ResumeKind::AfterNative;
    } else {
        record.resume = ResumeKind::Preempted;
    }
    record.state = slot.state;
    record.timedWait = slot.timedWait;
    record.waitRemaining = slot.waitRemaining;
    if (slot.pause.key == pauseKeyGlobal) {
        record.pause.key = PauseRecord::Key::Global;
    } else if (slot.pause.key == pauseKeyGlobalUnpauseable) {
        record.pause.key = PauseRecord::Key::GlobalUnpauseable;
    } else {
        auto key = mapper_.capturePauseKey(slot.pause.key);
        if (!key) return std::unexpected(key.error());
        record.pause.key = PauseRecord::Key::Host;
        record.pause.hostKey = *key;
    }
    record.pause.override = slot.pause.override;
    if (slot.owner != noExecutionOwner) {
        auto owner = mapper_.captureOwner(slot.owner);
        if (!owner) return std::unexpected(owner.error());
        record.owner = *owner;
    }
    auto awaiting = token(slot.awaiting.get());
    if (!awaiting) return std::unexpected(awaiting.error());
    record.awaiting = *awaiting;
    record.awaitResultRegister = slot.awaitResultRegister;
    record.awaitImport = slot.awaitImport;
    record.abandonCancels = slot.abandonCancels;
    auto completion = token(slot.completion.get());
    if (!completion) return std::unexpected(completion.error());
    record.completion = *completion;
    record.budgetWarned = slot.budgetWarned;
    return record;
}

Status ScriptCapture::drain()
{
    std::size_t arrays = 0, images = 0, tokens = 0, behaviours = 0;
    std::uint64_t imageBytes = 0;
    while (arrays < pendingArrays_.size() || images < pendingImages_.size() || tokens < pendingTokens_.size() ||
           behaviours < pendingBehaviours_.size()) {
        for (; arrays < pendingArrays_.size(); ++arrays) {
            const ArrayObject* array = pendingArrays_[arrays];
            ArrayRecord record;
            record.element = array->elementType();
            record.values.reserve(array->values().size());
            for (const Value& value : array->values()) {
                auto captured = this->value(value);
                if (!captured) return std::unexpected(captured.error());
                record.values.push_back(std::move(*captured));
            }
            snapshot_.arrays[arrays] = std::move(record);
        }
        for (; images < pendingImages_.size(); ++images) {
            const Image& image = *pendingImages_[images];
            ImageRecord record;
            record.width = image.width();
            record.height = image.height();
            const std::size_t rowBytes = static_cast<std::size_t>(image.width()) * 4;
            imageBytes += static_cast<std::uint64_t>(rowBytes) * static_cast<std::uint64_t>(image.height());
            if (imageBytes > maxImageBytes) {
                return std::unexpected(scriptInvalid("images", {}, concat("the images exceed ", maxImageBytes, " bytes")));
            }
            record.pixels.resize(rowBytes * static_cast<std::size_t>(image.height()));
            for (int y = 0; y < image.height(); ++y) {
                const auto row = image.row(y);
                std::memcpy(record.pixels.data() + rowBytes * static_cast<std::size_t>(y), row.data(), rowBytes);
            }
            snapshot_.images[images] = std::move(record);
        }
        for (; tokens < pendingTokens_.size(); ++tokens) {
            const CompletionToken* token = pendingTokens_[tokens];
            TokenRecord record;
            record.state = token->state();
            record.delivered = token->isDelivered();
            record.awaitable = token->isAwaitable();
            record.notAwaitableMessage = token->notAwaitableMessage();
            auto result = value(token->result());
            if (!result) return std::unexpected(result.error());
            record.result = std::move(*result);
            if (const ScriptError* error = token->failure()) record.error = *error;
            record.cancelReason = token->cancelReason();
            snapshot_.tokens[tokens] = std::move(record);
        }
        for (; behaviours < pendingBehaviours_.size(); ++behaviours) {
            const std::shared_ptr<BehaviourInstance> instance = pendingBehaviours_[behaviours];
            BehaviourRecord record;
            record.behaviour = instance->behaviour();
            auto self = value(instance->self());
            if (!self) return std::unexpected(self.error());
            record.self = std::move(*self);
            for (std::size_t i = 0; i < instance->size(); ++i) {
                auto variable = value(instance->value(i));
                if (!variable) return std::unexpected(variable.error());
                record.variables.push_back(std::move(*variable));
            }
            record.expired = instance->isExpired();
            snapshot_.behaviours[behaviours] = std::move(record);
        }
    }
    return {};
}

Result<ScriptSnapshot> ScriptCapture::finish()
{
    if (!status_) return std::unexpected(status_.error());
    if (finished_) return makeError(ErrorCode::InvalidState, "The script capture has already finished");
    finished_ = true;
    for (const std::size_t slot : liveSlots_) {
        auto record = captureCoroutine(slot);
        if (!record) return std::unexpected(record.error());
        snapshot_.coroutines.push_back(std::move(*record));
    }
    for (std::size_t i = 0; i < globals_->size(); ++i) {
        auto global = value(globals_->value(i));
        if (!global) return std::unexpected(global.error());
        snapshot_.globals.push_back(std::move(*global));
    }
    if (auto drained = drain(); !drained) return std::unexpected(drained.error());
    snapshot_.staleCoroutines = static_cast<std::uint32_t>(std::min<std::size_t>(staleCoroutines_.size(), 0xFFFFFFFFu));
    snapshot_.timeNanoseconds = scheduler_.timeNanoseconds();
    for (const auto& [what, count] : {std::pair<const char*, std::size_t>{"arrays", snapshot_.arrays.size()},
                                      {"images", snapshot_.images.size()},
                                      {"tokens", snapshot_.tokens.size()},
                                      {"behaviours", snapshot_.behaviours.size()},
                                      {"coroutines", snapshot_.coroutines.size()},
                                      {"stale coroutines", staleCoroutines_.size()}}) {
        if (auto checked = checkCount(subsystem, what, count); !checked) return std::unexpected(checked.error());
    }
    return std::move(snapshot_);
}

// --- validation ------------------------------------------------------------------------------------

namespace {

class Validator {
public:
    Validator(const ScriptSnapshot& snapshot, const Program& program, const ReferenceShape& hostShape,
              const SchedulerSettings& settings)
        : snapshot_(snapshot)
        , program_(program)
        , module_(program.module())
        , settings_(settings)
        , shape_(hostShape)
    {
        const auto set = [&](Domain domain, std::size_t live, std::size_t stale) {
            shape_.live[domainIndex(domain)] = live;
            shape_.stale[domainIndex(domain)] = stale;
        };
        set(Domain::Array, snapshot.arrays.size(), 0);
        set(Domain::Image, snapshot.images.size(), 0);
        set(Domain::Token, snapshot.tokens.size(), 0);
        set(Domain::Behaviour, snapshot.behaviours.size(), 0);
        set(Domain::Coroutine, snapshot.coroutines.size(), snapshot.staleCoroutines);
    }

    Status run()
    {
        for (const auto& [what, count] : {std::pair<const char*, std::size_t>{"arrays", snapshot_.arrays.size()},
                                          {"images", snapshot_.images.size()},
                                          {"tokens", snapshot_.tokens.size()},
                                          {"behaviours", snapshot_.behaviours.size()},
                                          {"coroutines", snapshot_.coroutines.size()},
                                          {"stale coroutines", snapshot_.staleCoroutines}}) {
            if (auto checked = checkCount(subsystem, what, count); !checked) return checked;
        }
        if (snapshot_.timeNanoseconds < 0) return fail("scheduler", "timeNanoseconds", "negative clock");
        // Arrays first: typing a value of array type reads its array's element type.
        if (auto status = checkArrays(); !status) return status;
        if (auto status = checkImages(); !status) return status;
        if (auto status = checkTokens(); !status) return status;
        if (auto status = checkBehaviours(); !status) return status;
        if (auto status = checkGlobals(); !status) return status;
        for (std::size_t i = 0; i < snapshot_.coroutines.size(); ++i) {
            if (auto status = checkCoroutine(i); !status) return status;
        }
        return {};
    }

    // A value the host keeps: its references, and its type when one is declared.
    Status checkHostValue(const ValueRecord& value, std::optional<TypeRef> declared, const std::string& record,
                          const std::string& field) const
    {
        if (!declared) return checkValue(value, record, field);
        return checkTyped(value, *declared, false, record, field);
    }

private:
    static Status fail(std::string record, std::string field, std::string message)
    {
        return std::unexpected(scriptInvalid(std::move(record), std::move(field), std::move(message)));
    }

    Status checkValue(const ValueRecord& value, const std::string& record, const std::string& field) const
    {
        const auto reference = [&](Domain domain, bool nullAllowed) {
            return checkReference(shape_, value.reference, domain, nullAllowed, subsystem, record, field);
        };
        switch (value.type) {
        case ScriptType::None:
        case ScriptType::Bool:
        case ScriptType::Int:
        case ScriptType::Float:
        case ScriptType::Vec2: return {};
        case ScriptType::String:
            if (value.text.size() > settings_.limits.maxStringLength) {
                return fail(record, field, concat("a string of ", value.text.size(), " bytes exceeds the limit"));
            }
            return {};
        case ScriptType::Enum:
            if (value.enumIndex >= module_.enums.size()) return fail(record, field, concat("unknown enum ", value.enumIndex));
            if (value.ordinal >= module_.enums[value.enumIndex].members.size()) {
                return fail(record, field, concat("ordinal ", value.ordinal, " out of range for enum '",
                                                  module_.string(module_.enums[value.enumIndex].nameIndex), "'"));
            }
            return {};
        case ScriptType::Actor:
        case ScriptType::Object:
        case ScriptType::Item:
        case ScriptType::Layer:
        case ScriptType::Interface:
        case ScriptType::Sound:
        case ScriptType::Room: return reference(*referenceDomain(value.type), true);
        case ScriptType::Coroutine: return reference(Domain::Coroutine, true);
        case ScriptType::Operation: return reference(Domain::Token, true);
        case ScriptType::Array: return reference(Domain::Array, false);
        case ScriptType::Image: return reference(Domain::Image, true);
        default: return fail(record, field, concat("values of type ", toString(value.type), " do not exist"));
        }
    }

    // As Value::matches, on a record whose references were checked.
    [[nodiscard]] bool matches(const ValueRecord& value, TypeRef declared) const
    {
        switch (declared.kind) {
        case ScriptType::Any: return value.type != ScriptType::None;
        case ScriptType::Entity: return isEntityReference(value.type) && value.type != ScriptType::Entity;
        case ScriptType::Enum: return value.type == ScriptType::Enum && value.enumIndex == declared.enumIndex;
        case ScriptType::Array:
            return value.type == ScriptType::Array && value.reference.state == Reference::State::Live &&
                   snapshot_.arrays[value.reference.id].element == declared.elementType();
        default: return value.type == declared.kind;
        }
    }

    Status checkTyped(const ValueRecord& value, TypeRef declared, bool noneAllowed, const std::string& record,
                      const std::string& field) const
    {
        if (auto status = checkValue(value, record, field); !status) return status;
        if (noneAllowed && value.type == ScriptType::None) return {};
        if (!matches(value, declared)) {
            return fail(record, field, concat("a ", toString(value.type), " value where ", formatType(module_, declared),
                                              " is declared"));
        }
        return {};
    }

    Status checkVariables(const std::vector<ValueRecord>& values, const std::vector<VariableEntry>& declared,
                          const std::string& record) const
    {
        if (values.size() != declared.size()) {
            return fail(record, "variables", concat(values.size(), " values for ", declared.size(), " declared variables"));
        }
        for (std::size_t i = 0; i < values.size(); ++i) {
            if (auto status = checkTyped(values[i], declared[i].type, false, record, module_.string(declared[i].nameIndex));
                !status) {
                return status;
            }
        }
        return {};
    }

    Status checkGlobals() const { return checkVariables(snapshot_.globals, module_.globals, "globals"); }

    Status checkArrays() const
    {
        for (std::size_t i = 0; i < snapshot_.arrays.size(); ++i) {
            const ArrayRecord& array = snapshot_.arrays[i];
            const std::string record = concat("array ", i);
            const TypeRef element = array.element;
            if (!isArrayElement(element.kind) || element.elementKind != ScriptType::None ||
                (element.kind == ScriptType::Enum ? element.enumIndex >= module_.enums.size() : element.enumIndex != 0)) {
                return fail(record, "element", "not an array element type");
            }
            if (auto checked = checkCount(subsystem, concat(record, " values"), array.values.size()); !checked) return checked;
            for (std::size_t v = 0; v < array.values.size(); ++v) {
                if (auto status = checkTyped(array.values[v], element, false, record, concat("values[", v, "]")); !status) {
                    return status;
                }
            }
        }
        return {};
    }

    Status checkImages() const
    {
        std::uint64_t total = 0;
        for (std::size_t i = 0; i < snapshot_.images.size(); ++i) {
            const ImageRecord& image = snapshot_.images[i];
            const std::string record = concat("image ", i);
            if (image.width <= 0 || image.height <= 0 || image.width > Image::maxDimension || image.height > Image::maxDimension) {
                return fail(record, "size", concat("invalid size ", image.width, "x", image.height));
            }
            const std::uint64_t bytes = static_cast<std::uint64_t>(image.width) * static_cast<std::uint64_t>(image.height) * 4;
            if (image.pixels.size() != bytes) {
                return fail(record, "pixels", concat(image.pixels.size(), " bytes for ", bytes));
            }
            total += bytes;
            if (total > maxImageBytes) return fail(record, "pixels", concat("the images exceed ", maxImageBytes, " bytes"));
        }
        return {};
    }

    Status checkTokens() const
    {
        for (std::size_t i = 0; i < snapshot_.tokens.size(); ++i) {
            const TokenRecord& token = snapshot_.tokens[i];
            const std::string record = concat("token ", i);
            using State = CompletionToken::State;
            if (token.state > State::Cancelled) return fail(record, "state", "unknown state");
            if (token.state == State::Pending && token.delivered) return fail(record, "delivered", "a pending token was delivered");
            if ((token.state == State::Failed) != token.error.has_value()) {
                return fail(record, "error", "only a failed token has an error");
            }
            if (token.state != State::Cancelled && !token.cancelReason.empty()) {
                return fail(record, "cancelReason", "only a cancelled token has a reason");
            }
            if (auto status = checkValue(token.result, record, "result"); !status) return status;
        }
        return {};
    }

    Status checkBehaviours() const
    {
        for (std::size_t i = 0; i < snapshot_.behaviours.size(); ++i) {
            const BehaviourRecord& behaviour = snapshot_.behaviours[i];
            const std::string record = concat("behaviour ", i);
            if (behaviour.behaviour >= module_.behaviours.size()) {
                return fail(record, "behaviour", concat("unknown behaviour ", behaviour.behaviour));
            }
            const BehaviourEntry& entry = module_.behaviours[behaviour.behaviour];
            const ScriptType self = behaviourSelfType(entry.kind);
            if (auto status = checkValue(behaviour.self, record, "self"); !status) return status;
            if (behaviour.self.type != self || (self != ScriptType::None && behaviour.self.reference.isNull())) {
                return fail(record, "self", concat("a ", toString(entry.kind), " behaviour runs for a non-null ",
                                                   toString(self), ", not a ", toString(behaviour.self.type)));
            }
            if (auto status = checkVariables(behaviour.variables, entry.variables, record); !status) return status;
        }
        return {};
    }

    Status checkCoroutine(std::size_t index)
    {
        const CoroutineRecord& co = snapshot_.coroutines[index];
        const std::string record = coroutineName(index);
        const auto& functions = module_.functions;
        if (co.frames.empty()) return fail(record, "frames", "no frames");
        if (co.frames.size() > settings_.limits.maxCallDepth) {
            return fail(record, "frames", concat(co.frames.size(), " frames exceed the call depth limit"));
        }
        if (auto status = checkReference(shape_, co.behaviour, Domain::Behaviour, true, subsystem, record, "behaviour");
            !status) {
            return status;
        }
        // Frames: each caller is suspended in the Call of the next frame's function.
        std::uint64_t expectedBase = 0;
        for (std::size_t f = 0; f < co.frames.size(); ++f) {
            const FrameRecord& frame = co.frames[f];
            const std::string field = concat("frames[", f, "]");
            if (frame.function >= functions.size()) return fail(record, field, concat("unknown function ", frame.function));
            const Function& function = functions[frame.function];
            if (frame.base != expectedBase) return fail(record, concat(field, ".base"), "does not follow the caller's registers");
            if (frame.ip >= function.code.size()) return fail(record, concat(field, ".ip"), "outside the function");
            if (const auto behaviour = program_.behaviourOf(frame.function)) {
                if (co.behaviour.state != Reference::State::Live ||
                    snapshot_.behaviours[co.behaviour.id].behaviour != *behaviour) {
                    return fail(record, field, "a behaviour's function runs without an instance of its behaviour");
                }
            }
            if (f == 0) {
                if (frame.returnRegister != noRegister32) return fail(record, concat(field, ".returnRegister"), "the entry frame returns nowhere");
            }
            if (f + 1 < co.frames.size()) {
                const FrameRecord& callee = co.frames[f + 1];
                if (frame.ip == 0) return fail(record, concat(field, ".ip"), "a caller must be after its call");
                const Instruction& call = function.code[frame.ip - 1];
                if (call.opcode != Opcode::Call || call.b != callee.function) {
                    return fail(record, concat(field, ".ip"), "a caller is not suspended in a call of the next frame");
                }
                const std::uint32_t returnRegister = call.a == noRegister ? noRegister32 : frame.base + call.a;
                if (callee.returnRegister != returnRegister) {
                    return fail(record, concat("frames[", f + 1, "].returnRegister"), "does not match the caller's call");
                }
            }
            expectedBase += function.registerCount();
        }
        if (expectedBase > settings_.limits.maxRegisters) return fail(record, "registers", "exceed the register limit");
        if (co.registers.size() != expectedBase) {
            return fail(record, "registers", concat(co.registers.size(), " registers for frames that use ", expectedBase));
        }
        for (const FrameRecord& frame : co.frames) {
            const Function& function = functions[frame.function];
            for (std::size_t r = 0; r < function.registerCount(); ++r) {
                const std::size_t absolute = frame.base + r;
                if (auto status = checkTyped(co.registers[absolute], function.registerTypes[r], true, record,
                                             concat("registers[", absolute, "]"));
                    !status) {
                    return status;
                }
            }
        }
        // The innermost frame's continuation.
        const FrameRecord& innermost = co.frames.back();
        const Function& current = functions[innermost.function];
        const Instruction* native = innermost.ip > 0 && current.code[innermost.ip - 1].opcode == Opcode::CallNative
                                        ? &current.code[innermost.ip - 1]
                                        : nullptr;
        switch (co.resume) {
        case ResumeKind::NotStarted:
            if (co.frames.size() != 1 || innermost.ip != 0) return fail(record, "resume", "a coroutine that has not started is at its entry");
            break;
        case ResumeKind::AfterNative:
            if (native == nullptr) return fail(record, "resume", "not after a native call");
            break;
        case ResumeKind::Preempted:
            if (settings_.budgetPolicy != BudgetPolicy::Preempt) {
                return fail(record, "resume", "preempted coroutines need BudgetPolicy::Preempt");
            }
            break;
        default: return fail(record, "resume", "unknown resume kind");
        }
        if (!co.suspendable && (co.resume != ResumeKind::NotStarted || co.state != CoroutineState::Ready)) {
            return fail(record, "suspendable", "a coroutine that cannot suspend has not started");
        }
        // Pause context and owner.
        if (co.pause.key > PauseRecord::Key::Host) return fail(record, "pause.key", "unknown key");
        if (co.pause.key == PauseRecord::Key::Host) {
            if (auto status = checkReference(shape_, co.pause.hostKey, Domain::PauseKey, false, subsystem, record, "pause.key");
                !status) {
                return status;
            }
        } else if (!co.pause.hostKey.isNull()) {
            return fail(record, "pause.key", "a reserved key has no host key");
        }
        if (auto status = checkReference(shape_, co.owner, Domain::Owner, true, subsystem, record, "owner"); !status) {
            return status;
        }
        // Wait state.
        if (auto status = checkReference(shape_, co.awaiting, Domain::Token, true, subsystem, record, "awaiting"); !status) {
            return status;
        }
        if (auto status = checkReference(shape_, co.completion, Domain::Token, true, subsystem, record, "completion"); !status) {
            return status;
        }
        const TokenRecord* awaited = co.awaiting.isNull() ? nullptr : &snapshot_.tokens[co.awaiting.id];
        const bool resultRegister = co.awaitResultRegister != noRegister32;
        using State = CompletionToken::State;
        if (co.state == CoroutineState::Waiting) {
            if (co.resume != ResumeKind::AfterNative) return fail(record, "state", "a waiting coroutine is after a native call");
            if (co.timedWait) {
                if (co.waitRemaining < 0) return fail(record, "waitRemaining", "negative");
                if (awaited != nullptr || resultRegister) return fail(record, "awaiting", "a timed wait awaits no operation");
            } else {
                if (awaited == nullptr) return fail(record, "awaiting", "a waiting coroutine waits for a time or an operation");
                if (awaited->delivered) return fail(record, "awaiting", "the awaited operation was delivered to a waiting coroutine");
                if (!awaited->awaitable) return fail(record, "awaiting", "the operation cannot be awaited");
            }
        } else if (co.state == CoroutineState::Ready) {
            if (co.timedWait) return fail(record, "timedWait", "a ready coroutine does not wait");
            if (awaited != nullptr) {
                const bool continues = awaited->delivered && ((awaited->state == State::Completed && resultRegister) ||
                                                              awaited->state == State::Failed);
                if (!continues) return fail(record, "awaiting", "a ready coroutine keeps only a delivered result or failure");
            } else if (resultRegister) {
                return fail(record, "awaitResultRegister", "no awaited operation");
            }
        } else {
            return fail(record, "state", concat("a ", toString(co.state), " coroutine cannot be restored"));
        }
        if (awaited != nullptr) {
            if (native == nullptr || co.resume != ResumeKind::AfterNative) {
                return fail(record, "awaiting", "only a native call awaits an operation");
            }
            const bool hasResult = module_.imports[native->b].returnType.kind != ScriptType::None;
            if (hasResult != resultRegister) return fail(record, "awaitResultRegister", "does not match the awaiting native");
            if (resultRegister && (co.awaitImport != native->b || native->a == noRegister ||
                                   co.awaitResultRegister != innermost.base + native->a)) {
                return fail(record, "awaitResultRegister", "does not match the awaiting native");
            }
            // A recorded result is checked as the waiter would check it when it continues.
            if (resultRegister && awaited->state == State::Completed) {
                const TypeRef declared = module_.imports[native->b].returnType;
                const ValueRecord& payload = awaited->result;
                const bool fits = declared.kind == ScriptType::Enum
                                      ? payload.type == ScriptType::Enum &&
                                            payload.ordinal < module_.enums[declared.enumIndex].members.size()
                                      : matches(payload, declared);
                if (!fits) {
                    return fail(record, "awaiting", concat("the operation's result does not fit ",
                                                           formatType(module_, declared)));
                }
            }
        }
        if (!co.completion.isNull()) {
            const TokenRecord& completion = snapshot_.tokens[co.completion.id];
            if (completion.state != State::Pending) return fail(record, "completion", "the invocation completion is resolved");
            if (!completions_.insert(co.completion.id).second) {
                return fail(record, "completion", "the invocation completion belongs to another coroutine");
            }
        }
        return {};
    }

    const ScriptSnapshot& snapshot_;
    const Program& program_;
    const Module& module_;
    const SchedulerSettings& settings_;
    ReferenceShape shape_;
    std::set<SnapshotId> completions_;
};

} // namespace

Status validateScriptSnapshot(const ScriptSnapshot& snapshot, const Program& program, const ReferenceShape& hostShape,
                              const SchedulerSettings& settings)
{
    return Validator(snapshot, program, hostShape, settings).run();
}

Status validateHostValue(const ScriptSnapshot& snapshot, const Program& program, const ReferenceShape& hostShape,
                         const SchedulerSettings& settings, const ValueRecord& value, std::optional<TypeRef> declared,
                         const std::string& record, const std::string& field)
{
    return Validator(snapshot, program, hostShape, settings).checkHostValue(value, declared, record, field);
}

// --- restoration -----------------------------------------------------------------------------------

ScriptRestore::ScriptRestore(const ScriptSnapshot& snapshot, std::shared_ptr<GlobalState> globals, RestoreMapper& mapper)
    : snapshot_(snapshot)
    , globals_(std::move(globals))
    , mapper_(mapper)
    , behaviours_(snapshot.behaviours.size())
{
}

Status ScriptRestore::bindBehaviour(SnapshotId id, std::shared_ptr<BehaviourInstance> instance)
{
    const std::string record = concat("behaviour ", id);
    if (prepared_) return std::unexpected(Error{ErrorCode::InvalidState, "Behaviours are bound before prepare()"});
    if (id >= behaviours_.size()) return std::unexpected(scriptInvalid(record, {}, "no such behaviour record"));
    if (!instance || instance->globals() != globals_ || instance->behaviour() != snapshot_.behaviours[id].behaviour) {
        return std::unexpected(scriptInvalid(record, {}, "the instance is not of the recorded behaviour"));
    }
    if (behaviours_[id]) return std::unexpected(scriptInvalid(record, {}, "bound twice"));
    behaviours_[id] = std::move(instance);
    return {};
}

Status ScriptRestore::prepare(const ScriptScheduler& scheduler)
{
    if (prepared_ || !globals_) return std::unexpected(Error{ErrorCode::InvalidState, "The script restoration cannot prepare"});
    auto planned = scheduler.plannedRestoreHandles(snapshot_.coroutines.size());
    if (!planned) return std::unexpected(Error{ErrorCode::InvalidState, "The scheduler still has coroutines"});
    handles_ = std::move(*planned);
    // Objects first (empty), then their contents: contents refer to each other by id.
    images_.reserve(snapshot_.images.size());
    for (std::size_t i = 0; i < snapshot_.images.size(); ++i) {
        const ImageRecord& record = snapshot_.images[i];
        auto image = Image::create(Extent2D{record.width, record.height}, PixelFormat::RGBA8);
        if (!image) return std::unexpected(image.error());
        if (image->pixels().size() != record.pixels.size()) {
            return std::unexpected(scriptInvalid(concat("image ", i), "pixels", "size mismatch"));
        }
        std::copy(record.pixels.begin(), record.pixels.end(), image->pixels().begin());
        images_.push_back(std::make_shared<const Image>(std::move(*image)));
    }
    tokens_.reserve(snapshot_.tokens.size());
    for (std::size_t i = 0; i < snapshot_.tokens.size(); ++i) tokens_.push_back(CompletionToken::create());
    arrays_.reserve(snapshot_.arrays.size());
    for (const ArrayRecord& record : snapshot_.arrays) arrays_.push_back(Value::fromArray(record.element));
    prepared_ = true; // value() may run from here on.

    for (std::size_t i = 0; i < snapshot_.arrays.size(); ++i) {
        ArrayObject& array = arrays_[i].asArray();
        for (const ValueRecord& record : snapshot_.arrays[i].values) {
            auto value = this->value(record);
            if (!value) return std::unexpected(value.error());
            if (!array.append(*value)) return std::unexpected(scriptInvalid(concat("array ", i), "values", "wrong element type"));
        }
    }
    for (std::size_t i = 0; i < snapshot_.tokens.size(); ++i) {
        if (auto filled = fillToken(i); !filled) return filled;
    }
    for (std::size_t i = 0; i < snapshot_.behaviours.size(); ++i) {
        const BehaviourRecord& record = snapshot_.behaviours[i];
        const std::string name = concat("behaviour ", i);
        auto self = value(record.self);
        if (!self) return std::unexpected(self.error());
        if (behaviours_[i]) {
            const Value& bound = behaviours_[i]->self();
            if (bound.type() != self->type() || (bound.type() != ScriptType::None && !equalReferences(bound, *self))) {
                return std::unexpected(scriptInvalid(name, "self", "the bound instance runs for another entity"));
            }
        } else {
            auto created = BehaviourInstance::create(globals_, record.behaviour, std::move(*self));
            if (!created) return std::unexpected(created.error());
            behaviours_[i] = std::move(*created);
        }
        BehaviourInstance& instance = *behaviours_[i];
        if (instance.size() != record.variables.size()) {
            return std::unexpected(scriptInvalid(name, "variables", "layout mismatch"));
        }
        for (std::size_t v = 0; v < record.variables.size(); ++v) {
            auto variable = value(record.variables[v]);
            if (!variable) return std::unexpected(variable.error());
            instance.value(v) = std::move(*variable);
        }
        if (record.expired) instance.expire();
    }
    if (globals_->size() != snapshot_.globals.size()) {
        return std::unexpected(scriptInvalid("globals", {}, "layout mismatch"));
    }
    for (std::size_t i = 0; i < snapshot_.globals.size(); ++i) {
        auto global = value(snapshot_.globals[i]);
        if (!global) return std::unexpected(global.error());
        globals_->value(i) = std::move(*global);
    }

    const std::shared_ptr<const Program>& program = globals_->program();
    coroutines_.reserve(snapshot_.coroutines.size());
    for (const CoroutineRecord& record : snapshot_.coroutines) {
        ScriptScheduler::RestoredCoroutine restored;
        std::unique_ptr<Coroutine> co(new Coroutine());
        co->program_ = program;
        co->globals_ = globals_;
        if (!record.behaviour.isNull()) {
            auto instance = behaviour(record.behaviour);
            if (!instance) return std::unexpected(instance.error());
            co->instance_ = std::move(*instance);
        }
        co->entry_ = program->functionDisplayName(record.frames.front().function);
        co->limits_ = scheduler.settings().limits;
        co->suspension_ = record.suspendable ? Suspension::Allowed : Suspension::Forbidden;
        co->frames_.reserve(record.frames.size());
        for (const FrameRecord& frame : record.frames) {
            co->frames_.push_back({frame.function, frame.ip, frame.base, frame.returnRegister});
        }
        co->registers_.reserve(record.registers.size());
        for (const ValueRecord& register_ : record.registers) {
            auto value = this->value(register_);
            if (!value) return std::unexpected(value.error());
            co->registers_.push_back(std::move(*value));
        }
        restored.coroutine = std::move(co);
        restored.state = record.state;
        restored.timedWait = record.timedWait;
        restored.waitRemaining = record.waitRemaining;
        switch (record.pause.key) {
        case PauseRecord::Key::Global: restored.pause.key = pauseKeyGlobal; break;
        case PauseRecord::Key::GlobalUnpauseable: restored.pause.key = pauseKeyGlobalUnpauseable; break;
        case PauseRecord::Key::Host: {
            auto key = mapper_.restorePauseKey(record.pause.hostKey);
            if (!key) return std::unexpected(key.error());
            restored.pause.key = *key;
            break;
        }
        }
        restored.pause.override = record.pause.override;
        if (!record.owner.isNull()) {
            auto owner = mapper_.restoreOwner(record.owner);
            if (!owner) return std::unexpected(owner.error());
            restored.owner = *owner;
        }
        auto awaiting = token(record.awaiting);
        if (!awaiting) return std::unexpected(awaiting.error());
        restored.awaiting = std::move(*awaiting);
        restored.awaitResultRegister = record.awaitResultRegister;
        restored.awaitImport = record.awaitImport;
        restored.abandonCancels = record.abandonCancels;
        auto completion = token(record.completion);
        if (!completion) return std::unexpected(completion.error());
        restored.completion = std::move(*completion);
        restored.budgetWarned = record.budgetWarned;
        coroutines_.push_back(std::move(restored));
    }
    return {};
}

Status ScriptRestore::fillToken(std::size_t index)
{
    const TokenRecord& record = snapshot_.tokens[index];
    CompletionToken& token = *tokens_[index];
    auto result = value(record.result);
    if (!result) return std::unexpected(result.error());
    token.state_ = record.state;
    token.delivered_ = record.delivered;
    token.awaitable_ = record.awaitable;
    token.notAwaitable_ = record.notAwaitableMessage;
    token.result_ = std::move(*result);
    token.error_ = record.error ? std::make_unique<ScriptError>(*record.error) : nullptr;
    token.reason_ = record.cancelReason;
    return {};
}

Result<Value> ScriptRestore::value(const ValueRecord& record)
{
    if (!prepared_) return makeError(ErrorCode::InvalidState, "The script restoration is not prepared");
    switch (record.type) {
    case ScriptType::None: return Value::none();
    case ScriptType::Bool: return Value::fromBool(record.boolValue);
    case ScriptType::Int: return Value::fromInt(record.intValue);
    case ScriptType::Float: return Value::fromFloat(record.x);
    case ScriptType::String: return Value::fromString(record.text);
    case ScriptType::Vec2: return Value::fromVec2(record.x, record.y);
    case ScriptType::Enum: return Value::fromEnum(record.enumIndex, record.ordinal);
    case ScriptType::Actor:
    case ScriptType::Object:
    case ScriptType::Item:
    case ScriptType::Layer:
    case ScriptType::Interface:
    case ScriptType::Sound:
    case ScriptType::Room: {
        if (record.reference.isNull()) return entityValue(record.type, {});
        auto restored = mapper_.restoreReference(record.type, record.reference);
        if (!restored) return std::unexpected(restored.error());
        return entityValue(record.type, *restored);
    }
    case ScriptType::Coroutine: {
        auto handle = coroutine(record.reference);
        if (!handle) return std::unexpected(handle.error());
        return Value::fromCoroutine(*handle);
    }
    case ScriptType::Operation: {
        auto restored = token(record.reference);
        if (!restored) return std::unexpected(restored.error());
        return Value::fromOperation(*restored);
    }
    case ScriptType::Array:
        if (record.reference.domain != Domain::Array || record.reference.state != Reference::State::Live ||
            record.reference.id >= arrays_.size()) {
            return std::unexpected(scriptInvalid({}, {}, "invalid array reference"));
        }
        return arrays_[record.reference.id];
    case ScriptType::Image: {
        auto restored = image(record.reference);
        if (!restored) return std::unexpected(restored.error());
        return *restored ? Value::fromImage(std::move(*restored)) : Value::nullImage();
    }
    default: return std::unexpected(scriptInvalid({}, {}, concat("values of type ", toString(record.type), " do not exist")));
    }
}

Result<CompletionRef> ScriptRestore::token(const Reference& reference)
{
    if (reference.domain != Domain::Token) return std::unexpected(scriptInvalid({}, {}, "not a token reference"));
    if (reference.isNull()) return CompletionRef{};
    if (!prepared_ || reference.state != Reference::State::Live || reference.id >= tokens_.size()) {
        return std::unexpected(scriptInvalid({}, {}, concat("invalid token reference ", reference.id)));
    }
    return tokens_[reference.id];
}

Result<std::shared_ptr<const Image>> ScriptRestore::image(const Reference& reference)
{
    if (reference.domain != Domain::Image) return std::unexpected(scriptInvalid({}, {}, "not an image reference"));
    if (reference.isNull()) return std::shared_ptr<const Image>{};
    if (!prepared_ || reference.state != Reference::State::Live || reference.id >= images_.size()) {
        return std::unexpected(scriptInvalid({}, {}, concat("invalid image reference ", reference.id)));
    }
    return images_[reference.id];
}

Result<std::shared_ptr<BehaviourInstance>> ScriptRestore::behaviour(const Reference& reference)
{
    if (reference.domain != Domain::Behaviour) return std::unexpected(scriptInvalid({}, {}, "not a behaviour reference"));
    if (reference.isNull()) return std::shared_ptr<BehaviourInstance>{};
    if (!prepared_ || reference.state != Reference::State::Live || reference.id >= behaviours_.size() ||
        !behaviours_[reference.id]) {
        return std::unexpected(scriptInvalid({}, {}, concat("invalid behaviour reference ", reference.id)));
    }
    return behaviours_[reference.id];
}

Result<CoroutineHandle> ScriptRestore::coroutine(const Reference& reference)
{
    if (reference.domain != Domain::Coroutine) return std::unexpected(scriptInvalid({}, {}, "not a coroutine reference"));
    switch (reference.state) {
    case Reference::State::Null: return CoroutineHandle{};
    case Reference::State::Live:
        if (!prepared_ || reference.id >= handles_.size()) break;
        return handles_[reference.id];
    case Reference::State::Stale:
        if (reference.id >= snapshot_.staleCoroutines) break;
        return staleCoroutineHandle(reference.id);
    }
    return std::unexpected(scriptInvalid({}, {}, concat("invalid coroutine reference ", reference.id)));
}

Status ScriptRestore::commit(ScriptScheduler& scheduler)
{
    if (!prepared_ || committed_) return std::unexpected(Error{ErrorCode::InvalidState, "The script restoration cannot commit"});
    committed_ = true;
    auto handles = scheduler.restoreCoroutines(std::move(coroutines_), snapshot_.timeNanoseconds);
    if (!handles) return std::unexpected(handles.error());
    if (*handles != handles_) {
        return std::unexpected(toError(Diagnostic{DiagnosticKind::Fatal, subsystem, {}, {},
                                                  "the scheduler changed between prepare and commit"}));
    }
    return {};
}

} // namespace schuimm::script::snapshot
