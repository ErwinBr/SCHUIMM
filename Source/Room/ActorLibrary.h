#pragma once

// Loads and caches actor resources together with what they reference: animation resources,
// spritesheets and the headers of their images (sizes, for checking source rectangles).
// Everything is immutable and shared: several actors may use one animation resource, several
// animation resources one spritesheet, several pages and sheets one image. No graphics context is
// involved; textures are made separately (RoomGraphics).
//
// The caches form a chain actor -> animation, rig or keyframe clip -> spritesheet -> image
// header, so loading cannot recurse. Keyframe clips are cached unbound: each rigged actor resource
// binds the clips it names to its rig (Pose.h). Resources stay cached until unloadAll(); live actors keep what they use alive
// regardless.
//
// Keyframe clips come from a KeyframeClipSource: by default the JSON loader (*.clip.json); the
// runtime can read compiled clips instead (CompiledResources.h) and the game build its clip cache
// (Adventure/CompiledAssets.h). Either way a clip is named by its logical *.clip.json path.

#include "Animation/AnimationResource.h"
#include "Animation/KeyframeClip.h"
#include "Animation/Rig.h"
#include "Animation/SpriteSheet.h"
#include "Core/Common/Error.h"
#include "Resource/AssetLocator.h"
#include "Resource/AssetPath.h"
#include "Resource/Image/ImageDecoder.h"
#include "Resource/ResourceCache.h"
#include "Room/ActorResource.h"

#include <cstddef>
#include <functional>
#include <memory>

namespace schuimm::room {

class ActorLibrary;

// Produces the keyframe clip at a logical *.clip.json path. `library` gives access to the
// library's spritesheet and image-header caches (what a clip depends on).
using KeyframeClipSource =
    std::function<Result<animation::KeyframeClip>(const AssetPath& clip, ActorLibrary& library)>;

class ActorLibrary {
public:
    // `locator` must outlive the library. An empty `clips` decodes *.clip.json files.
    explicit ActorLibrary(const AssetLocator& locator, KeyframeClipSource clips = {});
    ActorLibrary(const ActorLibrary&) = delete;
    ActorLibrary& operator=(const ActorLibrary&) = delete;

    [[nodiscard]] Result<std::shared_ptr<const ActorResource>> load(const AssetPath& actor);
    [[nodiscard]] Result<std::shared_ptr<const animation::AnimationResource>> loadAnimation(const AssetPath& resource);
    // A spritesheet (*.sprites.json), shared by every animation resource that names it.
    [[nodiscard]] Result<std::shared_ptr<const animation::SpriteSheet>> loadSpriteSheet(const AssetPath& sheet);
    // Rigs (*.rig.json) and keyframe clips (*.clip.json), shared by every actor that names them.
    [[nodiscard]] Result<std::shared_ptr<const animation::Rig>> loadRig(const AssetPath& rig);
    [[nodiscard]] Result<std::shared_ptr<const animation::KeyframeClip>> loadKeyframeClip(const AssetPath& clip);

    // An image's size from its header, through the image-header cache (also used by rooms).
    [[nodiscard]] Result<Extent2D> imageSize(const AssetPath& image);

    void unloadAll();

    [[nodiscard]] std::size_t actorCount() const noexcept { return actors_.size(); }
    [[nodiscard]] std::size_t animationCount() const noexcept { return animations_.size(); }
    [[nodiscard]] std::size_t spriteSheetCount() const noexcept { return spriteSheets_.size(); }
    [[nodiscard]] std::size_t imageCount() const noexcept { return images_.size(); }
    [[nodiscard]] std::size_t rigCount() const noexcept { return rigs_.size(); }
    [[nodiscard]] std::size_t keyframeClipCount() const noexcept { return keyframeClips_.size(); }

private:
    KeyframeClipSource clipSource_;
    ResourceCache<ImageInfo> images_;
    ResourceCache<animation::SpriteSheet> spriteSheets_;
    ResourceCache<animation::AnimationResource> animations_;
    ResourceCache<animation::Rig> rigs_;
    ResourceCache<animation::KeyframeClip> keyframeClips_;
    ResourceCache<ActorResource> actors_;
};

} // namespace schuimm::room
