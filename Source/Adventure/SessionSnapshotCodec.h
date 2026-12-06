#pragma once

// The binary encoding of a whole SessionSnapshot (Documentation/Architecture/SaveFiles.md,
// "Snapshot encoding"): the compatibility record, the script state
// (Script/Runtime/ScriptSnapshotCodec.h), the world, the operations, the audio, the lifecycle
// and the playtime, every field explicitly, in declaration order.
//
// decodeSessionSnapshot checks structure only (lengths, counts, tags, enum values, budgets,
// trailing bytes). A decoded snapshot is restorable only once GameSession::validateSnapshot has
// accepted it.

#include "Adventure/SessionSnapshot.h"
#include "Core/Common/BinaryIO.h"
#include "Core/Common/Error.h"
#include "Script/Runtime/ScriptSnapshotCodec.h"

#include <cstdint>
#include <span>
#include <vector>

namespace schuimm::adventure {

// The version of this encoding. Raised when the bytes of a record change meaning; older
// encodings are refused (no migration before the first release).
inline constexpr std::uint32_t snapshotEncodingVersion = 1;

[[nodiscard]] std::vector<std::byte> encodeSessionSnapshot(const SessionSnapshot& snapshot);
[[nodiscard]] Result<SessionSnapshot> decodeSessionSnapshot(std::span<const std::byte> bytes);

// The compatibility record alone (save metadata repeats it).
void encodeCompatibility(ByteWriter& out, const SnapshotCompatibility& compatibility);
bool decodeCompatibility(script::snapshot::SnapshotDecoder& in, SnapshotCompatibility& compatibility);

} // namespace schuimm::adventure
