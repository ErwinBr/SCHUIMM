#pragma once

// A detached, typed, in-memory snapshot of a game session (Snapshots.md). Plain values only: no
// runtime pointers, handles, callbacks or caches, so a snapshot outlives the session it was
// taken from, is never changed by later gameplay or by restoring it, and can be restored any
// number of times. Part III encodes these records field by field.
//
// This header grows stage by stage; Stage A holds the compatibility record.

#include "Adventure/GameManifest.h"
#include "Core/Common/Error.h"
#include "Core/Common/Sha256.h"

#include <cstdint>
#include <string>

namespace schuimm::script { class NativeRegistry; }

namespace schuimm::adventure {

// The logical layout of SessionSnapshot. Raised whenever a record's meaning changes; a snapshot
// of another schema version is incompatible (no migration).
inline constexpr std::uint32_t snapshotSchemaVersion = 1;
// The engine's semantic compatibility version: raised by hand when the engine starts to
// interpret the same content or state differently (Snapshots.md, "Compatibility").
inline constexpr std::uint32_t engineCompatibilityVersion = 1;

// What a snapshot was made for. Every component must match for a restore.
struct SnapshotCompatibility {
    std::string gameId;
    std::uint32_t schemaVersion = snapshotSchemaVersion;
    std::uint32_t engineVersion = engineCompatibilityVersion;
    Sha256Digest nativeApi{}; // NativeRegistry::describeApi()
    Sha256Digest program{};
    Sha256Digest resources{};
    Sha256Digest media{};

    friend bool operator==(const SnapshotCompatibility&, const SnapshotCompatibility&) = default;
};

// The compatibility of the content a session runs now.
[[nodiscard]] SnapshotCompatibility currentCompatibility(const ContentFingerprints& content,
                                                         const script::NativeRegistry& natives);

// Incompatible, naming every component that differs ("snapshot incompatible: compatibility:
// program, media: ..."), when `snapshot` was made for other content than `current`.
[[nodiscard]] Status checkCompatibility(const SnapshotCompatibility& current, const SnapshotCompatibility& snapshot);

} // namespace schuimm::adventure
