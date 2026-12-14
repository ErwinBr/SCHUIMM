#pragma once

// Compiled keyframe clips at run time (Milestone 5, Phase 1): a KeyframeClipSource that reads
// each clip from the compiled asset root the game build wrote (schuimmc --game ...
// --compiled-assets DIR writes DIR/Output), instead of decoding *.clip.json. The clip keeps its
// logical *.clip.json path; its binary is compiledClipPath(clip) below the compiled root
// (Animation/KeyframeClipBinary.h). There is no fallback to the JSON: in compiled mode a missing,
// damaged or unsupported binary is an error that names the clip, the expected file and the
// compiled root, so a stale or incomplete build is noticed rather than hidden.
//
// Errors: NotFound (missing binary), InvalidData (damaged), Unsupported (another format
// version), each "<clip>: ..." with a rebuild hint.

#include "Resource/AssetLocator.h"
#include "Room/ActorLibrary.h"

namespace schuimm::room {

[[nodiscard]] KeyframeClipSource compiledClipSource(AssetLocator compiled);

} // namespace schuimm::room
