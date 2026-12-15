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

    void add(const AssetPath& path, ManifestKind kind) { kinds_.try_emplace(path, kind); }

    Status animation(const AssetPath& path)
    {
        if (kinds_.contains(path)) return {};
        add(path, ManifestKind::Animation);
        auto resource = actors_.loadAnimation(path);
        if (!resource) return std::unexpected(resource.error());
        // Spritesheets are resources of their own; every page counts as media, used by a clip or
        // not (a page change alters what the sheet's sprites show).
        if (auto status = sheets((*resource)->spriteSheets); !status) return status;
        for (const auto& clip : (*resource)->clips) {
            for (const auto& frame : clip.frames) add(frame.sprite.image, ManifestKind::Image);
        }
        return {};
    }

    Status scene(std::span<const room::SceneryLayerDefinition> layers, std::span<const room::RoomObjectDefinition> objects)
    {
        for (const auto& layer : layers) {
            if (layer.sprite) add(*layer.sprite, ManifestKind::Image);
            if (layer.animation) {
                for (const auto& [name, path] : layer.animation->resources) {
                    if (auto status = animation(path); !status) return status;
                }
            }
        }
        for (const auto& object : objects) {
            if (object.sprite) add(*object.sprite, ManifestKind::Image);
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
        if (kinds_.contains(path)) return {};
        add(path, ManifestKind::Actor);
        auto resource = actors_.load(path);
        if (!resource) return std::unexpected(resource.error());
        for (const auto& [name, animationResource] : (*resource)->animationResources) {
            if (auto status = animation(animationResource.path); !status) return status;
        }
        if (const auto& rig = (*resource)->rig) {
            // The rig and its clips are resources; their sheets too, with every page and every
            // image a sprite names as media, used now or not.
            add(rig->path, ManifestKind::Rig);
            if (auto status = sheets(rig->rig->spriteSheets); !status) return status;
            for (const auto& image : rig->rig->images) add(image, ManifestKind::Image);
            for (const auto& [clipPath, bound] : rig->clips) {
                add(clipPath, ManifestKind::Clip);
                if (auto status = sheets(bound->clip->spriteSheets); !status) return status;
                for (const auto& image : bound->clip->images) add(image, ManifestKind::Image);
            }
            return (*resource)->forEachSprite([this](const animation::SpriteDefinition& sprite, std::string_view) -> Status {
                add(sprite.image, ManifestKind::Image);
                return {};
            });
        }
        return {};
    }

    Status sheets(std::span<const AssetPath> paths)
    {
        for (const AssetPath& sheetPath : paths) {
            if (kinds_.contains(sheetPath)) continue;
            add(sheetPath, ManifestKind::SpriteSheet);
            auto sheet = actors_.loadSpriteSheet(sheetPath);
            if (!sheet) return std::unexpected(sheet.error());
            for (const auto& page : (*sheet)->pages) add(page.image, ManifestKind::Image);
        }
        return {};
    }

    Result<GameManifest> finish(const std::string& gameId, std::optional<std::span<const std::byte>> program)
    {
        GameManifest manifest;
        manifest.fingerprints.gameId = gameId;
        for (const auto& [path, kind] : kinds_) { // std::map: sorted by path.
            std::vector<std::byte> read;
            std::span<const std::byte> bytes;
            if (kind == ManifestKind::Program && program) {
                bytes = *program;
            } else {
                auto file = locator_.readBytes(path, maxHashedFileBytes);
                if (!file) return std::unexpected(file.error());
                read = std::move(*file);
                bytes = read;
            }
            if (kind == ManifestKind::Program) manifest.fingerprints.program = programFingerprint(bytes);
            manifest.entries.push_back({path, kind, Sha256::of(bytes)});
        }
        const auto [resources, media] = componentFingerprints(manifest.entries);
        manifest.fingerprints.resources = resources;
        manifest.fingerprints.media = media;
        return manifest;
    }

private:
    const AssetLocator& locator_;
    room::ActorLibrary actors_;
    std::map<AssetPath, ManifestKind> kinds_;
};

} // namespace

std::pair<Sha256Digest, Sha256Digest> componentFingerprints(std::span<const ManifestEntry> entries)
{
    Sha256 resources;
    Sha256 media;
    for (const ManifestEntry& entry : entries) {
        if (entry.role() == ManifestRole::Program) continue;
        Sha256& component = entry.role() == ManifestRole::Resource ? resources : media;
        component.update(entry.path.view());
        component.update(std::string_view("\0", 1));
        component.update(toHex(entry.digest));
        component.update("\n");
    }
    return {resources.finish(), media.finish()};
}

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

Result<GameManifest> buildGameManifest(const AssetLocator& locator, const AssetPath& game, GameResourceSources sources,
                                       std::optional<std::span<const std::byte>> program)
{
    auto resource = loadGameResource(locator, game, nullptr, sources, sources.game);
    if (!resource) return std::unexpected(resource.error());
    Collector collector(locator, static_cast<const room::ActorLibrarySources&>(sources));
    collector.add(game, ManifestKind::Game);
    collector.add(resource->program, ManifestKind::Program);
    for (const auto& cursor : resource->cursors) {
        if (cursor.image) collector.add(*cursor.image, ManifestKind::Image);
        // An animated cursor's resource, with its sheets, pages and images.
        if (cursor.animation) {
            if (auto status = collector.animation(*cursor.animation); !status) return std::unexpected(status.error());
        }
    }
    for (const auto& font : resource->fonts) collector.add(font.file, ManifestKind::Font);
    for (const auto& audio : resource->audio) collector.add(audio.file, ManifestKind::Audio);
    std::vector<ManifestRoom> rooms;
    for (const AssetPath& roomPath : resource->rooms) {
        auto room = sources.loadRoom(locator, roomPath);
        if (!room) return std::unexpected(room.error());
        rooms.push_back({room->id, roomPath});
        collector.add(roomPath, ManifestKind::Room);
        if (auto status = collector.scene(room->layers, room->objects); !status) return std::unexpected(status.error());
        for (const auto& placement : room->actors) {
            if (auto status = collector.actor(placement.actor); !status) return std::unexpected(status.error());
        }
        // Every light map, the inactive ones too: a script may select any of them.
        for (const auto& [name, image] : room->lightMaps) collector.add(image, ManifestKind::Image);
        if (room->scaleMap && room->scaleMap->image) collector.add(*room->scaleMap->image, ManifestKind::Image);
    }
    for (const AssetPath& interfacePath : resource->interfaces) {
        auto scene = sources.loadInterface(locator, interfacePath);
        if (!scene) return std::unexpected(scene.error());
        collector.add(interfacePath, ManifestKind::Interface);
        if (auto status = collector.scene(scene->layers, scene->objects); !status) return std::unexpected(status.error());
    }
    auto items = loadGameItems(locator, resource->items, sources, sources.items);
    if (!items) return std::unexpected(items.error());
    for (std::size_t i = 0; i < resource->items.size(); ++i) {
        collector.add(resource->items[i], ManifestKind::Item);
        const ItemResource& item = *(*items)[i];
        if (item.sprite) collector.add(*item.sprite, ManifestKind::Image);
        if (item.animations) {
            // Its animation resources, with their sheets, pages and images, like an object's.
            for (const auto& entry : item.animations->resources) {
                if (auto status = collector.animation(entry.first); !status) return std::unexpected(status.error());
            }
        }
    }
    auto manifest = collector.finish(resource->id, program);
    if (manifest) manifest->rooms = std::move(rooms);
    return manifest;
}

} // namespace schuimm::adventure
