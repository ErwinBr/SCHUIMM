#pragma once

// Compiled rooms (*.roomb) and interfaces (*.interfaceb) (Milestone 5, Phase 2): typed binary
// records of the RoomResource and InterfaceResource the JSON loader produced, written by the game
// build (schuimmc --game ... --compiled-assets, Adventure/CompiledAssets.h) and read by the
// runtime instead of the JSON. A record stores the validated, normalized definition field by
// field (Resource/RecordIO.h): defaults already applied, omissions that mean something kept as
// omissions (an object without "pauseable" still follows its room), collections in their
// authored order. Rooms and interfaces share the scenery layer and object codecs.
//
// Asset paths, clip and animation names are stored as written; the runtime resolves them through
// its loaders after decoding (RoomLibrary), as for a JSON room. Checking that the referenced files
// exist (verifyRoomAssets) is the game build's job, not the reader's.
//
// Container: the shared 32-byte header (Resource/CompiledResource.h), magic "SCRM" (rooms) or
// "SCIF" (interfaces), format 1.0. The reader checks counts, lengths, enumerators and ranges as
// it reads, then the cross-field rules the runtime relies on (unique ids, one kind of artwork,
// animation references, depth lines, appearance capabilities, polygons, scale maps, rooms-only
// properties) and returns InvalidData "<source>: compiled room: <field>: <reason>". Authoring
// diagnostics stay with the JSON loader. ResourceFormats.md, "Compiled rooms and interfaces",
// lists the fields.

#include "Core/Common/Error.h"
#include "Resource/AssetPath.h"
#include "Room/InterfaceResource.h"
#include "Room/RoomResource.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace schuimm::room {

inline constexpr std::uint16_t compiledRoomFormatMajor = 1;
inline constexpr std::uint16_t compiledRoomFormatMinor = 0;
inline constexpr std::uint16_t compiledInterfaceFormatMajor = 1;
inline constexpr std::uint16_t compiledInterfaceFormatMinor = 0;
inline constexpr std::uint64_t maxCompiledSceneBytes = 16u << 20;

// The bytes of a valid resource (as the JSON loader returns it). Deterministic.
[[nodiscard]] std::vector<std::byte> encodeRoomRecord(const RoomResource& room);
[[nodiscard]] std::vector<std::byte> encodeInterfaceRecord(const InterfaceResource& scene);

// Errors name `sourceName`, the logical path of the authored resource.
[[nodiscard]] Result<RoomResource> decodeRoomRecord(std::span<const std::byte> data, std::string_view sourceName);
[[nodiscard]] Result<InterfaceResource> decodeInterfaceRecord(std::span<const std::byte> data,
                                                              std::string_view sourceName);

// "Rooms/Hall.room.json" -> "Rooms/Hall.roomb" (any other *.json room: "X.json" -> "X.roomb");
// "Interface/Menu.interface.json" -> "Interface/Menu.interfaceb". InvalidArgument otherwise.
[[nodiscard]] Result<AssetPath> compiledRoomPath(const AssetPath& room);
[[nodiscard]] Result<AssetPath> compiledInterfacePath(const AssetPath& scene);

} // namespace schuimm::room
