#include "Adventure/GameManifest.h"

#include "Adventure/GameResource.h"
#include "Adventure/ItemResource.h"
#include "Core/Common/StringBuilder.h"
#include "Room/ActorLibrary.h"
#include "Room/ActorResourceLoader.h"
#include "Room/InterfaceResource.h"
#include "Room/RoomResourceLoader.h"

#include <algorithm>
#include <map>

namespace schuimm::adventure {

namespace {

// Media files can be large (music); a game file larger than this is not a supported asset.
constexpr std::uint64_t maxHashedFileBytes = 1ull << 30;

class Collector {
public:
    Collector(const AssetLocator& locator, room::ActorLibrarySources sources)
        : locator_(locator)
        , actors_(locator, std::move(sources))
    {
    }

    void add(const AssetPath& path, ManifestRole role) { roles_.try_emplace(path, role); }

    Status animation(const AssetPath& path)
    {
        if (roles_.contains(path)) return {};
        add(path, ManifestRole::Resource);
        auto resource = actors_.loadAnimation(path);
        if (!resource) return std::unexpected(resource.error());
        // Spritesheets are resources of their own; every page counts as media, used by a clip or
        // not (a page change alters what the sheet's sprites show).
        if (auto status = sheets((*resource)->spriteSheets); !status) return status;
        for (const auto& clip : (*resource)->clips) {
            for (const auto& frame : clip.frames) add(frame.sprite.image, ManifestRole::Media);
        }
        return {};
    }

    Status scene(std::span<const room::SceneryLayerDefinition> layers, std::span<const room::RoomObjectDefinition> objects)
    {
        for (const auto& layer : layers) {
            if (layer.sprite) add(*layer.sprite, ManifestRole::Media);
            if (layer.animation) {
                for (const auto& [name, path] : layer.animation->resources) {
                    if (auto status = animation(path); !status) return status;
                }
            }
        }
        for (const auto& object : objects) {
            if (object.sprite) add(*object.sprite, ManifestRole::Media);
            if (object.animation) {
                for (const auto& [name, path] : object.animation->resources) {
                    if (auto status = animation(path); !status) return status;
                }
            }
        }
        return {};
    }

    Status actor(const AssetPath& path)
    {
        if (roles_.contains(path)) return {};
        add(path, ManifestRole::Resource);
        auto resource = actors_.load(path);
        if (!resource) return std::unexpected(resource.error());
        for (const auto& [name, animationResource] : (*resource)->animationResources) {
            if (auto status = animation(animationResource.path); !status) return status;
        }
        if (const auto& rig = (*resource)->rig) {
            // The rig and its clips are resources; their sheets too, with every page and every
            // image a sprite names as media, used now or not.
            add(rig->path, ManifestRole::Resource);
            if (auto status = sheets(rig->rig->spriteSheets); !status) return status;
            for (const auto& image : rig->rig->images) add(image, ManifestRole::Media);
            for (const auto& [clipPath, bound] : rig->clips) {
                add(clipPath, ManifestRole::Resource);
                if (auto status = sheets(bound->clip->spriteSheets); !status) return status;
                for (const auto& image : bound->clip->images) add(image, ManifestRole::Media);
            }
            return (*resource)->forEachSprite([this](const animation::SpriteDefinition& sprite, std::string_view) -> Status {
                add(sprite.image, ManifestRole::Media);
                return {};
            });
        }
        return {};
    }

    Status sheets(std::span<const AssetPath> paths)
    {
        for (const AssetPath& sheetPath : paths) {
            if (roles_.contains(sheetPath)) continue;
            add(sheetPath, ManifestRole::Resource);
            auto sheet = actors_.loadSpriteSheet(sheetPath);
            if (!sheet) return std::unexpected(sheet.error());
            for (const auto& page : (*sheet)->pages) add(page.image, ManifestRole::Media);
        }
        return {};
    }

