#include "Room/CompiledResources.h"

#include "Animation/AnimationRecords.h"
#include "Animation/KeyframeClipBinary.h"
#include "Core/Common/StringBuilder.h"
#include "Room/ActorRecords.h"
#include "Room/SceneRecords.h"

#include <utility>

namespace schuimm::room {

ResourceSources compiledResourceSources(AssetLocator compiled)
{
    ResourceSources sources;
    sources.spriteSheets = [compiled](const AssetPath& sheet, ActorLibrary&) {
        return readCompiledResource(compiled, sheet, animation::compiledSpriteSheetPath(sheet), animation::maxCompiledAnimationBytes,
                            "compiled spritesheet", "JSON", animation::decodeSpriteSheetRecord);
    };
    sources.animations = [compiled](const AssetPath& resource, ActorLibrary&) {
        return readCompiledResource(compiled, resource, animation::compiledAnimationPath(resource),
                            animation::maxCompiledAnimationBytes, "compiled animation resource", "JSON",
                            animation::decodeAnimationRecord);
    };
    sources.rigs = [compiled](const AssetPath& rig, ActorLibrary&) {
        return readCompiledResource(compiled, rig, animation::compiledRigPath(rig), animation::maxCompiledAnimationBytes,
                            "compiled rig", "JSON", animation::decodeRigRecord);
    };
    sources.clips = [compiled](const AssetPath& clip, ActorLibrary&) {
        return readCompiledResource(compiled, clip, animation::compiledClipPath(clip), animation::maxCompiledClipBytes,
                            "compiled clip", "*.clip.json", animation::decodeKeyframeClipBinary);
    };
    sources.actors = [compiled](const AssetPath& actor, ActorLibrary& library) {
        const AnimationResolver animations = [&library](const AssetPath& resource) { return library.loadAnimation(resource); };
        const RigResolvers rigs{[&library](const AssetPath& rig) { return library.loadRig(rig); },
                                [&library](const AssetPath& clip) { return library.loadKeyframeClip(clip); }};
        return readCompiledResource(compiled, actor, compiledActorPath(actor), maxCompiledActorBytes, "compiled actor", "JSON",
                                    [&](std::span<const std::byte> bytes, std::string_view name) {
                                        return decodeActorRecord(bytes, name, animations, rigs);
                                    });
    };
    sources.rooms = [compiled](const AssetPath& room) {
        return readCompiledResource(compiled, room, compiledRoomPath(room), maxCompiledSceneBytes, "compiled room", "JSON",
                            decodeRoomRecord);
    };
    sources.interfaces = [compiled = std::move(compiled)](const AssetPath& scene) {
        return readCompiledResource(compiled, scene, compiledInterfacePath(scene), maxCompiledSceneBytes, "compiled interface",
                            "JSON", decodeInterfaceRecord);
    };
    return sources;
}

} // namespace schuimm::room
