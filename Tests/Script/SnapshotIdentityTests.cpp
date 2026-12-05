// The snapshot identity foundation (Snapshots.md, "Identities").

#include "TestFramework.h"

#include "Script/Runtime/EntityHandles.h"
#include "Script/Runtime/NativeRegistry.h"
#include "Script/Runtime/Snapshot.h"

#include <set>

using namespace schuimm;
using namespace schuimm::script;
using namespace schuimm::script::snapshot;

namespace {

std::array<std::size_t, domainCount> counts(Domain domain, std::size_t count)
{
    std::array<std::size_t, domainCount> result{};
    result[static_cast<std::size_t>(domain)] = count;
    return result;
}

} // namespace

SCHUIMM_TEST(SnapshotIdentity_CaptureAssignsDenseIdsPerDomainAndState)
{
    CaptureIdentities ids;
    bool created = false;
    CHECK(ids.live(Domain::Actor, 900, &created) == Reference::live(Domain::Actor, 0));
    CHECK(created);
    CHECK(ids.live(Domain::Actor, 17) == Reference::live(Domain::Actor, 1));
    CHECK(ids.live(Domain::Actor, 900, &created) == Reference::live(Domain::Actor, 0));
    CHECK(!created);
    // Domains and states have their own id spaces.
    CHECK(ids.live(Domain::Object, 900) == Reference::live(Domain::Object, 0));
    CHECK(ids.stale(Domain::Actor, 5) == Reference::stale(Domain::Actor, 0));
    CHECK(ids.stale(Domain::Actor, 6) == Reference::stale(Domain::Actor, 1));
    CHECK(ids.stale(Domain::Actor, 5) == Reference::stale(Domain::Actor, 0));
    CHECK_EQ(ids.liveCount(Domain::Actor), std::size_t{2});
    CHECK_EQ(ids.staleCount(Domain::Actor), std::size_t{2});
    const SnapshotId* found = ids.findLive(Domain::Actor, 17);
    CHECK(found != nullptr && *found == 1);
    CHECK(ids.findLive(Domain::Actor, 5) == nullptr); // Stale keys are not live.
    CHECK(Reference::null(Domain::Actor).isNull());
    CHECK(Reference::null(Domain::Actor) != Reference::live(Domain::Actor, 0));
}

SCHUIMM_TEST(SnapshotIdentity_RestoreBindsLiveAndAllocatesStaleOnce)
{
    RestoreIdentities ids(counts(Domain::Actor, 2), counts(Domain::Actor, 2));
    ids.setStaleAllocator(Domain::Actor, [](SnapshotId) { return allocateEntityHandle().id; });
    CHECK(!ids.checkComplete().has_value());
    const std::uint64_t first = allocateEntityHandle().id;
    const std::uint64_t second = allocateEntityHandle().id;
    REQUIRE(ids.bindLive(Domain::Actor, 0, first).has_value());
    REQUIRE(ids.bindLive(Domain::Actor, 1, second).has_value());
    CHECK(ids.checkComplete().has_value());
    const auto resolved = ids.resolve(Reference::live(Domain::Actor, 1), Domain::Actor);
    CHECK(resolved.has_value() && *resolved == second);

    // Stale identities: one key per id, the same key every time, never a live key, never a key
    // a later allocation hands out.
    const auto staleA = ids.resolve(Reference::stale(Domain::Actor, 0), Domain::Actor);
    const auto staleB = ids.resolve(Reference::stale(Domain::Actor, 1), Domain::Actor);
    REQUIRE(staleA.has_value());
    REQUIRE(staleB.has_value());
    const auto again = ids.resolve(Reference::stale(Domain::Actor, 0), Domain::Actor);
    CHECK(again.has_value() && *again == *staleA);
    CHECK(*staleA != *staleB);
    const std::set<std::uint64_t> live{first, second};
    CHECK(!live.contains(*staleA) && !live.contains(*staleB));
    for (int i = 0; i < 100; ++i) {
        const std::uint64_t later = allocateEntityHandle().id;
        CHECK(later != *staleA && later != *staleB);
    }
}

