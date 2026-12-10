#include "Room/ActorLibrary.h"

#include "Animation/AnimationResourceLoader.h"
#include "Animation/SpriteSheetLoader.h"
#include "Resource/Image/ImageLoader.h"
#include "Room/ActorResourceLoader.h"

namespace schuimm::room {

ActorLibrary::ActorLibrary(const AssetLocator& locator)
    : images_(locator, loadImageInfo)
    , spriteSheets_(locator,
                    [this](const AssetLocator& l, const AssetPath& asset) {
                        return animation::loadSpriteSheet(l, asset, images_);
                    })
    , animations_(locator,
                  [this](const AssetLocator& l, const AssetPath& asset) {
                      return animation::loadAnimationResource(
                          l, asset, images_, [this](const AssetPath& sheet) { return loadSpriteSheet(sheet); });
                  })
    , actors_(locator, [this](const AssetLocator& l, const AssetPath& asset) {
        const AnimationResolver resolver = [this](const AssetPath& resource) { return loadAnimation(resource); };
        return loadActorResource(l, asset, resolver);
    })
{
}

Result<std::shared_ptr<const ActorResource>> ActorLibrary::load(const AssetPath& actor)
{
    return actors_.load(ResourceId<ActorResource>(actor));
}

Result<std::shared_ptr<const animation::AnimationResource>> ActorLibrary::loadAnimation(const AssetPath& resource)
{
    return animations_.load(ResourceId<animation::AnimationResource>(resource));
}

Result<std::shared_ptr<const animation::SpriteSheet>> ActorLibrary::loadSpriteSheet(const AssetPath& sheet)
{
    return spriteSheets_.load(ResourceId<animation::SpriteSheet>(sheet));
}

Result<Extent2D> ActorLibrary::imageSize(const AssetPath& image)
{
    auto info = images_.load(ResourceId<ImageInfo>(image));
    if (!info) return std::unexpected(info.error());
    return (*info)->size;
}

void ActorLibrary::unloadAll()
{
    actors_.unloadAll();
    animations_.unloadAll();
    spriteSheets_.unloadAll();
    images_.unloadAll();
}

} // namespace schuimm::room
