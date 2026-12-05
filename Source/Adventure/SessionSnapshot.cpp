#include "Adventure/SessionSnapshot.h"

#include "Core/Common/StringBuilder.h"
#include "Script/Runtime/NativeRegistry.h"
#include "Script/Runtime/Snapshot.h"

#include <vector>

namespace schuimm::adventure {

SnapshotCompatibility currentCompatibility(const ContentFingerprints& content, const script::NativeRegistry& natives)
{
    SnapshotCompatibility compatibility;
    compatibility.gameId = content.gameId;
    compatibility.nativeApi = Sha256::of(natives.describeApi());
    compatibility.program = content.program;
    compatibility.resources = content.resources;
    compatibility.media = content.media;
    return compatibility;
}

Status checkCompatibility(const SnapshotCompatibility& current, const SnapshotCompatibility& snapshot)
{
    std::vector<std::string> differences;
    if (snapshot.gameId != current.gameId) {
        differences.push_back(concat("game (snapshot of '", snapshot.gameId, "', running '", current.gameId, "')"));
    }
    if (snapshot.schemaVersion != current.schemaVersion) {
        differences.push_back(concat("snapshot schema (", snapshot.schemaVersion, ", engine reads ",
                                     current.schemaVersion, ")"));
    }
    if (snapshot.engineVersion != current.engineVersion) {
        differences.push_back(concat("engine compatibility version (", snapshot.engineVersion, ", engine is ",
                                     current.engineVersion, ")"));
    }
    if (snapshot.nativeApi != current.nativeApi) differences.push_back("native API");
    if (snapshot.program != current.program) differences.push_back("compiled program");
    if (snapshot.resources != current.resources) differences.push_back("authored resources");
    if (snapshot.media != current.media) differences.push_back("media assets");
    if (differences.empty()) return {};
    std::string list;
    for (std::size_t i = 0; i < differences.size(); ++i) list += concat(i == 0 ? "" : ", ", differences[i]);
    return std::unexpected(script::snapshot::toError(
        {script::snapshot::DiagnosticKind::Incompatible, "compatibility", {}, {}, concat("differs: ", list)}));
}

} // namespace schuimm::adventure
