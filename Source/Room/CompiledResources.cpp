#include "Room/CompiledResources.h"

#include "Animation/AnimationRecords.h"
#include "Animation/KeyframeClipBinary.h"
#include "Core/Common/StringBuilder.h"
#include "Room/SceneRecords.h"

#include <utility>

namespace schuimm::room {

namespace {

// Reads the binary of `source` (its logical path) at `file` below the compiled root and decodes
// it; `what` names the kind ("compiled clip") and `files` the JSON files of the loose workflow.
template <class Decode>
auto readCompiled(const AssetLocator& compiled, const AssetPath& source, const Result<AssetPath>& file,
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

} // namespace

ResourceSources compiledResourceSources(AssetLocator compiled)
{
    ResourceSources sources;
    sources.spriteSheets = [compiled](const AssetPath& sheet, ActorLibrary&) {
        return readCompiled(compiled, sheet, animation::compiledSpriteSheetPath(sheet), animation::maxCompiledAnimationBytes,
                            "compiled spritesheet", "JSON", animation::decodeSpriteSheetRecord);
    };
    sources.animations = [compiled](const AssetPath& resource, ActorLibrary&) {
        return readCompiled(compiled, resource, animation::compiledAnimationPath(resource),
                            animation::maxCompiledAnimationBytes, "compiled animation resource", "JSON",
                            animation::decodeAnimationRecord);
    };
    sources.rigs = [compiled](const AssetPath& rig, ActorLibrary&) {
        return readCompiled(compiled, rig, animation::compiledRigPath(rig), animation::maxCompiledAnimationBytes,
                            "compiled rig", "JSON", animation::decodeRigRecord);
    };
    sources.clips = [compiled](const AssetPath& clip, ActorLibrary&) {
        return readCompiled(compiled, clip, animation::compiledClipPath(clip), animation::maxCompiledClipBytes,
                            "compiled clip", "*.clip.json", animation::decodeKeyframeClipBinary);
    };
    sources.rooms = [compiled](const AssetPath& room) {
        return readCompiled(compiled, room, compiledRoomPath(room), maxCompiledSceneBytes, "compiled room", "JSON",
                            decodeRoomRecord);
    };
    sources.interfaces = [compiled = std::move(compiled)](const AssetPath& scene) {
        return readCompiled(compiled, scene, compiledInterfacePath(scene), maxCompiledSceneBytes, "compiled interface",
                            "JSON", decodeInterfaceRecord);
    };
    return sources;
}

} // namespace schuimm::room
