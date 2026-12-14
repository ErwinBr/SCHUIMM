#include "Room/CompiledClips.h"

#include "Animation/KeyframeClipBinary.h"
#include "Core/Common/StringBuilder.h"

#include <utility>

namespace schuimm::room {

KeyframeClipSource compiledClipSource(AssetLocator compiled)
{
    return [compiled = std::move(compiled)](const AssetPath& clip, ActorLibrary&) -> Result<animation::KeyframeClip> {
        auto file = animation::compiledClipPath(clip);
        if (!file) return std::unexpected(file.error());
        if (!compiled.exists(*file)) {
            return makeError(ErrorCode::NotFound,
                             concat(clip.view(), ": compiled clip '", file->view(), "' is missing from the compiled assets '",
                                    compiled.root(), "'; rebuild them with schuimmc --game ... --compiled-assets, or run "
                                    "with the *.clip.json files instead"));
        }
        auto bytes = compiled.readBytes(*file, animation::maxCompiledClipBytes);
        if (!bytes) return makeError(bytes.error().code, concat(clip.view(), ": ", bytes.error().message));
        auto decoded = animation::decodeKeyframeClipBinary(*bytes, clip.view());
        if (!decoded) {
            const bool damaged = decoded.error().code == ErrorCode::InvalidData;
            return makeError(decoded.error().code,
                             concat(decoded.error().message, " (file '", compiled.resolve(*file), "')",
                                    damaged ? "; rebuild the compiled assets with schuimmc --game ... --compiled-assets" : ""));
        }
        return decoded;
    };
}

} // namespace schuimm::room
