#pragma once

// Actor resources (*.actor.json), format version 1:
//
//   { "version": 1,
//     "id": "hero",
//     "script": "Actors/Hero/Hero.sch",                           (optional)
//     "animation_resources": { "main": "Actors/Hero/hero.anim.json" },
//     "animations": {
//       "idle": { "south": { "resource": "main", "clip": "idle_south" },
//                 "west":  { "resource": "main", "clip": "idle_west" },
//                 "east":  { "resource": "main", "clip": "idle_west", "flip_x": true },
//                 "fallback": "south" },
//       "glow": { "any": { "resource": "main", "clip": "glow" } } },
//     "default_animation": "idle",
//     "default_facing": "south",
//     "default_scale": 1.0 }                                      (optional, default 1)
//
//   * id, resource and animation names: identifiers ([A-Za-z_][A-Za-z0-9_]*).
//   * animation_resources: at least one; each is loaded and its clips referenced, not copied.
//     Or, instead, "rig": a *.rig.json; then a mapping is { "clip": <*.clip.json>, "flip_x" },
//     and every clip is bound to the rig when the actor loads (Rigs.md).
//   * animations: at least one. Each has either "any" alone, or one or more of the eight facing
//     names plus an optional "fallback" naming one of its mapped facings.
//   * A mapping: { "resource", "clip", "flip_x" (optional, default false) }; the clip must
//     exist in that resource.
//   * script: the actor's script source (.sch): the identity of its behaviour in the game's
//     compiled program (the build compiles it; the runtime needs no source file).
//   * default_animation must resolve with default_facing.
//   * default_scale: a number or [x, y], each from minManualScale to maxManualScale.
//
// Unknown properties, duplicate keys and other versions are errors. Errors: InvalidData
// "<source>: <path>: <reason>"; a missing referenced asset keeps its code (NotFound).
// Documentation/Architecture/Actors.md describes the format.

#include "Animation/AnimationResource.h"
#include "Animation/KeyframeClip.h"
#include "Animation/Rig.h"
#include "Core/Common/Error.h"
#include "Resource/AssetLocator.h"
#include "Resource/AssetPath.h"
#include "Room/ActorResource.h"

#include <cstddef>
#include <functional>
#include <memory>
#include <span>
#include <string_view>

namespace schuimm::room {

using AnimationResolver =
    std::function<Result<std::shared_ptr<const animation::AnimationResource>>(const AssetPath& resource)>;
// A rigged actor's rig (*.rig.json) and keyframe clips (*.clip.json). Without them, a rig is an
// error.
struct RigResolvers {
    std::function<Result<std::shared_ptr<const animation::Rig>>(const AssetPath& rig)> rigs;
    std::function<Result<std::shared_ptr<const animation::KeyframeClip>>(const AssetPath& clip)> clips;
};
[[nodiscard]] Result<ActorResource> decodeActorResource(std::span<const std::byte> data, std::string_view sourceName,
                                                        const AnimationResolver& animations,
                                                        const RigResolvers& rigs = {});

// Reads `asset` (at most 16 MiB), resolving animation resources with `animations`, rigs and
// keyframe clips with `rigs`.
[[nodiscard]] Result<ActorResource> loadActorResource(const AssetLocator& locator, const AssetPath& asset,
                                                      const AnimationResolver& animations,
                                                      const RigResolvers& rigs = {});

// NotFound unless `asset` exists and is a regular file. Messages: "<source>: <path>: ...".
[[nodiscard]] Status checkAssetExists(const AssetLocator& locator, const AssetPath& asset, std::string_view sourceName,
                                      std::string_view path);

} // namespace schuimm::room
