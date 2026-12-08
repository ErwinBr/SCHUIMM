#include "Script/Runtime/Snapshot.h"

#include "Core/Common/StringBuilder.h"

namespace schuimm::script::snapshot {

namespace {

std::size_t index(Domain domain) noexcept { return static_cast<std::size_t>(domain); }

} // namespace

const char* toString(Domain domain) noexcept
{
    switch (domain) {
    case Domain::Array: return "array";
    case Domain::Image: return "image";
    case Domain::Token: return "token";
    case Domain::Behaviour: return "behaviour";
    case Domain::Coroutine: return "coroutine";
    case Domain::Owner: return "owner";
    case Domain::Actor: return "actor";
    case Domain::Object: return "object";
    case Domain::Interface: return "interface";
    case Domain::Item: return "item";
    case Domain::Sound: return "sound";
    case Domain::Room: return "room";
    case Domain::PauseKey: return "pause key";
    case Domain::MovementRequest: return "movement request";
    case Domain::Layer: return "layer";
    }
    return "unknown";
}

const char* toString(DiagnosticKind kind) noexcept
{
    switch (kind) {
    case DiagnosticKind::Ineligible: return "ineligible";
    case DiagnosticKind::Invalid: return "invalid";
    case DiagnosticKind::Incompatible: return "incompatible";
    case DiagnosticKind::ResourceFailure: return "resource failure";
    case DiagnosticKind::Fatal: return "fatal";
    }
    return "unknown";
}

Error toError(const Diagnostic& diagnostic, ErrorCode code)
{
    std::string text = concat("snapshot ", toString(diagnostic.kind), ": ", diagnostic.subsystem);
    if (!diagnostic.record.empty()) text += concat(": ", diagnostic.record);
    if (!diagnostic.field.empty()) text += concat(": ", diagnostic.field);
    text += concat(": ", diagnostic.message);
    if (code == ErrorCode::Unknown) {
        switch (diagnostic.kind) {
        case DiagnosticKind::Ineligible: code = ErrorCode::InvalidState; break;
        case DiagnosticKind::Invalid: code = ErrorCode::InvalidData; break;
        case DiagnosticKind::Incompatible: code = ErrorCode::Incompatible; break;
        case DiagnosticKind::ResourceFailure: code = ErrorCode::NotFound; break;
        case DiagnosticKind::Fatal: code = ErrorCode::InvalidState; break;
        }
    }
    return Error{code, std::move(text)};
}

Error invalid(std::string subsystem, std::string record, std::string field, std::string message)
{
    return toError(Diagnostic{DiagnosticKind::Invalid, std::move(subsystem), std::move(record), std::move(field),
                              std::move(message)});
}

Status checkCount(std::string_view subsystem, std::string_view what, std::size_t count)
{
    if (count > maxRecordsPerDomain) {
        return std::unexpected(invalid(std::string(subsystem), {}, std::string(what),
                                       concat(count, " records exceed the limit of ", maxRecordsPerDomain)));
    }
    return {};
}

Reference CaptureIdentities::live(Domain domain, std::uint64_t key, bool* created)
{
    auto& ids = live_[index(domain)].ids;
    const auto [it, inserted] = ids.try_emplace(key, static_cast<SnapshotId>(ids.size()));
    if (created != nullptr) *created = inserted;
    return Reference::live(domain, it->second);
}

Reference CaptureIdentities::stale(Domain domain, std::uint64_t key)
{
    auto& ids = stale_[index(domain)].ids;
    const auto [it, inserted] = ids.try_emplace(key, static_cast<SnapshotId>(ids.size()));
    return Reference::stale(domain, it->second);
}

const SnapshotId* CaptureIdentities::findLive(Domain domain, std::uint64_t key) const
{
    const auto& ids = live_[index(domain)].ids;
    const auto it = ids.find(key);
    return it == ids.end() ? nullptr : &it->second;
}

std::size_t CaptureIdentities::liveCount(Domain domain) const noexcept { return live_[index(domain)].ids.size(); }
std::size_t CaptureIdentities::staleCount(Domain domain) const noexcept { return stale_[index(domain)].ids.size(); }

RestoreIdentities::RestoreIdentities(const std::array<std::size_t, domainCount>& liveCounts,
                                     const std::array<std::size_t, domainCount>& staleCounts)
{
    for (std::size_t d = 0; d < domainCount; ++d) {
        live_[d].keys.assign(liveCounts[d], 0);
        live_[d].bound.assign(liveCounts[d], false);
        stale_[d].keys.assign(staleCounts[d], 0);
        stale_[d].bound.assign(staleCounts[d], false);
    }
}

void RestoreIdentities::setStaleAllocator(Domain domain, StaleAllocator allocator)
{
    allocators_[index(domain)] = std::move(allocator);
}

Status RestoreIdentities::bindLive(Domain domain, SnapshotId id, std::uint64_t key)
{
    Table& table = live_[index(domain)];
    if (id >= table.keys.size()) {
        return std::unexpected(invalid("identities", concat(toString(domain), " ", id), {}, "the id is out of range"));
    }
    if (table.bound[id]) {
        return std::unexpected(invalid("identities", concat(toString(domain), " ", id), {}, "the id is bound twice"));
    }
    table.keys[id] = key;
    table.bound[id] = true;
    return {};
}

Result<std::uint64_t> RestoreIdentities::resolve(const Reference& reference, Domain expected)
{
    const auto fail = [&](std::string_view message) {
        return std::unexpected(invalid("identities", concat(toString(reference.domain), " ", reference.id), {},
                                       std::string(message)));
    };
    if (reference.domain != expected) return fail(concat("expected a reference of domain ", toString(expected)));
    if (reference.state == Reference::State::Null) return fail("a null reference has no runtime key");
    if (reference.state == Reference::State::Live) {
        const Table& table = live_[index(expected)];
        if (reference.id >= table.keys.size()) return fail("the live id is out of range");
        if (!table.bound[reference.id]) return fail("the live id was never restored");
        return table.keys[reference.id];
    }
    Table& table = stale_[index(expected)];
    if (reference.id >= table.keys.size()) return fail("the stale id is out of range");
    if (!table.bound[reference.id]) {
        const StaleAllocator& allocate = allocators_[index(expected)];
        if (!allocate) return fail("stale references are not supported in this domain");
        table.keys[reference.id] = allocate(reference.id);
        table.bound[reference.id] = true;
    }
    return table.keys[reference.id];
}

Status RestoreIdentities::checkComplete() const
{
    for (std::size_t d = 0; d < domainCount; ++d) {
        for (std::size_t id = 0; id < live_[d].bound.size(); ++id) {
            if (!live_[d].bound[id]) {
                return std::unexpected(invalid("identities", concat(toString(static_cast<Domain>(d)), " ", id), {},
                                               "the live record was never restored"));
            }
        }
    }
    return {};
}

Status checkReference(const ReferenceShape& shape, const Reference& reference, Domain expected, bool nullAllowed,
                      std::string_view subsystem, std::string_view record, std::string_view field)
{
    const auto fail = [&](std::string message) {
        return std::unexpected(invalid(std::string(subsystem), std::string(record), std::string(field), std::move(message)));
    };
    if (reference.domain != expected) {
        return fail(concat("a reference of domain ", toString(reference.domain), " where ", toString(expected),
                           " is expected"));
    }
    switch (reference.state) {
    case Reference::State::Null:
        if (!nullAllowed) return fail("a null reference where a live one is required");
        return {};
    case Reference::State::Live:
        if (reference.id >= shape.live[static_cast<std::size_t>(expected)]) {
            return fail(concat("live ", toString(expected), " ", reference.id, " does not exist"));
        }
        return {};
    case Reference::State::Stale:
        if (reference.id >= shape.stale[static_cast<std::size_t>(expected)]) {
            return fail(concat("stale ", toString(expected), " ", reference.id, " does not exist"));
        }
        return {};
    }
    return fail("an unknown reference state");
}

} // namespace schuimm::script::snapshot
