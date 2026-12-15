#pragma once

// Compiled actor resources (*.actorb) (Milestone 5, Phase 2): typed binary records of the
// ActorResource the JSON loader produced (ActorResourceLoader.h), written by the game build
// (schuimmc --game ... --compiled-assets, Adventure/CompiledAssets.h) and read by the runtime
// instead of the JSON. A record stores the validated, normalized definition field by field
// (Resource/RecordIO.h, with the hit area, speech and interaction codecs of SceneFields.h):
// defaults applied, the facing mappings of each animation as authored (explicit, "any",
// fallback), names in sorted order.
//
// References are stored as written: the animation resources' and the rig's paths, each mapping's
// resource name and clip (a clip name, or a rigged actor's *.clip.json path). Decoding resolves
// them through the same resolvers as the JSON loader (the actor library's caches, so compiled
// animation resources, rigs and clips when it reads compiled resources) and binds every clip to
// the rig, so a reference that no longer fits fails when the actor loads, as for a JSON actor.
//
// Container: the shared 32-byte header (Resource/CompiledResource.h), magic "SCAC", format 1.0.
// The reader checks counts, lengths, enumerators and ranges as it reads, then the rules the
// runtime relies on (sprite animations or a rig, mappings and fallbacks, the default animation,
// movement and speech animations, channels, the default scale) and returns InvalidData
// "<source>: compiled actor: <field>: <reason>". A reference that does not resolve keeps the
// resolver's code: "<source>: <field>: <reason>". ResourceFormats.md, "Compiled actors, items and
// game definitions", lists the fields.

#include "Core/Common/Error.h"
#include "Resource/AssetPath.h"
#include "Room/ActorResource.h"
#include "Room/ActorResourceLoader.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace schuimm::room {

inline constexpr std::uint16_t compiledActorFormatMajor = 1;
inline constexpr std::uint16_t compiledActorFormatMinor = 0;
inline constexpr std::uint64_t maxCompiledActorBytes = 16u << 20;

// The bytes of a valid actor resource (as the JSON loader returns it). Deterministic; the
// resolved resources, rig and clips are not stored.
[[nodiscard]] std::vector<std::byte> encodeActorRecord(const ActorResource& actor);

// Errors name `sourceName`, the logical path of the authored resource.
[[nodiscard]] Result<ActorResource> decodeActorRecord(std::span<const std::byte> data, std::string_view sourceName,
                                                      const AnimationResolver& animations, const RigResolvers& rigs = {});

// "Actors/Hero/hero.actor.json" -> "Actors/Hero/hero.actorb" (any other "X.json" -> "X.actorb").
// InvalidArgument otherwise.
[[nodiscard]] Result<AssetPath> compiledActorPath(const AssetPath& actor);

} // namespace schuimm::room
