#include "Room/ActorLibrary.h"

#include "Animation/AnimationResourceLoader.h"
#include "Animation/KeyframeClipLoader.h"
#include "Animation/RigLoader.h"
#include "Animation/SpriteSheetLoader.h"
#include "Resource/Image/ImageLoader.h"
#include "Room/ActorResourceLoader.h"

#include <utility>

namespace schuimm::room {

ActorLibrary::ActorLibrary(const AssetLocator& locator, ActorLibrarySources sources)
    : sources_(std::move(sources))
    , images_(locator, loadImageInfo)
    , spriteSheets_(locator,
                    [this](const AssetLocator& l, const AssetPath& asset) -> Result<animation::SpriteSheet> {
                        if (sources_.spriteSheets) return sources_.spriteSheets(asset, *this);
                        return animation::loadSpriteSheet(l, asset, images_);
                    })
    , animations_(locator,
                  [this](const AssetLocator& l, const AssetPath& asset) -> Result<animation::AnimationResource> {
                      if (sources_.animations) return sources_.animations(asset, *this);
                      return animation::loadAnimationResource(
                          l, asset, images_, [this](const AssetPath& sheet) { return loadSpriteSheet(sheet); });
                  })
    , rigs_(locator,
            [this](const AssetLocator& l, const AssetPath& asset) -> Result<animation::Rig> {
                if (sources_.rigs) return sources_.rigs(asset, *this);
                return animation::loadRig(l, asset, images_, [this](const AssetPath& sheet) { return loadSpriteSheet(sheet); });
            })
    , keyframeClips_(locator,
                     [this](const AssetLocator& l, const AssetPath& asset) -> Result<animation::KeyframeClip> {
                         if (sources_.clips) return sources_.clips(asset, *this);
                         return animation::loadKeyframeClip(l, asset, images_,
                                                            [this](const AssetPath& sheet) { return loadSpriteSheet(sheet); });
                     })
    , actors_(locator, [this](const AssetLocator& l, const AssetPath& asset) -> Result<ActorResource> {
        if (sources_.actors) return sources_.actors(asset, *this);
        const AnimationResolver resolver = [this](const AssetPath& resource) { return loadAnimation(resource); };
        const RigResolvers rigs{[this](const AssetPath& rig) { return loadRig(rig); },
                                [this](const AssetPath& clip) { return loadKeyframeClip(clip); }};
        return loadActorResource(l, asset, resolver, rigs);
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

Result<std::shared_ptr<const animation::Rig>> ActorLibrary::loadRig(const AssetPath& rig)
{
    return rigs_.load(ResourceId<animation::Rig>(rig));
}

Result<std::shared_ptr<const animation::KeyframeClip>> ActorLibrary::loadKeyframeClip(const AssetPath& clip)
{
    return keyframeClips_.load(ResourceId<animation::KeyframeClip>(clip));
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
    rigs_.unloadAll();
    keyframeClips_.unloadAll();
    spriteSheets_.unloadAll();
    images_.unloadAll();
}

} // namespace schuimm::room
