#include "RoomGraphics/RoomTextures.h"

#include "Core/Common/StringBuilder.h"

#include <utility>
#include <vector>

namespace schuimm::room {

Result<RoomTextures> RoomTextures::prepare(TextureCache& textures, const LoadedRoom& room, TextureSettings settings)
{
    return prepareArtwork(textures, room.imageSizes, room.objectAnimations, room.layerAnimations, room.actors, settings);
}

Result<RoomTextures> RoomTextures::prepareScene(TextureCache& textures, const SceneArtwork& artwork,
                                                 TextureSettings settings)
{
    return prepareArtwork(textures, artwork.imageSizes, artwork.objectAnimations, artwork.layerAnimations, {}, settings);
}

Result<RoomTextures> RoomTextures::prepareArtwork(
    TextureCache& textures, const std::map<AssetPath, Extent2D>& sizes,
    std::span<const std::shared_ptr<const ObjectAnimationSet>> objectAnimations,
    std::span<const std::shared_ptr<const ObjectAnimationSet>> layerAnimations,
    std::span<const std::shared_ptr<const ActorResource>> actors, TextureSettings settings)
{
    RoomTextures prepared;
    // Layers and objects: their size must match the header size they are placed with.
    for (const auto& [image, size] : sizes) {
        auto texture = textures.load(ResourceId<Image>(image), settings);
        if (!texture) return std::unexpected(texture.error());
        if ((*texture)->size() != size) {
            return makeError(ErrorCode::InvalidData, concat("texture of '", image.view(), "' is ", (*texture)->size().width,
                                                            "x", (*texture)->size().height, ", but its header said ",
                                                            size.width, "x", size.height));
        }
        prepared.textures_.emplace(image, std::move(*texture));
    }
    // Every clip of every animation resource an actor, animated object or animated layer uses.
    const auto addSprite = [&](const animation::SpriteDefinition& sprite, std::string_view where) -> Status {
        auto& slot = prepared.textures_[sprite.image];
        if (!slot) {
            auto texture = textures.load(ResourceId<Image>(sprite.image), settings);
            if (!texture) return std::unexpected(texture.error());
            slot = std::move(*texture);
        }
        const Extent2D size = slot->size();
        const RectI& source = sprite.source;
        if (source.x + source.width > size.width || source.y + source.height > size.height) {
            return makeError(ErrorCode::InvalidData, concat(where, ": source rectangle does not fit the ", size.width, "x",
                                                            size.height, " texture of '", sprite.image.view(), "'"));
        }
        return {};
    };
    // Every sprite an actor can show: its animation resources' frames, or its rig's rest sprites
    // and its keyframe clips' sprites.
    for (const auto& actor : actors) {
        if (!actor) continue;
        if (auto status = actor->forEachSprite(addSprite); !status) return std::unexpected(status.error());
    }
    for (const auto animations : {objectAnimations, layerAnimations}) {
        for (const auto& set : animations) {
            if (!set) continue;
            for (const auto& [path, resource] : set->resources) {
                for (const animation::AnimationClip& clip : resource->clips) {
                    for (std::size_t i = 0; i < clip.frames.size(); ++i) {
                        const auto where = concat(path.view(), ": clips.", clip.name, ".frames[", i, "]");
                        if (auto status = addSprite(clip.frames[i].sprite, where); !status) {
                            return std::unexpected(status.error());
                        }
                    }
                }
            }
        }
    }
    return prepared;
}

const Texture* RoomTextures::find(const AssetPath& image) const noexcept
{
    const auto found = textures_.find(image);
    return found == textures_.end() ? nullptr : found->second.get();
}

} // namespace schuimm::room
