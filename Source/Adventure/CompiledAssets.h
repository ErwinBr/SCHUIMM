#pragma once

// The compiled asset cache of the game build (Milestone 5, Phase 1): schuimmc --game ...
// --compiled-assets DIR converts the game's keyframe clips (*.clip.json) into compiled clips
// (*.clipb, Animation/KeyframeClipBinary.h) and keeps one output per logical clip, reused while
// everything the conversion read stays the same. Tools only (schuimm_game_build): the runtime
// reads the outputs with room::compiledClipSource and never links this.
//
//   DIR/Output/<path>.clipb             the compiled asset root the runtime reads (binaries only)
//   DIR/Records/<path>.clip.json.record what each output was made from (below)
//
// A record holds the reuse key, the SHA-256 of the output and the dependencies the conversion
// read. The key is the SHA-256 of the resource compiler version (clipCompilerVersion), the
// compiled clip format version, the options that affect clips (none yet: -O changes only the
// bytecode), the logical path and the SHA-256 of the source bytes. The dependencies are each
// spritesheet the clip names, by the SHA-256 of the resolved sheet (its pages with their image
// sizes, and every sprite's page, image, rectangle and pivot: what a baked sprite comes from),
// and each image it names directly, by its header size. Reformatting a sheet changes nothing;
// moving a rectangle invalidates every clip using that sheet. Rigs are not dependencies: binding
// (Pose.h) runs on every build, on reused clips too.
//
// Loading a clip through clipSource(): when the record's key, every dependency and the output's
// digest match, the output is decoded (reused; the JSON decoder is not run). Otherwise the
// *.clip.json is decoded with the JSON loader, whose errors name the logical path and the JSON
// field ("Actors/Hero/walk.clip.json: tracks[0].keyframes[1].frame: ..."); a failure returns that
// error and leaves the previous output and record untouched. A success writes the output, then
// the record, each atomically: an interrupted build is a mismatch, never a wrong reuse. Equal
// inputs give byte-identical outputs, whether converted in a clean or an incremental build.
//
// Outputs of clips the game no longer uses stay in the directory (publishing a complete output
// directory is Phase 2).

#include "Core/Common/Error.h"
#include "Resource/AssetLocator.h"
#include "Resource/AssetPath.h"
#include "Room/ActorLibrary.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace schuimm::adventure {

// Bump when the conversion's result changes for the same inputs: every cached clip is then
// converted again.
inline constexpr std::uint32_t clipCompilerVersion = 1;

struct CompiledAssetReport {
    std::size_t converted = 0;
    std::size_t reused = 0;
    std::vector<AssetPath> convertedClips; // In conversion order.
};

class CompiledAssetCache {
public:
    // `directory` must be absolute; it and its Output and Records folders are created.
    [[nodiscard]] static Result<CompiledAssetCache> open(std::string_view directory);

    // Keyframe clips of `sources` through the cache. The cache must outlive the source.
    [[nodiscard]] room::KeyframeClipSource clipSource(const AssetLocator& sources);

    [[nodiscard]] const CompiledAssetReport& report() const noexcept { return report_; }
    [[nodiscard]] const std::string& directory() const noexcept { return directory_; }
    // DIR/Output: the compiled asset root for the runtime.
    [[nodiscard]] const std::string& outputDirectory() const noexcept { return output_; }

private:
    explicit CompiledAssetCache(std::string directory);
    [[nodiscard]] Result<animation::KeyframeClip> load(const AssetLocator& sources, const AssetPath& clip,
                                                       room::ActorLibrary& library);

    std::string directory_;
    std::string output_;
    std::string records_;
    CompiledAssetReport report_;
};

} // namespace schuimm::adventure
