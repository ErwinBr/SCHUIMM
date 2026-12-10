#pragma once

// Rigs (*.rig.json), format version 1:
//
//   { "version": 1,
//     "spritesheets": { "puppet": "Actors/Puppet/puppet.sprites.json" },
//     "nodes": [
//       { "name": "root" },
//       { "name": "torso", "parent": "root", "position": [0, -40],
//         "sprite": { "sheet": "puppet", "sprite": "torso" } },
//       { "name": "arm_back", "parent": "torso", "position": [-6, -30], "rotation": 10,
//         "draw_order": -1, "sprite": { "image": "Actors/Puppet/arm.png", "pivot": [4, 2] } } ] }
//
//   * spritesheets: optional aliases, as in animation resources (AnimationResourceLoader.h).
//   * nodes: 1 to maxRigNodes nodes, in declaration order (which breaks drawing-order ties).
//     - name: required identifier, unique in the rig.
//     - parent: optional name of another node of the rig (declared anywhere); none: a root.
//       Cycles and chains deeper than maxRigDepth are errors.
//     - sprite: optional artwork ({sheet, sprite} or {image, source, pivot}); none: the node only
//       carries its children. The sprite's pivot is placed on the node's origin.
//     - position, rotation, scale, opacity, tint, visible, flip_x, flip_y, draw_order: the rest
//       pose (NodeValueDecoder.h for values; defaults [0, 0], 0, [1, 1], 1, "#FFFFFF", true,
//       false, false, 0).
//
// Unknown properties, duplicate keys and other versions are errors (InvalidData, "<source>:
// <path>: <reason>"). Documentation/Architecture/Rigs.md describes the format.

#include "Animation/AnimationResourceLoader.h"
#include "Animation/Rig.h"
#include "Core/Common/Error.h"
#include "Resource/AssetLocator.h"
#include "Resource/AssetPath.h"
#include "Resource/Image/ImageDecoder.h"
#include "Resource/ResourceCache.h"

#include <cstddef>
#include <span>
#include <string_view>

namespace schuimm::animation {

[[nodiscard]] Result<Rig> decodeRig(std::span<const std::byte> data, std::string_view sourceName,
                                    const ImageSizeFunction& imageSize, const SpriteSheetFunction& spriteSheet);

// Reads `asset` (at most 16 MiB) and decodes it, like loadAnimationResource.
[[nodiscard]] Result<Rig> loadRig(const AssetLocator& locator, const AssetPath& asset, ResourceCache<ImageInfo>& images,
                                  const SpriteSheetFunction& spriteSheet);

} // namespace schuimm::animation
