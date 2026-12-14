#pragma once

// Compiled keyframe clips (*.clipb): the generated binary form of a *.clip.json, written by the
// game build (schuimmc --game ... --compiled-assets, Adventure/CompiledAssets.h) and read by the
// runtime instead of the JSON. It decodes into the same KeyframeClip the JSON loader produces,
// sprites already resolved to their image, rectangle and pivot, so a compiled clip needs no
// spritesheet or image header to load. Rig binding (Pose.h) is unchanged: one clip binary serves
// every rig that names it.
//
// Layout (all integers little-endian, floats as IEEE 754 bit patterns; ResourceFormats.md,
// "Compiled keyframe clips"):
//
//   header (32 bytes)  "SCKC", format major u16, minor u16, flags u32 (0), file size u32,
//                      CRC-32 of bytes 32..end u32, 12 reserved bytes (0)
//   clip               fps u32, length u32, loop u8
//   sprites            count u32; each: image string, source x y width height i32, pivot x y f32
//   tracks             count u32; each: node string, property u8, keyframe count u32; each
//                      keyframe: frame u32, interpolation u8, then the value fields of the
//                      property only (sprite, visible, flip_x, flip_y, draw_order: i32;
//                      position, scale: 2 f32; rotation, opacity: f32; tint: 3 f32)
//   spritesheets       count u32; asset path strings, sorted, without repeats
//   images             count u32; asset path strings, sorted, without repeats
//   events             count u32; each: frame u32, name string
//
// A string is a u32 byte length and UTF-8 bytes. The writer is deterministic: equal clips give
// equal bytes. The reader rejects another major version and a newer minor version
// (Unsupported), and validates everything the JSON loader guarantees (limits, frame order,
// discrete properties stepping, sprite indices, unique tracks, identifiers, asset paths, event
// order) before returning a clip (InvalidData).

#include "Animation/KeyframeClip.h"
#include "Core/Common/Error.h"
#include "Resource/AssetPath.h"
#include "Resource/CompiledResource.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace schuimm::animation {

inline constexpr std::uint16_t compiledClipFormatMajor = 1;
inline constexpr std::uint16_t compiledClipFormatMinor = 0;
inline constexpr std::size_t compiledClipHeaderSize = compiledResourceHeaderSize;
inline constexpr std::uint64_t maxCompiledClipBytes = 16u << 20;

// The bytes of `clip`, which must be valid (as the JSON loader returns it).
[[nodiscard]] std::vector<std::byte> encodeKeyframeClip(const KeyframeClip& clip);

// Errors name `sourceName` (the clip's logical asset path): "<source>: compiled clip: <reason>".
[[nodiscard]] Result<KeyframeClip> decodeKeyframeClipBinary(std::span<const std::byte> data,
                                                            std::string_view sourceName);

// The compiled file of a clip: "Actors/Puppet/walk.clip.json" -> "Actors/Puppet/walk.clipb".
// InvalidArgument unless `clip` ends in ".clip.json".
[[nodiscard]] Result<AssetPath> compiledClipPath(const AssetPath& clip);

} // namespace schuimm::animation
