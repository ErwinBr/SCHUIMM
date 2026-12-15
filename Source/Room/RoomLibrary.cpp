#include "Room/RoomLibrary.h"

#include "Core/Common/StringBuilder.h"
#include "Resource/Image/ImageLoader.h"
#include "Room/ActorInstance.h"
#include "Room/RoomResourceLoader.h"
#include "Room/RoomScript.h"

namespace schuimm::room {

RoomLibrary::RoomLibrary(const AssetLocator& locator, std::shared_ptr<const script::Program> program,
                         ResourceSources sources)
    : locator_(locator)
    , program_(std::move(program))
    , sources_(std::move(sources))
    , resources_(locator, [this](const AssetLocator& l, const AssetPath& room) { return sources_.loadRoom(l, room); })
    , actors_(locator, static_cast<const ActorLibrarySources&>(sources_))
{
}

Status validateRoomActors(const LoadedRoom& room)
{
    if (!room.resource) return makeError(ErrorCode::InvalidArgument, "no room resource");
    const auto& placements = room.resource->actors;
    if (room.actors.size() != placements.size()) {
        return makeError(ErrorCode::InvalidArgument, concat(placements.size(), " actor placements but ",
                                                            room.actors.size(), " actor resources"));
    }
    for (std::size_t i = 0; i < placements.size(); ++i) {
        const auto fail = [&](const Error& error) {
            return makeError(error.code, concat("actors[", i, "] ('", placements[i].id, "'): ", error.message));
        };
        if (!room.actors[i]) return fail(Error{ErrorCode::InvalidArgument, "no actor resource"});
        const ActorConfiguration configuration = placementConfiguration(placements[i], *room.actors[i]);
        if (auto clip = room.actors[i]->resolve(configuration.animation, configuration.facing); !clip) {
            return fail(clip.error());
        }
    }
    return {};
}

Result<LoadedRoom> RoomLibrary::load(const AssetPath& room)
{
    auto resource = resources_.load(ResourceId<RoomResource>(room));
    if (!resource) return std::unexpected(resource.error());
    LoadedRoom loaded{*resource, nullptr, {}, nullptr, {}, {}};
    if (auto status = loadActors(room, loaded); !status) return std::unexpected(status.error());
    if (auto navigation = navigationFor(room, *loaded.resource); !navigation) {
        return std::unexpected(navigation.error());
    } else {
        loaded.navigation = std::move(*navigation);
    }
    bool scripted = loaded.resource->script.has_value();
    if (auto status = validateRoomScript(*loaded.resource, program_.get()); !status) {
        return makeError(status.error().code, concat(room.view(), ": ", status.error().message));
    }
    const auto& placements = loaded.resource->actors;
    for (std::size_t i = 0; i < loaded.actors.size(); ++i) {
        if (auto status = validateActorScript(*loaded.actors[i], program_.get()); !status) {
            return makeError(status.error().code, concat(room.view(), ": actors[", i, "] ('", placements[i].id, "'): ",
                                                         placements[i].actor.view(), ": ", status.error().message));
        }
        scripted = scripted || loaded.actors[i]->script.has_value();
    }
    if (scripted) loaded.script = program_;
    auto artwork = loadArtwork(room, loaded.resource->layers, loaded.resource->objects, loaded.actors, placements);
    if (!artwork) return std::unexpected(artwork.error());
    loaded.imageSizes = std::move(artwork->imageSizes);
    loaded.objectAnimations = std::move(artwork->objectAnimations);
    loaded.layerAnimations = std::move(artwork->layerAnimations);
    loaded.alphaMasks = std::move(artwork->alphaMasks);
    std::erase_if(environmentMaps_, [](const auto& item) { return item.second.expired(); });
    for (const auto& [name, image] : loaded.resource->lightMaps) {
        auto map = loadEnvironmentMap(image, EnvironmentMap::Channels::Rgb);
        if (!map) {
            return makeError(map.error().code, concat(room.view(), ": light_maps.", name, ": ", map.error().message));
        }
        loaded.lightMaps.emplace(name, std::move(*map));
    }
    if (const auto& scale = loaded.resource->scaleMap; scale && scale->image) {
        auto map = loadEnvironmentMap(*scale->image, EnvironmentMap::Channels::Grey);
        if (!map) return makeError(map.error().code, concat(room.view(), ": scale_map.image: ", map.error().message));
        loaded.scaleMap = std::move(*map);
    }
    return loaded;
}

Status RoomLibrary::loadActors(const AssetPath& room, LoadedRoom& loaded)
{
    const auto& placements = loaded.resource->actors;
    loaded.actors.reserve(placements.size());
    for (std::size_t i = 0; i < placements.size(); ++i) {
        auto actor = actors_.load(placements[i].actor);
        if (!actor) {
            return makeError(actor.error().code, concat(room.view(), ": actors[", i, "] ('", placements[i].id,
                                                        "'): ", actor.error().message));
        }
        loaded.actors.push_back(std::move(*actor));
    }
    if (auto status = validateRoomActors(loaded); !status) {
        return makeError(status.error().code, concat(room.view(), ": ", status.error().message));
    }
    return {};
}

Result<std::vector<LoadedInterface>> RoomLibrary::loadInterfaces(std::span<const AssetPath> paths)
{
    std::vector<LoadedInterface> scenes;
    std::map<std::string, AssetPath, std::less<>> ids;
    for (const auto& path : paths) {
        auto resource = sources_.loadInterface(locator_, path);
        if (!resource) return std::unexpected(resource.error());
        const auto [previous, inserted] = ids.try_emplace(resource->id, path);
        if (!inserted) {
            return makeError(ErrorCode::InvalidData, concat(path.view(), ": duplicate interface id '", resource->id,
                                                            "' already declared by ", previous->second.view()));
        }
        auto artwork = loadSceneArtwork(path, resource->layers, resource->objects);
        if (!artwork) return std::unexpected(artwork.error());
        scenes.push_back({std::make_shared<const InterfaceResource>(std::move(*resource)), std::move(*artwork)});
    }
    return scenes;
}

Result<SceneArtwork> RoomLibrary::loadSceneArtwork(const AssetPath& source, std::span<const SceneryLayerDefinition> layers,
                                                  std::span<const RoomObjectDefinition> objects)
{
    return loadArtwork(source, layers, objects, {}, {});
}

Result<std::shared_ptr<const AlphaMask>> RoomLibrary::loadAlphaMask(const AssetPath& path)
{
    if (const auto found = alphaMasks_.find(path); found != alphaMasks_.end()) {
        if (auto mask = found->second.lock()) return mask;
    }
    auto image = loadImage(locator_, path);
    if (!image) return std::unexpected(image.error());
    auto mask = std::make_shared<const AlphaMask>(*image);
    alphaMasks_[path] = mask;
    return mask;
}

Result<std::shared_ptr<const EnvironmentMap>> RoomLibrary::loadEnvironmentMap(const AssetPath& path,
                                                                            EnvironmentMap::Channels channels)
{
    const auto key = std::pair{path, channels};
    if (const auto found = environmentMaps_.find(key); found != environmentMaps_.end()) {
        if (auto map = found->second.lock()) return map;
    }
    auto image = loadImage(locator_, path);
    if (!image) return std::unexpected(image.error());
    auto map = channels == EnvironmentMap::Channels::Rgb ? EnvironmentMap::fromRgb(*image) : EnvironmentMap::fromGrey(*image);
    if (!map) return makeError(map.error().code, concat("'", path.view(), "': ", map.error().message));
    auto shared = std::make_shared<const EnvironmentMap>(std::move(*map));
    environmentMaps_[key] = shared;
    return shared;
}

Result<SceneArtwork> RoomLibrary::loadArtwork(const AssetPath& room, std::span<const SceneryLayerDefinition> layers,
                                              std::span<const RoomObjectDefinition> objects,
                                              std::span<const std::shared_ptr<const ActorResource>> actors,
                                              std::span<const ActorPlacement> placements)
{
    SceneArtwork artwork;
    const auto add = [&](const AssetPath& image, std::string_view path) -> Status {
        if (artwork.imageSizes.contains(image)) return {};
        auto size = actors_.imageSize(image);
        if (!size) return makeError(size.error().code, concat(room.view(), ": ", path, ": ", size.error().message));
        artwork.imageSizes.emplace(image, *size);
        return {};
    };
    for (std::size_t i = 0; i < layers.size(); ++i) {
        if (!layers[i].sprite) continue;
        if (auto status = add(*layers[i].sprite, concat("layers[", i, "].sprite")); !status) return std::unexpected(status.error());
    }
    for (std::size_t i = 0; i < objects.size(); ++i) {
        if (!objects[i].sprite) continue;
        if (auto status = add(*objects[i].sprite, concat("objects[", i, "].sprite")); !status) return std::unexpected(status.error());
    }
    artwork.objectAnimations.assign(objects.size(), nullptr);
    const AnimationLoader load = [this](const AssetPath& path) { return actors_.loadAnimation(path); };
    for (std::size_t i = 0; i < objects.size(); ++i) {
        if (!objects[i].animation) continue;
        auto set = resolveObjectAnimations(*objects[i].animation, load);
        if (!set) {
            return makeError(set.error().code, concat(room.view(), ": objects[", i, "] ('", objects[i].id, "'): ",
                                                      set.error().message));
        }
        artwork.objectAnimations[i] = std::move(*set);
    }
    artwork.layerAnimations.assign(layers.size(), nullptr);
    for (std::size_t i = 0; i < layers.size(); ++i) {
        if (!layers[i].animation) continue;
        auto set = resolveObjectAnimations(*layers[i].animation, load);
        if (!set) {
            return makeError(set.error().code, concat(room.view(), ": layers[", i, "] ('", layers[i].id, "'): ",
                                                      set.error().message));
        }
        artwork.layerAnimations[i] = std::move(*set);
    }
    std::erase_if(alphaMasks_, [](const auto& item) { return item.second.expired(); });
    const auto addMask = [&](const AssetPath& path) -> Status {
        if (artwork.alphaMasks.contains(path)) return {};
        auto mask = loadAlphaMask(path);
        if (!mask) return makeError(mask.error().code, concat(room.view(), ": ", mask.error().message));
        if (auto size = artwork.imageSizes.find(path); size != artwork.imageSizes.end() && size->second != (*mask)->size()) {
            return makeError(ErrorCode::InvalidData,
                             concat(room.view(), ": image size changed while loading '", path.view(), "'"));
        }
        artwork.alphaMasks.emplace(path, std::move(*mask));
        return {};
    };
    const auto addAnimation = [&](const animation::AnimationResource& resource) -> Status {
        for (const auto& clip : resource.clips) {
            for (const auto& frame : clip.frames) {
                if (auto status = addMask(frame.sprite.image); !status) return std::unexpected(status.error());
                const auto size = artwork.alphaMasks.at(frame.sprite.image)->size();
                if (frame.sprite.source.x + frame.sprite.source.width > size.width || frame.sprite.source.y + frame.sprite.source.height > size.height) {
                    return makeError(ErrorCode::InvalidData,
                                     concat(room.view(), ": animation source rectangle exceeds '", frame.sprite.image.view(), "'"));
                }
            }
        }
        return {};
    };
    // Every layer's artwork: a script can make any layer block picking (set_blocks_picking).
    for (std::size_t i = 0; i < layers.size(); ++i) {
        if (layers[i].sprite) {
            if (auto status = addMask(*layers[i].sprite); !status) return std::unexpected(status.error());
        }
        if (const auto& animations = artwork.layerAnimations[i]) {
            for (const auto& [path, resource] : animations->resources) {
                if (auto status = addAnimation(*resource); !status) return std::unexpected(status.error());
            }
        }
    }
    for (std::size_t i = 0; i < objects.size(); ++i) {
        const auto& definition = objects[i];
        if (definition.hitArea) continue;
        if (definition.sprite) {
            if (auto status = addMask(*definition.sprite); !status) return std::unexpected(status.error());
        }
        if (const auto& animations = artwork.objectAnimations[i]) {
            for (const auto& [path, resource] : animations->resources) {
                if (auto status = addAnimation(*resource); !status) return std::unexpected(status.error());
            }
        }
    }
    for (std::size_t i = 0; i < actors.size(); ++i) {
        const auto& actor = *actors[i];
        if (actor.hitArea || placements[i].hitArea) continue;
        // Every image the actor can show: its animation resources' frames, or its rig's and
        // keyframe clips' sprites.
        const auto addSprite = [&](const animation::SpriteDefinition& sprite, std::string_view) -> Status {
            if (auto status = addMask(sprite.image); !status) return status;
            const auto size = artwork.alphaMasks.at(sprite.image)->size();
            if (sprite.source.x + sprite.source.width > size.width || sprite.source.y + sprite.source.height > size.height) {
                return makeError(ErrorCode::InvalidData,
                                 concat(room.view(), ": animation source rectangle exceeds '", sprite.image.view(), "'"));
            }
            return {};
        };
        if (auto status = actor.forEachSprite(addSprite); !status) return std::unexpected(status.error());
    }
    return artwork;
}

Result<std::shared_ptr<const navigation::NavigationMap>> RoomLibrary::navigationFor(const AssetPath& room,
                                                                                   const RoomResource& resource)
{
    if (resource.walkableAreas.empty()) return std::shared_ptr<const navigation::NavigationMap>();
    if (const auto cached = navigation_.find(room); cached != navigation_.end()) return cached->second;
    std::vector<std::vector<Vec2>> polygons;
    polygons.reserve(resource.walkableAreas.size());
    for (const WalkableArea& area : resource.walkableAreas) polygons.push_back(area.points);
    auto map = navigation::NavigationMap::create(std::move(polygons));
    if (!map) return makeError(map.error().code, concat(room.view(), ": navigation: ", map.error().message));
    navigation_.emplace(room, *map);
    return std::move(*map);
}

void RoomLibrary::unloadAll()
{
    resources_.unloadAll();
    alphaMasks_.clear();
    environmentMaps_.clear();
    navigation_.clear();
    actors_.unloadAll();
}

} // namespace schuimm::room
