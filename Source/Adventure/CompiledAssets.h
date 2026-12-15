#pragma once

// The compiled asset cache of the game build (Milestone 5): schuimmc --game ... --compiled-assets
// DIR converts the game's spritesheets (*.sprites.json -> *.spritesb), animation resources
// (*.anim.json -> *.animb), rigs (*.rig.json -> *.rigb, all three Animation/AnimationRecords.h),
// keyframe clips (*.clip.json -> *.clipb, Animation/KeyframeClipBinary.h), rooms (*.room.json ->
// *.roomb), interfaces (*.interface.json -> *.interfaceb, both Room/SceneRecords.h), actors
// (*.actor.json -> *.actorb, Room/ActorRecords.h), items (*.item.json -> *.itemb) and the game
// definition (*.game.json -> *.gameb, both GameRecords.h) and keeps one output per logical
// resource, reused while everything the conversion read stays the same. A successful build also
// stages the program and the media the game references into the output and then writes the
// runtime manifest (*.manifestb, RuntimeManifest.h) next to the compiled game, so the output is
// a complete asset root for the compiled game.
// The build reaches each resource the way the game does: rooms, interfaces, the actors placed in
// rooms, and every animation resource a scene, an item or a cursor names. Tools only (schuimm_game_build): the runtime reads the outputs
// with room::compiledResourceSources and never links this.
//
//   DIR/Output/<path>.clipb (.spritesb, ...)       the compiled asset root the runtime reads
//   DIR/Output/<game>.manifestb                     the runtime manifest
//   DIR/Output/<program>.schb, images, fonts, audio  staged as they are (stage())
//   DIR/Records/<path>.json.record                  what each output was made from (below)
//
// A record holds the reuse key, the SHA-256 of the output and the dependencies the conversion
// read. The key is the SHA-256 of the kind, its resource compiler version (clipCompilerVersion,
// ...), its binary format version, the options that affect it (none yet: -O changes only the
// bytecode), the logical path and the SHA-256 of the source bytes. A spritesheet depends on its
// page images by their header sizes. A rig, animation resource or clip stores resolved sprites, so
// it depends on each spritesheet it names, by the SHA-256 of the resolved sheet (its pages with
// their image sizes, and every sprite's page, image, rectangle and pivot: what a resolved sprite
// comes from), and on each image it names directly, by its header size: reformatting a sheet
// converts only the sheet (to the same bytes), moving a rectangle invalidates every rig, animation
// resource and clip using that sheet. A room or interface record depends on its source only: it
// stores paths and names, which the runtime resolves after decoding. What the build checks against
// other resources runs on every build, on reused outputs too: rig binding for clips (Pose.h), the
// files a room names (verifyRoomAssets), placements, fonts and scripts.
//
// Loading through sources(): when the record's key, every dependency and the output's digest
// match, the output is decoded (reused; the JSON decoder is not run). Otherwise the JSON loader
// decodes the source, with its errors naming the logical path and the JSON field
// ("Actors/Hero/walk.clip.json: tracks[0].keyframes[1].frame: ..."); a failure returns that error
// and leaves the previous output and record untouched. A success writes the output, then the
// record, each atomically: an interrupted build is a mismatch, never a wrong reuse. Equal inputs
// give byte-identical outputs, whether converted in a clean or an incremental build. Two sources
// with the same compiled path (Rooms/A.json and Rooms/A.room.json) are an error.
//
// Outputs of resources the game no longer uses stay in the directory (publishing a complete
// output directory is a later stage of Phase 2).

#include "Core/Common/Error.h"
#include "Resource/AssetLocator.h"
#include "Resource/AssetPath.h"
#include "Adventure/GameManifest.h"
#include "Adventure/GameResourceSources.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace schuimm::adventure {

// Bump one when its conversion's result changes for the same inputs: every cached output of that
// kind is then converted again.
inline constexpr std::uint32_t spriteSheetCompilerVersion = 1;
inline constexpr std::uint32_t animationCompilerVersion = 1;
inline constexpr std::uint32_t rigCompilerVersion = 1;
inline constexpr std::uint32_t clipCompilerVersion = 1;
inline constexpr std::uint32_t roomCompilerVersion = 1;
inline constexpr std::uint32_t interfaceCompilerVersion = 1;
inline constexpr std::uint32_t actorCompilerVersion = 1;
inline constexpr std::uint32_t itemCompilerVersion = 1;
inline constexpr std::uint32_t gameCompilerVersion = 1;

struct CompiledAssetReport {
    std::size_t converted = 0; // Each resource once per build, however often it is loaded.
    std::size_t reused = 0;
    std::vector<AssetPath> convertedAssets; // In conversion order.
    // The program and media staged into the output (stage()): copied, or already there with the
    // same bytes.
    std::size_t copied = 0;
    std::size_t unchanged = 0;
    std::vector<AssetPath> copiedFiles; // Sorted by path.
};

class CompiledAssetCache {
public:
    // `directory` must be absolute; it and its Output and Records folders are created.
    [[nodiscard]] static Result<CompiledAssetCache> open(std::string_view directory);

    // Every compiled kind of `sources` through the cache. The cache must outlive the sources.
    [[nodiscard]] GameResourceSources sources(const AssetLocator& sources);

    [[nodiscard]] const CompiledAssetReport& report() const noexcept { return report_; }
    [[nodiscard]] const std::string& directory() const noexcept { return directory_; }
    // DIR/Output: the compiled asset root for the runtime.
    [[nodiscard]] const std::string& outputDirectory() const noexcept { return output_; }
    // Copies the program and every media file of `manifest` (images, fonts, audio) into
    // DIR/Output at their logical paths, so the output is a complete asset root: `program` is
    // the program's bytes (the build's own bytecode), the media are read from `sources`. A file
    // already there with the manifest's digest is left as it is; others are written atomically.
    // A media file that changed since the manifest hashed it is InvalidData (build again).
    [[nodiscard]] Status stage(const AssetLocator& sources, const GameManifest& manifest, std::span<const std::byte> program);
    // Writes the runtime manifest of `game` (RuntimeManifest.h) to DIR/Output, atomically.
    [[nodiscard]] Status writeRuntimeManifest(const AssetPath& game, const GameManifest& manifest);

    // Implementation details, public for the source functions.
    struct Kind;
    struct Record;

private:
    explicit CompiledAssetCache(std::string directory);

    // The shared path of every kind: reuse or convert `source`, write the output and the record.
    template <class T, class Decode, class Convert, class Encode, class Dependencies, class Current, class Validate>
    Result<T> compile(const Kind& kind, const AssetLocator& sources, const AssetPath& source, const Result<AssetPath>& output,
                      Decode decode, Convert convert, Encode encode, Dependencies dependencies, Current current,
                      Validate validate);
    void count(const AssetPath& source, bool converted);

    std::string directory_;
    std::string output_;
    std::string records_;
    CompiledAssetReport report_;
    std::set<AssetPath> counted_;
    std::map<AssetPath, AssetPath> outputs_; // Compiled path -> its source, this build.
};

} // namespace schuimm::adventure
