#pragma once

// The compiled asset cache of the game build (Milestone 5): schuimmc --game ... --compiled-assets
// DIR converts the game's spritesheets (*.sprites.json -> *.spritesb), animation resources
// (*.anim.json -> *.animb), rigs (*.rig.json -> *.rigb, all three Animation/AnimationRecords.h),
// keyframe clips (*.clip.json -> *.clipb, Animation/KeyframeClipBinary.h), rooms (*.room.json ->
// *.roomb), interfaces (*.interface.json -> *.interfaceb, both Room/SceneRecords.h), actors
// (*.actor.json -> *.actorb, Room/ActorRecords.h), items (*.item.json -> *.itemb) and the game
// definition (*.game.json -> *.gameb, both GameRecords.h) and keeps one output per logical
// resource, reused while everything the conversion read stays the same. A successful build then
// publishes the game (prepare(), then commit()): the compiled resources, the program, the media
// and the runtime manifest (*.manifestb, RuntimeManifest.h), as one complete directory the
// runtime reads, laid out by planGameOutput (GameOutput.h).
// The build reaches each resource the way the game does: rooms, interfaces, the actors placed in
// rooms, and every animation resource a scene, an item or a cursor names. Tools only
// (schuimm_game_build): the runtime reads the published output with compiledGameResourceSources
// and never links this.
//
//   DIR/Objects/<path>.clipb (.spritesb, ...)       one compiled file per logical resource
//   DIR/Records/<path>.json.record                  what each object was made from (below)
//   DIR/Output/                                     the published game: the objects the game
//                                                   uses, <game>.manifestb, the program and the
//                                                   media, nothing else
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
// Objects and records of resources the game no longer uses stay in DIR/Objects and DIR/Records
// (a later build may use them again); the published output never holds them. A failed build
// (a conversion, a script, a check) does not publish: DIR/Output stays the last successful game.
// The cache's folders are its own: a link (or a Windows junction) found at DIR/Output,
// DIR/Output.next or DIR/Output.old is never followed; cleaning up removes the link itself, and
// publishing refuses a DIR/Output that is a link.

#include "Core/Common/Error.h"
#include "Resource/AssetLocator.h"
#include "Resource/AssetPath.h"
#include "Adventure/GameManifest.h"
#include "Adventure/GameResourceSources.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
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
    // Publishing (prepare() and commit()): whether DIR/Output was replaced (false: it was already
    // up to date, or the prepared output was not committed), how many files it holds now, the
    // files that are new or changed against the previous output and the files of the previous
    // output that are gone (orphans), both sorted by path. `leftover`: after a successful swap,
    // DIR/Output.old could not be removed (the next open() removes it).
    bool published = false;
    bool leftover = false;
    // The game archive (publishArchive()): whether it was written (false: up to date, or not
    // requested or committed) and its size.
    bool archivePublished = false;
    std::uint64_t archiveBytes = 0, archiveFingerprint = 0;
    std::size_t outputFiles = 0;
    std::vector<std::string> changedFiles;
    std::vector<std::string> removedFiles;
};

class CompiledAssetCache {
public:
    // `directory` must be absolute; it and its Objects and Records folders are created. A publish
    // that was interrupted is finished or undone first: if DIR/Output is missing but
    // DIR/Output.old is a directory (not a link), it is moved back; leftover DIR/Output.next and
    // DIR/Output.old are removed (a link as the link, never what it points to).
    [[nodiscard]] static Result<CompiledAssetCache> open(std::string_view directory);

    // Every compiled kind of `sources` through the cache. The cache must outlive the sources.
    [[nodiscard]] GameResourceSources sources(const AssetLocator& sources);

    std::function<void(const AssetPath&, std::uint64_t)> onSource;
    std::function<void(const AssetPath&, bool)> onResource;
    // A nested loader may add context when propagating the error.
    const std::optional<Error>& conversionFailure() const { return failure_; }
    [[nodiscard]] const CompiledAssetReport& report() const noexcept { return report_; }
    [[nodiscard]] const std::string& directory() const noexcept { return directory_; }
    // DIR/Output: the published game, the compiled asset root for the runtime.
    [[nodiscard]] const std::string& outputDirectory() const noexcept { return output_; }
    // Prepares the game `manifest` describes as the next DIR/Output, holding exactly the files
    // of planGameOutput (GameOutput.h): the compiled file of every resource entry (converted or
    // reused in this build, from DIR/Objects), the program (`program`, the build's own
    // bytecode), every media file (images, fonts, audio, read from `sources`) at their logical
    // paths, and the runtime manifest of `game`. Nothing else: files of the previous output that
    // are not listed (orphans) are gone. The plan is checked first (two files at one path, or
    // paths differing in case only, are InvalidData), and a media file that changed since the
    // manifest hashed it is InvalidData (build again). Fills the report. When DIR/Output already
    // holds exactly these bytes there is nothing to commit; otherwise the complete new output is
    // written to DIR/Output.next. DIR/Output is not touched.
    [[nodiscard]] Status prepare(const AssetLocator& sources, const AssetPath& game, const GameManifest& manifest,
                                 std::span<const std::byte> program);
    // Also publish the game as one archive file (`file`, absolute; Resource/GameArchive.h): the
    // same files as DIR/Output, in one file. prepare() encodes it and compares it with the file
    // there; commit() writes it (atomically: the previous file stays whole until replaced) after
    // swapping DIR/Output in, when its bytes differ or it is missing.
    [[nodiscard]] Status publishArchive(std::string_view file);
    [[nodiscard]] const std::string& archiveFile() const noexcept { return archive_; }
    // Whether prepare() wrote a DIR/Output.next that commit() would swap in.
    [[nodiscard]] bool pending() const noexcept { return pending_; }
    // Swaps the prepared output in by renaming (DIR/Output -> DIR/Output.old, DIR/Output.next ->
    // DIR/Output, then DIR/Output.old is removed), so DIR/Output is always a complete game, the
    // previous one or the new one; a failed rename puts the previous one back. Nothing to do
    // when nothing is pending. Failing to remove DIR/Output.old after the swap is not an error
    // (report().leftover; open() removes it).
    [[nodiscard]] Status commit();
    // Drops a prepared output (removes DIR/Output.next); DIR/Output stays as it was.
    void abandon() noexcept;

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
    [[nodiscard]] Status commitOutput();

    std::string directory_;
    std::string objects_;
    std::string records_;
    std::string output_;
    CompiledAssetReport report_;
    std::optional<Error> failure_;
    bool pending_ = false;
    std::string archive_;
    std::optional<std::vector<std::byte>> pendingArchive_;
    std::set<AssetPath> counted_;
    std::map<AssetPath, AssetPath> outputs_; // Compiled path -> its source, this build.
};

} // namespace schuimm::adventure
