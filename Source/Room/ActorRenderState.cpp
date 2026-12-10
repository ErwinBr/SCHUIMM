#include "Room/ActorRenderState.h"

namespace schuimm::room {

ActorRenderState makeActorRenderState(const animation::SpriteDefinition& sprite, Vec2 position, float scale, bool flipX)
{
    const auto width = static_cast<float>(sprite.source.width);
    const auto height = static_cast<float>(sprite.source.height);
    const float pivotX = flipX ? width - sprite.pivot.x : sprite.pivot.x;
    return ActorRenderState{
        sprite.image,
        sprite.source,
        position,
        sprite.pivot,
        scale,
        flipX,
        RectF{position.x - pivotX * scale, position.y - sprite.pivot.y * scale, width * scale, height * scale},
    };
}

} // namespace schuimm::room
