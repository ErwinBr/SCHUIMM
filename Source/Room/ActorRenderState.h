#pragma once

// What it takes to draw an actor's current sprite, computed from runtime state without any
// graphics API: the image, the source rectangle, and where the sprite lands in room coordinates.
//
// Placement. An actor's position is its ground point (normally its feet). The sprite's pivot, in
// pixels from the source rectangle's top-left corner on pixel edges, is put on that point:
//
//     px = flipX ? width - pivot.x : pivot.x        (mirroring mirrors the pivot as well)
//     destination = { position.x - px * scale.x, position.y - pivot.y * scale.y,
//                     width * scale.x, height * scale.y }
//
// so the ground point stays where it is whatever the sprite's size, pivot and texture page, the
// mirroring or the scale. A sprite drawn into `destination` with its source rectangle (flipped
// when flipX) shows the artwork (SpriteBatcher mirrors the texture coordinates inside the
// rectangle).

#include "Animation/Sprite.h"
#include "Core/Common/Geometry.h"
#include "Resource/AssetPath.h"


namespace schuimm::room {

struct ActorRenderState {
    AssetPath image;
    RectI source;
    Vec2 position; // Ground point, room coordinates.
    Vec2 pivot;    // As in the sprite (not mirrored).
    Vec2 scale{1.0f, 1.0f}; // The effective scale, per axis.
    bool flipX = false;
    RectF destination; // Room coordinates.
};

[[nodiscard]] ActorRenderState makeActorRenderState(const animation::SpriteDefinition& sprite, Vec2 position,
                                                    Vec2 scale, bool flipX);

} // namespace schuimm::room