    Result<GameManifest> finish(const std::string& gameId)
    {
        GameManifest manifest;
        manifest.fingerprints.gameId = gameId;
        Sha256 resources;
        Sha256 media;
        for (const auto& [path, role] : roles_) { // std::map: sorted by path.
            auto bytes = locator_.readBytes(path, maxHashedFileBytes);
            if (!bytes) return std::unexpected(bytes.error());
            ManifestEntry entry{path, role, Sha256::of(*bytes)};
            if (role == ManifestRole::Program) {
                manifest.fingerprints.program = programFingerprint(*bytes);
            } else {
                Sha256& component = role == ManifestRole::Resource ? resources : media;
                component.update(path.view());
                component.update(std::string_view("\0", 1));
                component.update(toHex(entry.digest));
                component.update("\n");
            }
            manifest.entries.push_back(std::move(entry));
        }
        manifest.fingerprints.resources = resources.finish();
        manifest.fingerprints.media = media.finish();
        return manifest;
    }

private:
    const AssetLocator& locator_;
    room::ActorLibrary actors_;
    std::map<AssetPath, ManifestRole> roles_;
};

} // namespace

Sha256Digest programFingerprint(std::span<const std::byte> bytecode) noexcept
{
    constexpr std::size_t headerSize = 32;
    if (bytecode.size() < headerSize) return Sha256::of(bytecode);
    Sha256 hash;
    hash.update(bytecode.subspan(0, 12));  // Magic, format and language versions.
    hash.update(bytecode.subspan(16, 12)); // Flags, file size, section count.
    hash.update(bytecode.subspan(headerSize));
    return hash.finish();
}

Result<GameManifest> buildGameManifest(const AssetLocator& locator, const AssetPath& game, GameResourceSources sources)
{
    auto resource = loadGameResource(locator, game, nullptr, sources, sources.game);
    if (!resource) return std::unexpected(resource.error());
    Collector collector(locator, static_cast<const room::ActorLibrarySources&>(sources));
    collector.add(game, ManifestRole::Resource);
    collector.add(resource->program, ManifestRole::Program);
    for (const auto& cursor : resource->cursors) {
        if (cursor.image) collector.add(*cursor.image, ManifestRole::Media);
        // An animated cursor's resource, with its sheets, pages and images.
        if (cursor.animation) {
            if (auto status = collector.animation(*cursor.animation); !status) return std::unexpected(status.error());
        }
    }
    for (const auto& font : resource->fonts) collector.add(font.file, ManifestRole::Media);
    for (const auto& audio : resource->audio) collector.add(audio.file, ManifestRole::Media);
    for (const AssetPath& roomPath : resource->rooms) {
        auto room = sources.loadRoom(locator, roomPath);
        if (!room) return std::unexpected(room.error());
        collector.add(roomPath, ManifestRole::Resource);
        if (auto status = collector.scene(room->layers, room->objects); !status) return std::unexpected(status.error());
        for (const auto& placement : room->actors) {
            if (auto status = collector.actor(placement.actor); !status) return std::unexpected(status.error());
        }
        // Every light map, the inactive ones too: a script may select any of them.
        for (const auto& [name, image] : room->lightMaps) collector.add(image, ManifestRole::Media);
        if (room->scaleMap && room->scaleMap->image) collector.add(*room->scaleMap->image, ManifestRole::Media);
    }
    for (const AssetPath& interfacePath : resource->interfaces) {
        auto scene = sources.loadInterface(locator, interfacePath);
        if (!scene) return std::unexpected(scene.error());
        collector.add(interfacePath, ManifestRole::Resource);
        if (auto status = collector.scene(scene->layers, scene->objects); !status) return std::unexpected(status.error());
    }
    auto items = loadGameItems(locator, resource->items, sources, sources.items);
    if (!items) return std::unexpected(items.error());
    for (std::size_t i = 0; i < resource->items.size(); ++i) {
        collector.add(resource->items[i], ManifestRole::Resource);
        const ItemResource& item = *(*items)[i];
        if (item.sprite) collector.add(*item.sprite, ManifestRole::Media);
        if (item.animations) {
            // Its animation resources, with their sheets, pages and images, like an object's.
            for (const auto& entry : item.animations->resources) {
                if (auto status = collector.animation(entry.first); !status) return std::unexpected(status.error());
            }
        }
    }
    return collector.finish(resource->id);
}

} // namespace schuimm::adventure
