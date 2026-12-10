#pragma once

// Internal to Schuimm::Animation (included only from its .cpp files): reads one value of a node
// property, as a rig's rest pose and a clip's keyframes write it, with the same checks for both.
//
//   position [x, y] (pixels, within 2^20)     rotation  degrees, |value| <= maxNodeRotation
//   scale    [x, y] (|x|, |y| <= maxNodeScale) opacity   0 to 1
//   tint     "#RRGGBB"                         visible, flip_x, flip_y  true or false
//   draw_order integer, |value| <= maxDrawOrder
//
// Sprite values are artwork references (SpriteReferenceDecoder.h) and read by the caller.

#include "Animation/KeyframeClip.h"
#include "Animation/Rig.h"
#include "Resource/Json/JsonDecoder.h"

#include <string>

namespace schuimm::animation {

// Every property but Sprite.
[[nodiscard]] Status readNodeValue(const json::Decoder& decoder, NodeProperty property, const json::Json& value,
                                   const std::string& path, KeyValue& out);

// Stores a value read by readNodeValue into `values` (not Sprite).
void applyNodeValue(NodeProperty property, const KeyValue& value, NodeValues& values) noexcept;

} // namespace schuimm::animation
