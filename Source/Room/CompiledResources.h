#pragma once

// Compiled resources at run time (Milestone 5, Phases 1 and 2): ResourceSources that read each
// actor, spritesheet, animation resource, rig, keyframe clip, room and interface from the
// compiled asset root the game build wrote (schuimmc --game ... --compiled-assets DIR writes
// DIR/Output), instead of decoding the JSON. A resource keeps its logical *.json path; its binary
// is below the compiled root at compiledActorPath (ActorRecords.h), compiledSpriteSheetPath,
// compiledAnimationPath, compiledRigPath (Animation/AnimationRecords.h), compiledClipPath
// (Animation/KeyframeClipBinary.h), compiledRoomPath or compiledInterfacePath (SceneRecords.h).
// Compiled sprites are stored resolved, so loading one reads no image header; a compiled actor
// resolves its animation resources, rig and clips through the same compiled sources. There is no
// fallback to the JSON: in compiled mode a missing, damaged or unsupported binary is an error that names the resource, the expected file and the compiled
// root, so a stale or incomplete build is noticed rather than hidden. The files a room names
// (sprites, actors, light maps) are not checked here: the game build verified them, and the
// runtime reports a missing one when it loads it.
//
// Errors: NotFound (missing binary), InvalidData (damaged), Unsupported (another format
// version), each "<resource>: ..." with a rebuild hint.

#include "Core/Common/StringBuilder.h"
#include "Resource/AssetLocator.h"
#include "Room/ResourceSources.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace schuimm::room {

// Reads the binary of `source` (its logical path) at `file` below the compiled root and decodes
// it with decode(bytes, sourceName); `what` names the kind ("compiled clip") and `files` the JSON
// files of the loose workflow. The compiled sources of every kind (also the game's: Adventure/
// GameResourceSources.h) read through it.
template <class Decode>
auto readCompiledResource(const AssetLocator& compiled, const AssetPath& source, const Result<AssetPath>& file,
                          std::uint64_t maxBytes, std::string_view what, std::string_view files, Decode decode)
    -> decltype(decode(std::span<const std::byte>{}, std::string_view{}))
{
    if (!file) return std::unexpected(file.error());
    if (!compiled.exists(*file)) {
        return makeError(ErrorCode::NotFound,
                         concat(source.view(), ": ", what, " '", file->view(), "' is missing from the compiled assets '",
                                compiled.root(), "'; rebuild them with schuimmc --game ... --compiled-assets, or run "
                                "with the ", files, " files instead"));
    }
    auto bytes = compiled.readBytes(*file, maxBytes);
    if (!bytes) return makeError(bytes.error().code, concat(source.view(), ": ", bytes.error().message));
    auto decoded = decode(std::span<const std::byte>(*bytes), source.view());
    if (!decoded) {
        const bool damaged = decoded.error().code == ErrorCode::InvalidData;
        return makeError(decoded.error().code,
                         concat(decoded.error().message, " (file '", compiled.resolve(*file), "')",
                                damaged ? "; rebuild the compiled assets with schuimmc --game ... --compiled-assets" : ""));
    }
    return decoded;
}


[[nodiscard]] ResourceSources compiledResourceSources(AssetLocator compiled);

} // namespace schuimm::room
