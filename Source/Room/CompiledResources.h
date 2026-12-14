#pragma once

// Compiled resources at run time (Milestone 5, Phases 1 and 2): ResourceSources that read each
// spritesheet, animation resource, rig, keyframe clip, room and interface from the compiled asset
// root the game build wrote (schuimmc --game ... --compiled-assets DIR writes DIR/Output),
// instead of decoding the JSON. A resource keeps its logical *.json path; its binary is below the
// compiled root at compiledSpriteSheetPath, compiledAnimationPath, compiledRigPath
// (Animation/AnimationRecords.h), compiledClipPath (Animation/KeyframeClipBinary.h),
// compiledRoomPath or compiledInterfacePath (SceneRecords.h). Compiled sprites are stored resolved,
// so loading one reads no image header. There is no fallback to the JSON: in compiled mode a missing, damaged or
// unsupported binary is an error that names the resource, the expected file and the compiled
// root, so a stale or incomplete build is noticed rather than hidden. The files a room names
// (sprites, actors, light maps) are not checked here: the game build verified them, and the
// runtime reports a missing one when it loads it.
//
// Errors: NotFound (missing binary), InvalidData (damaged), Unsupported (another format
// version), each "<resource>: ..." with a rebuild hint.

#include "Resource/AssetLocator.h"
#include "Room/ResourceSources.h"

namespace schuimm::room {

[[nodiscard]] ResourceSources compiledResourceSources(AssetLocator compiled);

} // namespace schuimm::room
