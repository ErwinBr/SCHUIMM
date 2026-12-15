#pragma once

// Compiled game definitions (*.gameb) and items (*.itemb) (Milestone 5, Phase 2): typed binary
// records of the GameResource and ItemDefinition the JSON decoders produced, written by the game
// build (schuimmc --game ... --compiled-assets, CompiledAssets.h) and read by the runtime instead
// of the JSON (GameResourceSources.h). A record stores the validated, normalized definition field
// by field (Resource/RecordIO.h): defaults applied, omissions that mean something kept as
// omissions (an item without "hotspot" is centred on its image), lists in their authored order.
// Items share the speech and object animation codecs of rooms (Room/SceneFields.h).
//
// Paths and names are stored as written and resolved after decoding by the same code as for the
// JSON (loadGameResource, loadItemResource): fonts are opened and checked, cursor images read and
// their hotspots checked, animated cursors' and items' clips looked up, an item's sprite measured.
//
// Container: the shared 32-byte header (Resource/CompiledResource.h), magic "SCGM" (game) or
// "SCIT" (item), format 1.0. The reader checks counts, lengths, enumerators and ranges as it
// reads, then the rules the runtime relies on (extensions and uniqueness of the listed paths,
// unique ids, cursors, the default cursor, the speech font, an opaque transition colour; an item's
// artwork, scale and speech) and returns InvalidData "<source>: compiled game: <field>:
// <reason>". ResourceFormats.md, "Compiled actors, items and game definitions", lists the fields.

#include "Adventure/GameResource.h"
#include "Adventure/ItemResource.h"
#include "Core/Common/Error.h"
#include "Resource/AssetPath.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace schuimm::adventure {

// 2: the virtual resolution and the export settings (Milestone 5, Phase 4).
inline constexpr std::uint16_t compiledGameFormatMajor = 2;
inline constexpr std::uint16_t compiledGameFormatMinor = 0;
inline constexpr std::uint16_t compiledItemFormatMajor = 1;
inline constexpr std::uint16_t compiledItemFormatMinor = 0;
inline constexpr std::uint64_t maxCompiledGameBytes = 16u << 20;

// The bytes of a valid definition (as the JSON decoder returns it). Deterministic; a game's
// resolved cursor clips are not stored.
[[nodiscard]] std::vector<std::byte> encodeGameRecord(const GameResource& game);
[[nodiscard]] std::vector<std::byte> encodeItemRecord(const ItemDefinition& item);

// Errors name `sourceName`, the logical path of the authored resource. The game comes back
// unresolved, like decodeGameResource's.
[[nodiscard]] Result<GameResource> decodeGameRecord(std::span<const std::byte> data, std::string_view sourceName);
[[nodiscard]] Result<ItemDefinition> decodeItemRecord(std::span<const std::byte> data, std::string_view sourceName);

// "ActorDemo.game.json" -> "ActorDemo.gameb" (any other "X.json" -> "X.gameb");
// "Items/Key.item.json" -> "Items/Key.itemb". InvalidArgument otherwise.
[[nodiscard]] Result<AssetPath> compiledGamePath(const AssetPath& game);
[[nodiscard]] Result<AssetPath> compiledItemPath(const AssetPath& item);

} // namespace schuimm::adventure
