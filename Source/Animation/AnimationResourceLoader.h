#pragma once

// Animation resources (*.anim.json), format version 1:
//
//   { "version": 1,
//     "spritesheets": { "hero": "Actors/Hero/hero.sprites.json" },
//     "clips": {
//       "walk_south": { "fps": 24, "loop": true, "frames": [
//         { "sheet": "hero", "sprite": "walk_01", "hold": 2 },
//         { "sheet": "hero", "sprite": "walk_02" } ] },
//       "flicker": { "fps": 12, "loop": true, "frames": [
//         { "image": "Objects/Lamp/lamp_01.png", "pivot": [32, 64] },
//         { "image": "Objects/Lamp/lamp_02.png", "source": [0, 0, 64, 64], "pivot": [32, 64], "hold": 2 } ] } } }
//
//   * spritesheets: optional object; keys are local aliases (identifiers), values *.sprites.json
//     asset paths (SpriteSheetLoader.h).
//   * clips: object, at least one clip; names are identifiers ([A-Za-z_][A-Za-z0-9_]*).
//   * fps: required integer, minClipFps to maxClipFps: the clip's timeline frames per second.
//   * loop: required boolean.
//   * frames: 1 to maxFramesPerClip frames. Each uses exactly one artwork source:
//     - sheet and sprite: a sprite of a spritesheet named in `spritesheets`, by name;
//     - image (PNG asset path), with optional source [x, y, width, height] inside the image
//       (omitted: the whole image) and optional pivot [x, y] (default [0, 0]; finite, within
//       2^20 pixels, may lie outside the rectangle).
//   * hold: optional integer, the frame's exposure in timeline frames, default 1. A clip's
//     length, the sum of its holds, is at most maxClipLength.
//
// Unknown properties, duplicate keys and other versions are errors (InvalidData, "<source>:
// <path>: <reason>"). Documentation/Architecture/Animation.md describes the format.

#include "Animation/AnimationResource.h"
#include "Animation/Sprite.h"
#include "Animation/SpriteSheet.h"
#include "Core/Common/Error.h"
#include "Resource/AssetLocator.h"
#include "Resource/AssetPath.h"
#include "Resource/Image/ImageDecoder.h"
#include "Resource/ResourceCache.h"

#include <cstddef>
#include <functional>
#include <memory>
#include <span>
#include <string_view>

namespace schuimm::animation {

// A loaded spritesheet by asset path (normally through a shared cache).
using SpriteSheetFunction = std::function<Result<std::shared_ptr<const SpriteSheet>>(const AssetPath& sheet)>;

// Parses and validates a resource. `imageSize` is asked once per distinct directly named image,
// `spriteSheet` once per alias; their errors are returned with the property path.
[[nodiscard]] Result<AnimationResource> decodeAnimationResource(std::span<const std::byte> data,
                                                                std::string_view sourceName,
                                                                const ImageSizeFunction& imageSize,
                                                                const SpriteSheetFunction& spriteSheet);

// Reads `asset` (at most 16 MiB) and decodes it, taking image sizes from `images` (image headers
// only: loadImageInfo) and spritesheets from `spriteSheet`. No graphics context is involved.
[[nodiscard]] Result<AnimationResource> loadAnimationResource(const AssetLocator& locator, const AssetPath& asset,
                                                              ResourceCache<ImageInfo>& images,
                                                              const SpriteSheetFunction& spriteSheet);

} // namespace schuimm::animation