SCHUIMM_TEST(SnapshotIdentity_MalformedReferencesAreRejected)
{
    RestoreIdentities ids(counts(Domain::Actor, 1), counts(Domain::Actor, 1));
    CHECK(!ids.resolve(Reference::live(Domain::Actor, 0), Domain::Actor).has_value()); // Never bound.
    REQUIRE(ids.bindLive(Domain::Actor, 0, 42).has_value());
    const auto twice = ids.bindLive(Domain::Actor, 0, 43);
    REQUIRE(!twice.has_value());
    CHECK(twice.error().code == ErrorCode::InvalidData);
    CHECK(!ids.bindLive(Domain::Actor, 1, 43).has_value());                              // Out of range.
    CHECK(!ids.resolve(Reference::live(Domain::Actor, 0), Domain::Object).has_value());  // Wrong domain.
    CHECK(!ids.resolve(Reference::live(Domain::Actor, 1), Domain::Actor).has_value());   // Out of range.
    CHECK(!ids.resolve(Reference::stale(Domain::Actor, 0), Domain::Actor).has_value());  // No allocator.
    CHECK(!ids.resolve(Reference::null(Domain::Actor), Domain::Actor).has_value());      // No key.

    ReferenceShape shape;
    shape.live = counts(Domain::Sound, 2);
    shape.stale = counts(Domain::Sound, 1);
    const auto check = [&](Reference reference, bool nullAllowed) {
        return checkReference(shape, reference, Domain::Sound, nullAllowed, "audio", "sound 0", "handle");
    };
    CHECK(check(Reference::live(Domain::Sound, 1), false).has_value());
    CHECK(check(Reference::stale(Domain::Sound, 0), false).has_value());
    CHECK(check(Reference::null(Domain::Sound), true).has_value());
    CHECK(!check(Reference::null(Domain::Sound), false).has_value());
    CHECK(!check(Reference::live(Domain::Sound, 2), false).has_value());
    CHECK(!check(Reference::stale(Domain::Sound, 1), false).has_value());
    const auto wrong = check(Reference::live(Domain::Actor, 0), false);
    REQUIRE(!wrong.has_value());
    CHECK_EQ(wrong.error().message,
             std::string("snapshot invalid: audio: sound 0: handle: a reference of domain actor where sound is expected"));
    CHECK(checkCount("script", "arrays", maxRecordsPerDomain).has_value());
    CHECK(!checkCount("script", "arrays", maxRecordsPerDomain + 1).has_value());
}

SCHUIMM_TEST(SnapshotIdentity_DiagnosticsMapToErrorCodes)
{
    CHECK(toError({DiagnosticKind::Ineligible, "session", {}, {}, "a room transition is in progress"}).code ==
          ErrorCode::InvalidState);
    CHECK(toError({DiagnosticKind::Incompatible, "compatibility", {}, {}, "x"}).code == ErrorCode::Incompatible);
    CHECK(toError({DiagnosticKind::ResourceFailure, "audio", "door", {}, "x"}, ErrorCode::IoFailure).code ==
          ErrorCode::IoFailure);
    CHECK_EQ(toError({DiagnosticKind::Fatal, "world", {}, {}, "out of memory"}).message,
             std::string("snapshot fatal: world: out of memory"));
}

SCHUIMM_TEST(SnapshotIdentity_TheNativeApiTextIgnoresRegistrationOrder)
{
    const auto implementation = [](NativeContext&, std::span<const Value>) { return NativeResult::returnValue(); };
    NativeRegistry a;
    NativeRegistry b;
    REQUIRE(a.add({"first", {ScriptType::Int}, ScriptType::None, implementation}).has_value());
    REQUIRE(a.add({"second", {ScriptType::Float}, ScriptType::Bool, implementation}).has_value());
    REQUIRE(b.add({"second", {ScriptType::Float}, ScriptType::Bool, implementation}).has_value());
    REQUIRE(b.add({"first", {ScriptType::Int}, ScriptType::None, implementation}).has_value());
    CHECK_EQ(a.describeApi(), b.describeApi());
    CHECK_EQ(a.describeApi(), std::string("function first(int) -> None [immediate]\n"
                                          "function second(float) -> bool [immediate]\n"));
    REQUIRE(b.add({"first", {ScriptType::Int, ScriptType::Int}, ScriptType::None, implementation}).has_value());
    CHECK(a.describeApi() != b.describeApi());
}
