#include "Adventure/RuntimeManifest.h"

#include "Resource/ResourceName.h"
#include "Core/Common/StringBuilder.h"
#include "Resource/CompiledResource.h"
#include "Resource/RecordIO.h"
#include "Room/CompiledResources.h"

#include <set>
#include <string>

namespace schuimm {

template <>
struct RecordBlank<adventure::ManifestEntry> {
    static adventure::ManifestEntry make() { return {RecordBlank<AssetPath>::make(), {}, {}}; }
};
template <>
struct RecordBlank<adventure::ManifestRoom> {
    static adventure::ManifestRoom make() { return {{}, RecordBlank<AssetPath>::make()}; }
};

} // namespace schuimm

namespace schuimm::adventure {

namespace {

constexpr CompiledFormat manifestFormat{{'S', 'C', 'M', 'F'}, runtimeManifestFormatMajor, runtimeManifestFormatMinor,
                                        maxRuntimeManifestBytes, "runtime manifest"};

// Far above any game, low enough to bound a damaged file's allocations.
constexpr std::size_t maxManifestEntries = 1u << 18;
constexpr std::size_t maxManifestRooms = 65536;

template <class Io, class E>
Status entryFields(Io& io, E& entry)
{
    SCHUIMM_RECORD_TRY(io.path("path", entry.path));
    SCHUIMM_RECORD_TRY(io.enumeration("kind", entry.kind, manifestKindCount));
    return io.digest("digest", entry.digest);
}

template <class Io, class R>
Status roomFields(Io& io, R& room)
{
    SCHUIMM_RECORD_TRY(io.identifier("id", room.id));
    return io.path("path", room.path);
}

template <class Io, class M>
Status manifestFields(Io& io, M& manifest)
{
    SCHUIMM_RECORD_TRY(io.identifier("game_id", manifest.fingerprints.gameId));
    SCHUIMM_RECORD_TRY(io.digest("program", manifest.fingerprints.program));
    SCHUIMM_RECORD_TRY(io.digest("resources", manifest.fingerprints.resources));
    SCHUIMM_RECORD_TRY(io.digest("media", manifest.fingerprints.media));
    SCHUIMM_RECORD_TRY(io.list("entries", manifest.entries, maxManifestEntries,
                               [](auto& io2, auto& entry) -> Status { return entryFields(io2, entry); }));
    return io.list("rooms", manifest.rooms, maxManifestRooms, [](auto& io2, auto& room) -> Status { return roomFields(io2, room); });
}

constexpr std::string_view authoredSuffix(ManifestKind kind)
{
    switch (kind) {
    case ManifestKind::Game: return ".game.json";
    case ManifestKind::Room: return ".room.json";
    case ManifestKind::Actor: return ".actor.json";
    case ManifestKind::Item: return ".item.json";
    case ManifestKind::Interface: return ".interface.json";
    case ManifestKind::Animation: return ".anim.json";
    case ManifestKind::SpriteSheet: return ".sprites.json";
    case ManifestKind::Rig: return ".rig.json";
    case ManifestKind::Clip: return ".clip.json";
    default: return {};
    }
}

Status checkManifest(const RecordReader& reader, const GameManifest& manifest)
{
    std::size_t games = 0;
    std::size_t programs = 0;
    std::set<AssetPath> roomEntries;
    for (std::size_t i = 0; i < manifest.entries.size(); ++i) {
        const ManifestEntry& entry = manifest.entries[i];
        if (i > 0 && !(manifest.entries[i - 1].path < entry.path)) {
            return reader.fail(concat("entries[", i, "].path"),
                               concat("'", entry.path.view(), "' is not after '", manifest.entries[i - 1].path.view(),
                                      "' (entries are sorted and unique)"));
        }
        if (entry.kind == ManifestKind::Game) ++games;
        if (entry.kind == ManifestKind::Program) ++programs;
        if (entry.kind == ManifestKind::Room) roomEntries.insert(entry.path);
    }
    if (games != 1) return reader.fail("entries", concat("has ", games, " game definitions (expected one)"));
    if (programs != 1) return reader.fail("entries", concat("has ", programs, " programs (expected one)"));
    for (std::size_t i = 0; i < manifest.entries.size(); ++i) {
        const auto& entry = manifest.entries[i];
        const auto suffix = authoredSuffix(entry.kind);
        if (!suffix.empty() && !hasResourceSuffix(entry.path.view(), suffix))
            return reader.fail(concat("entries[", i, "].path"), concat("expected a file ending in ", suffix));
    }
    std::set<std::string, std::less<>> ids;
    std::set<AssetPath> paths;
    for (std::size_t i = 0; i < manifest.rooms.size(); ++i) {
        const ManifestRoom& room = manifest.rooms[i];
        if (!ids.insert(room.id).second) return reader.fail(concat("rooms[", i, "].id"), concat("'", room.id, "' is used twice"));
        if (!paths.insert(room.path).second) {
            return reader.fail(concat("rooms[", i, "].path"), concat("'", room.path.view(), "' is listed twice"));
        }
        if (!roomEntries.contains(room.path)) {
            return reader.fail(concat("rooms[", i, "].path"), concat("'", room.path.view(), "' is not an entry of kind room"));
        }
    }
    if (paths.size() != roomEntries.size()) {
        return reader.fail("rooms", concat("lists ", paths.size(), " rooms, but the entries have ", roomEntries.size()));
    }
    const auto [resources, media] = componentFingerprints(manifest.entries);
    if (resources != manifest.fingerprints.resources || media != manifest.fingerprints.media) {
        return reader.fail("entries", "the component fingerprints do not match the entries");
    }
    return {};
}


} // namespace

std::vector<std::byte> encodeRuntimeManifest(const GameManifest& manifest)
{
    ByteWriter out;
    beginCompiledResource(out, manifestFormat);
    RecordWriter writer(out);
    [[maybe_unused]] auto status = manifestFields(writer, manifest);
    return finishCompiledResource(std::move(out));
}

Result<GameManifest> decodeRuntimeManifest(std::span<const std::byte> data, std::string_view sourceName)
{
    auto body = openCompiledResource(data, manifestFormat, sourceName);
    if (!body) return std::unexpected(body.error());
    RecordReader reader(*body, compiledResourceHeaderSize, sourceName, manifestFormat.what);
    GameManifest manifest;
    SCHUIMM_RECORD_TRY(manifestFields(reader, manifest));
    SCHUIMM_RECORD_TRY(reader.finish());
    SCHUIMM_RECORD_TRY(checkManifest(reader, manifest));
    return manifest;
}

Result<AssetPath> runtimeManifestPath(const AssetPath& game)
{
    return compiledResourcePath(game, ".game.json", ".manifestb", "a game resource");
}

Result<GameManifest> readRuntimeManifest(const AssetLocator& compiled, const AssetPath& game)
{
    auto manifest = room::readCompiledResource(compiled, game, runtimeManifestPath(game), maxRuntimeManifestBytes,
                                               manifestFormat.what, "JSON", decodeRuntimeManifest);
    if (!manifest) return manifest;
    // The reader checked that there is exactly one game entry.
    for (const ManifestEntry& entry : manifest->entries) {
        if (entry.kind != ManifestKind::Game || entry.path == game) continue;
        return makeError(ErrorCode::InvalidData,
                         concat(game.view(), ": the runtime manifest in '", compiled.root(), "' belongs to the game '",
                                entry.path.view(), "'; rebuild the compiled assets with schuimmc --game ... --compiled-assets"));
    }
    return manifest;
}

} // namespace schuimm::adventure
