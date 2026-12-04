// capture_thumbnail() (Adventure.md, "Thumbnails"): requests queue in the adventure context, the
// host renders the game once for all of them (GameSession::serviceCaptures) and the images reach
// their waiters at the next publish().

#include "Adventure/AdventureContext.h"
#include "Adventure/GameResource.h"
#include "Core/Common/StringBuilder.h"
#include "Core/Image/ImageOperations.h"

#include <algorithm>
#include <memory>

namespace schuimm::adventure {

namespace {

using script::NativeContext;
using script::NativeResult;
using script::Value;
using Arguments = std::span<const Value>;

// More would mean a script requests captures in a loop without waiting for them.
constexpr std::size_t maxPendingCaptures = 16;

script::ScriptError captureError(std::string_view message)
{
    script::ScriptError error;
    error.kind = script::ScriptErrorKind::Native;
    error.message = concat("capture_thumbnail(): ", message);
    return error;
}

} // namespace

void AdventureContext::addCaptureNatives(std::unordered_map<std::string, script::NativeImplementation>& natives)
{
    natives["capture_thumbnail"] = [this](NativeContext&, Arguments arguments) -> NativeResult {
        Extent2D bounds = cursorGame_ != nullptr ? cursorGame_->thumbnail : defaultThumbnailSize;
        if (arguments.size() == 2) {
            const std::int64_t width = arguments[0].asInt();
            const std::int64_t height = arguments[1].asInt();
            if (width < 1 || width > maxThumbnailSize || height < 1 || height > maxThumbnailSize) {
                return NativeResult::error(concat("the size ", width, " x ", height, " is not valid: each side must be 1 to ",
                                                  maxThumbnailSize, " pixels"));
            }
            bounds = {static_cast<int>(width), static_cast<int>(height)};
        }
        if (captures_.size() >= maxPendingCaptures) {
            return NativeResult::error(concat("more than ", maxPendingCaptures,
                                              " captures are waiting for the next frame: wait for each capture"));
        }
        auto token = script::CompletionToken::create();
        // A cancelled caller no longer wants its image.
        token->setAbandonHandler([this, identity = token.get()] {
            std::erase_if(captures_, [identity](const CaptureRequest& request) { return request.token.get() == identity; });
        });
        captures_.push_back({token, bounds});
        return NativeResult::await(std::move(token), true);
    };
}

void AdventureContext::completeCaptures(const Result<Image>& frame)
{
    std::vector<CaptureRequest> captures = std::move(captures_);
    captures_.clear();
    for (CaptureRequest& request : captures) {
        if (!frame) {
            request.token->recordFailed(captureError(frame.error().message));
        } else {
            const Extent2D size = thumbnailSize(frame->size(), request.size);
            auto image = resizeImageArea(*frame, size);
            if (image) {
                request.token->recordCompleted(Value::fromImage(std::make_shared<const Image>(std::move(*image))));
            } else {
                request.token->recordFailed(captureError(image.error().message));
            }
        }
        recorded_.push_back(std::move(request.token));
    }
}

} // namespace schuimm::adventure
