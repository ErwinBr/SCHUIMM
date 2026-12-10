#pragma once

// Keyframe clips (*.clip.json), format version 1:
//
//   { "version": 1, "fps": 24, "length": 48, "loop": true,
//     "spritesheets": { "puppet": "Actors/Puppet/puppet.sprites.json" },
//     "tracks": [
//       { "node": "head", "property": "rotation", "keyframes": [
//           { "frame": 0, "value": -5, "interpolation": "ease_in_out" },
//           { "frame": 24, "value": 5, "interpolation": "ease_in_out" },
//           { "frame": 48, "value": -5 } ] },
//       { "node": "mouth", "property": "sprite", "keyframes": [
//           { "frame": 0, "value": { "sheet": "puppet", "sprite": "mouth_closed" } },
//           { "frame": 12, "value": null } ] } ] }
//
//   * fps: required integer, minClipFps to maxClipFps; length: required integer, timeline frames,
//     1 to maxClipLength; loop: required boolean.
//   * spritesheets: optional aliases, as in animation resources.
//   * tracks: 1 to maxClipTracks tracks, at most one per node and property.
//     - node: a node name (resolved when the clip is bound to a rig, Pose.h).
//     - property: sprite, position, rotation, scale, opacity, tint, visible, flip_x, flip_y or
//       draw_order.
//     - keyframes: at least one, frames strictly increasing, each from 0 to length; all tracks
//       together at most maxClipKeyframes.
//       * value: as in a rig's rest pose (NodeValueDecoder.h); a sprite value is artwork or
//         null (no artwork).
//       * interpolation: of the segment to the next keyframe: step, linear, ease_in, ease_out
//         or ease_in_out. Default linear for position, rotation, scale, opacity and tint, step
//         for the rest, which only step.
//
// Unknown properties, duplicate keys and other versions are errors (InvalidData, "<source>:
// <path>: <reason>"). Documentation/Architecture/Rigs.md describes the format.

#include "Animation/AnimationResourceLoader.h"
#include "Animation/KeyframeClip.h"
#include "Core/Common/Error.h"
#include "Resource/AssetLocator.h"
#include "Resource/AssetPath.h"
#include "Resource/Image/ImageDecoder.h"
#include "Resource/ResourceCache.h"

#include <cstddef>
#include <span>
#include <string_view>

namespace schuimm::animation {

[[nodiscard]] Result<KeyframeClip> decodeKeyframeClip(std::span<const std::byte> data, std::string_view sourceName,
                                                      const ImageSizeFunction& imageSize,
                                                      const SpriteSheetFunction& spriteSheet);

// Reads `asset` (at most 16 MiB) and decodes it, like loadAnimationResource.
[[nodiscard]] Result<KeyframeClip> loadKeyframeClip(const AssetLocator& locator, const AssetPath& asset,
                                                    ResourceCache<ImageInfo>& images,
                                                    const SpriteSheetFunction& spriteSheet);

} // namespace schuimm::animation
