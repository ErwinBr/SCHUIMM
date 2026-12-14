#pragma once

// Compiled spritesheets (*.spritesb), rigs (*.rigb) and sprite animation resources (*.animb)
// (Milestone 5, Phase 2): typed binary records of the SpriteSheet, Rig and AnimationResource the
// JSON loaders produced, written by the game build (schuimmc --game ... --compiled-assets,
// Adventure/CompiledAssets.h) and read by the runtime instead of the JSON. A record stores the
// validated, normalized definition field by field (Resource/RecordIO.h), with every sprite
// resolved: grids are expanded into named sprites, page sizes come from the image headers the
// build read, and a rig node's or frame's sheet sprite is stored as its image, rectangle and pivot.
// So a compiled rig or animation resource loads without its spritesheets or image headers, like a
// compiled keyframe clip (KeyframeClipBinary.h). The sheets and images it was made from stay listed
// (spriteSheets, images), for the game build's dependencies and the content manifest.
//
// Derived fields are not stored but rebuilt on reading: a rig's node depths and evaluation order
// (from the parents), a clip's length and frame starts (from the holds).
//
// Container: the shared 32-byte header (Resource/CompiledResource.h), magic "SCSS" (spritesheet),
// "SCRG" (rig) or "SCAN" (animation resource), format 1.0 each. The reader checks counts, lengths,
// enumerators and ranges as it reads, then the rules across fields the runtime relies on (sorted
// unique names, page indices, rectangles inside their page, parents without cycles within the
// depth limit, clip lengths, event frames) and returns InvalidData "<source>: compiled rig: <field>:
// <reason>". Authoring diagnostics stay with the JSON loaders. ResourceFormats.md, "Compiled
// spritesheets, rigs and animation resources", lists the fields.

#include "Animation/AnimationResource.h"
#include "Animation/Rig.h"
#include "Animation/SpriteSheet.h"
#include "Core/Common/Error.h"
#include "Resource/AssetPath.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace schuimm::animation {

inline constexpr std::uint16_t compiledSpriteSheetFormatMajor = 1;
inline constexpr std::uint16_t compiledSpriteSheetFormatMinor = 0;
inline constexpr std::uint16_t compiledRigFormatMajor = 1;
inline constexpr std::uint16_t compiledRigFormatMinor = 0;
inline constexpr std::uint16_t compiledAnimationFormatMajor = 1;
inline constexpr std::uint16_t compiledAnimationFormatMinor = 0;
inline constexpr std::uint64_t maxCompiledAnimationBytes = 16u << 20;

// The bytes of a valid resource (as the JSON loader returns it). Deterministic.
[[nodiscard]] std::vector<std::byte> encodeSpriteSheetRecord(const SpriteSheet& sheet);
[[nodiscard]] std::vector<std::byte> encodeRigRecord(const Rig& rig);
[[nodiscard]] std::vector<std::byte> encodeAnimationRecord(const AnimationResource& resource);

// Errors name `sourceName`, the logical path of the authored resource.
[[nodiscard]] Result<SpriteSheet> decodeSpriteSheetRecord(std::span<const std::byte> data, std::string_view sourceName);
[[nodiscard]] Result<Rig> decodeRigRecord(std::span<const std::byte> data, std::string_view sourceName);
[[nodiscard]] Result<AnimationResource> decodeAnimationRecord(std::span<const std::byte> data,
                                                              std::string_view sourceName);

// "X.sprites.json" -> "X.spritesb" (any other *.json sheet: "X.json" -> "X.spritesb");
// "X.rig.json" -> "X.rigb"; "X.anim.json" -> "X.animb" (any other *.json: "X.json" -> "X.animb").
// InvalidArgument otherwise.
[[nodiscard]] Result<AssetPath> compiledSpriteSheetPath(const AssetPath& sheet);
[[nodiscard]] Result<AssetPath> compiledRigPath(const AssetPath& rig);
[[nodiscard]] Result<AssetPath> compiledAnimationPath(const AssetPath& resource);

} // namespace schuimm::animation
