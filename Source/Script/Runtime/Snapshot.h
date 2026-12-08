#pragma once

// The foundation of session snapshots (Snapshots.md): snapshot-local identities, references
// that are null, live or stale, the identity tables of capture and restoration, diagnostics and
// limits. Generic: nothing here knows rooms, actors or audio; the adventure layer names its
// domains' runtime keys and allocates their restored handles.
//
// A snapshot never stores a runtime handle as the restored handle. Each logical object gets a
// dense id per domain, in discovery order. On restoration every live id is bound to the handle
// of the newly created object; every stale id gets a handle of its own that nothing owns, so it
// never resolves, never collides with a live handle, and keeps its equality: two references to
// the same destroyed actor stay equal, two to different ones stay distinct.

#include "Core/Common/Error.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace schuimm::script::snapshot {

// Identity domains. Each has its own id space and its own stale space.
enum class Domain : std::uint8_t {
    Array,
    Image,
    Token,
    Behaviour,
    Coroutine,
    Owner,
    Actor,
    Object, // Room and interface objects.
    Interface,
    Item,
    Sound,
    Room,
    PauseKey,
    MovementRequest,
    Layer, // Room and interface scenery layers.
};
inline constexpr Domain lastDomain = Domain::Layer;
inline constexpr std::size_t domainCount = static_cast<std::size_t>(lastDomain) + 1;
[[nodiscard]] const char* toString(Domain domain) noexcept;

using SnapshotId = std::uint32_t;

// A reference in a snapshot: null, a live record of its domain, or a stale identity (an object
// that no longer existed when the snapshot was taken).
struct Reference {
    enum class State : std::uint8_t { Null, Live, Stale };
    Domain domain = Domain::Array;
    State state = State::Null;
    SnapshotId id = 0;

    [[nodiscard]] static Reference null(Domain domain) noexcept { return {domain, State::Null, 0}; }
    [[nodiscard]] static Reference live(Domain domain, SnapshotId id) noexcept { return {domain, State::Live, id}; }
    [[nodiscard]] static Reference stale(Domain domain, SnapshotId id) noexcept { return {domain, State::Stale, id}; }
    [[nodiscard]] bool isNull() const noexcept { return state == State::Null; }
    friend bool operator==(const Reference&, const Reference&) = default;
};

// --- limits (Snapshots.md, "Validation") --------------------------------------------------------

inline constexpr std::size_t maxRecordsPerDomain = 1'000'000;
inline constexpr std::uint64_t maxImageBytes = 512ull << 20; // All image records together.

// --- diagnostics -----------------------------------------------------------------------------------

enum class DiagnosticKind : std::uint8_t {
    Ineligible,      // Not now: the session is not at a stable boundary (InvalidState).
    Invalid,         // Malformed or inconsistent data (InvalidData).
    Incompatible,    // Made for other content or another engine (Incompatible).
    ResourceFailure, // A resource the snapshot needs could not be prepared (the resource's error).
    Fatal,           // Reconstruction failed after the old session was gone (InvalidState).
};
[[nodiscard]] const char* toString(DiagnosticKind kind) noexcept;

struct Diagnostic {
    DiagnosticKind kind = DiagnosticKind::Invalid;
    std::string subsystem; // "script", "world", "audio", ...
    std::string record;    // "coroutine 3", "actor 'cook'", ...; may be empty.
    std::string field;     // "frames[1].ip", ...; may be empty.
    std::string message;
};

// "snapshot invalid: script: coroutine 3: frames[1].ip: <message>" with the matching ErrorCode
// (a ResourceFailure keeps `code`, the resource's own error code).
[[nodiscard]] Error toError(const Diagnostic& diagnostic, ErrorCode code = ErrorCode::Unknown);
[[nodiscard]] Error invalid(std::string subsystem, std::string record, std::string field, std::string message);

// Fails (Invalid) when `count` records exceed the per-domain limit.
[[nodiscard]] Status checkCount(std::string_view subsystem, std::string_view what, std::size_t count);

// --- capture -----------------------------------------------------------------------------------------

// Assigns dense snapshot ids to runtime keys (an entity handle, a pointer, a slot handle) per
// domain. live() and stale() are separate id spaces: the capturing code decides which state a
// key is in (an entity that still exists is live).
class CaptureIdentities {
public:
    // The id of `key` in `domain`, assigning the next one on first sight. `created` tells
    // whether this call assigned it (the caller records the object then).
    Reference live(Domain domain, std::uint64_t key, bool* created = nullptr);
    Reference stale(Domain domain, std::uint64_t key);
    // The live id of `key`, if it was assigned.
    [[nodiscard]] const SnapshotId* findLive(Domain domain, std::uint64_t key) const;
    [[nodiscard]] std::size_t liveCount(Domain domain) const noexcept;
    [[nodiscard]] std::size_t staleCount(Domain domain) const noexcept;

private:
    struct Table {
        std::unordered_map<std::uint64_t, SnapshotId> ids;
    };
    std::array<Table, domainCount> live_;
    std::array<Table, domainCount> stale_;
};

// --- restoration -----------------------------------------------------------------------------------

// The restored runtime key of every snapshot id. Live ids are bound by the code that creates
// the objects (bindLive); stale ids are allocated on first use through the domain's allocator,
// which must return keys that never belong to a live object.
class RestoreIdentities {
public:
    using StaleAllocator = std::function<std::uint64_t(SnapshotId staleId)>;

    // `liveCounts[d]` and `staleCounts[d]`: the number of ids the snapshot declares per domain.
    RestoreIdentities(const std::array<std::size_t, domainCount>& liveCounts,
                      const std::array<std::size_t, domainCount>& staleCounts);

    void setStaleAllocator(Domain domain, StaleAllocator allocator);
    // Binds a live id to its restored runtime key. Fails (Invalid) for an id out of range or
    // bound twice.
    [[nodiscard]] Status bindLive(Domain domain, SnapshotId id, std::uint64_t key);
    // The runtime key of a live or stale reference: Invalid for a reference of another domain,
    // an id out of range, a live id that was never bound, or a domain without a stale allocator.
    // Null references have no key: the caller handles them.
    [[nodiscard]] Result<std::uint64_t> resolve(const Reference& reference, Domain expected);
    // Whether every declared live id was bound.
    [[nodiscard]] Status checkComplete() const;

private:
    struct Table {
        std::vector<std::uint64_t> keys;
        std::vector<bool> bound;
    };
    std::array<Table, domainCount> live_;
    std::array<Table, domainCount> stale_;
    std::array<StaleAllocator, domainCount> allocators_;
};

// The checks every snapshot reference gets before restoration: the domain matches, a live id is
// below the domain's live count, a stale id below its stale count, and null only where allowed.
struct ReferenceShape {
    std::array<std::size_t, domainCount> live{};
    std::array<std::size_t, domainCount> stale{};
};
[[nodiscard]] Status checkReference(const ReferenceShape& shape, const Reference& reference, Domain expected,
                                    bool nullAllowed, std::string_view subsystem, std::string_view record,
                                    std::string_view field);

} // namespace schuimm::script::snapshot
