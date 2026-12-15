#include "Adventure/GameOutput.h"

#include "Adventure/RuntimeManifest.h"
#include "Core/Common/StringBuilder.h"

#include <algorithm>

namespace schuimm::adventure {

namespace {

std::string_view kindName(ManifestKind kind)
{
    switch (kind) {
    case ManifestKind::Game: return "game definition";
    case ManifestKind::Program: return "program";
    case ManifestKind::Room: return "room";
    case ManifestKind::Interface: return "interface";
    case ManifestKind::Actor: return "actor";
    case ManifestKind::Item: return "item";
    case ManifestKind::Animation: return "animation resource";
    case ManifestKind::SpriteSheet: return "spritesheet";
    case ManifestKind::Rig: return "rig";
    case ManifestKind::Clip: return "keyframe clip";
    case ManifestKind::Image: return "image";
    case ManifestKind::Font: return "font";
    case ManifestKind::Audio: return "audio file";
    }
    return "file";
}

std::string folded(std::string_view path)
{
    std::string out(path);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

} // namespace

std::string describeOutputInput(const GameOutputFile& file)
{
    switch (file.source) {
    case GameOutputSource::RuntimeManifest: return concat("the runtime manifest of ", file.input.view());
    case GameOutputSource::Object: return concat("the compiled ", kindName(file.kind), " ", file.input.view());
    case GameOutputSource::Program:
    case GameOutputSource::Media: return concat("the ", kindName(file.kind), " ", file.input.view());
    }
    return std::string(file.input.view());
}

Result<std::vector<GameOutputFile>> planGameOutput(const GameManifest& manifest, const AssetPath& game,
                                                   const std::map<AssetPath, AssetPath>& objectOf)
{
    std::vector<GameOutputFile> files;
    files.reserve(manifest.entries.size() + 1);
    for (const ManifestEntry& entry : manifest.entries) {
        switch (entry.role()) {
        case ManifestRole::Resource: {
            const auto object = objectOf.find(entry.path);
            if (object == objectOf.end()) {
                return makeError(ErrorCode::InvalidState,
                                 concat(entry.path.view(), ": not compiled in this build, so it cannot be published"));
            }
            files.push_back({object->second.string(), GameOutputSource::Object, entry.kind, entry.path});
            break;
        }
        case ManifestRole::Program: files.push_back({entry.path.string(), GameOutputSource::Program, entry.kind, entry.path}); break;
        case ManifestRole::Media: files.push_back({entry.path.string(), GameOutputSource::Media, entry.kind, entry.path}); break;
        }
    }
    auto manifestPath = runtimeManifestPath(game);
    if (!manifestPath) return std::unexpected(manifestPath.error());
    files.push_back({manifestPath->string(), GameOutputSource::RuntimeManifest, ManifestKind::Game, game});

    // Sorted by the folded path, so equal, case-only and folder collisions are neighbours or
    // found by a prefix walk; ties keep a fixed order for a deterministic message.
    std::vector<std::size_t> order(files.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::vector<std::string> keys;
    keys.reserve(files.size());
    for (const GameOutputFile& file : files) keys.push_back(folded(file.path));
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        if (keys[a] != keys[b]) return keys[a] < keys[b];
        if (files[a].path != files[b].path) return files[a].path < files[b].path;
        return files[a].input < files[b].input; // Inputs are distinct: a fixed order for the message.
    });
    const auto collision = [&](const GameOutputFile& a, const GameOutputFile& b, std::string_view why) {
        return makeError(ErrorCode::InvalidData, concat(a.path, ": ", describeOutputInput(a), " and ", describeOutputInput(b),
                                                        why));
    };
    for (std::size_t n = 0; n + 1 < order.size(); ++n) {
        const GameOutputFile& a = files[order[n]];
        const std::string& key = keys[order[n]];
        const GameOutputFile& b = files[order[n + 1]];
        if (key == keys[order[n + 1]]) {
            if (a.path == b.path) return collision(a, b, " would both be published there");
            return collision(a, b, concat(" ('", b.path, "') differ only in letter case, which is one file on Windows and macOS"));
        }
        // "a" is a folder of a later path: every path below it sorts right after "a/".
        const std::string folder = concat(key, "/");
        for (std::size_t m = n + 1; m < order.size() && keys[order[m]].starts_with(key); ++m) {
            if (keys[order[m]].starts_with(folder)) {
                const GameOutputFile& below = files[order[m]];
                return collision(a, below, concat(" ('", below.path, "') would need it to be both a file and a folder"));
            }
        }
    }
    std::sort(files.begin(), files.end(), [](const GameOutputFile& a, const GameOutputFile& b) { return a.path < b.path; });
    return files;
}

} // namespace schuimm::adventure
