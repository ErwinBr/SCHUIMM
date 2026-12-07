// save_game() and load_game() (SaveFiles.md, "Saving and loading during play"): the natives accept
// one request of each kind into the adventure context; GameSession carries them out at the next
// safe boundary between script updates and completes their tokens.

#include "Adventure/AdventureContext.h"
#include "Adventure/GameResource.h"
#include "Adventure/SaveContainer.h"
#include "Core/Common/StringBuilder.h"
#include "Core/Text/Utf8.h"

namespace schuimm::adventure {

namespace {

using script::NativeContext;
using script::NativeResult;
using script::Value;
using Arguments = std::span<const Value>;

std::optional<std::string> invalidId(std::string_view id)
{
    if (isValidSaveId(id)) return std::nullopt;
    return concat("'", id, "' is not a save id: use 1 to ", maxSaveIdLength,
                  " lowercase letters, digits, '_' and '-' (not con, prn, aux, nul, com1-com9 or lpt1-lpt9)");
}

} // namespace

void AdventureContext::addSaveNatives(std::unordered_map<std::string, script::NativeImplementation>& natives)
{
    // save_game(id[, name][, thumbnail]): true once the save is on disk.
    natives["save_game"] = [this](NativeContext& context, Arguments a) -> NativeResult {
        const std::string_view id = a[0].asString();
        if (auto problem = invalidId(id)) return NativeResult::error(*problem);
        std::string name(id);
        std::shared_ptr<const Image> thumbnail;
        for (std::size_t i = 1; i < a.size(); ++i) {
            if (a[i].type() == script::ScriptType::String) {
                name = std::string(a[i].asString());
            } else {
                const script::ImageObject* image = a[i].asImage();
                if (image == nullptr) return NativeResult::error("the thumbnail is None");
                thumbnail = image->shared();
            }
        }
        if (name.size() > maxSaveNameBytes || !utf8::isValid(name)) {
            return NativeResult::error(concat("the save name is ", name.size(), " bytes long: at most ", maxSaveNameBytes, " are kept"));
        }
        if (saveRequest_) {
            lastPersistenceError_ = Error{ErrorCode::InvalidState, concat("the game is already being saved ('", saveRequest_->id, "')")};
            return NativeResult::returnValue(Value::fromBool(false));
        }
        auto token = script::CompletionToken::create();
        saveRequest_ = SaveRequest{std::string(id), std::move(name), std::move(thumbnail), token, context.coroutine};
        // The session's: cancelling the caller does not withdraw the save.
        return NativeResult::await(std::move(token), false);
    };
    // load_game(id): replaces the session; the caller only continues (with false) when it fails.
    natives["load_game"] = [this](NativeContext& context, Arguments a) -> NativeResult {
        const std::string_view id = a[0].asString();
        if (auto problem = invalidId(id)) return NativeResult::error(*problem);
        if (loadRequest_) {
            lastPersistenceError_ = Error{ErrorCode::InvalidState, concat("a save is already being loaded ('", loadRequest_->id, "')")};
            return NativeResult::returnValue(Value::fromBool(false));
        }
        auto token = script::CompletionToken::create();
        loadRequest_ = LoadRequest{std::string(id), token, context.coroutine};
        return NativeResult::await(std::move(token), false);
    };
}

void AdventureContext::completeSave(bool succeeded, std::optional<Error> failure)
{
    if (!saveRequest_) return;
    script::CompletionRef token = std::move(saveRequest_->token);
    saveRequest_.reset();
    if (failure) lastPersistenceError_ = std::move(failure);
    token->recordCompleted(Value::fromBool(succeeded));
    recorded_.push_back(std::move(token));
}

void AdventureContext::completeLoad(std::optional<Error> failure)
{
    if (!loadRequest_) return;
    script::CompletionRef token = std::move(loadRequest_->token);
    loadRequest_.reset();
    if (failure) lastPersistenceError_ = std::move(failure);
    token->recordCompleted(Value::fromBool(false));
    recorded_.push_back(std::move(token));
}

Extent2D AdventureContext::thumbnailBounds() const noexcept
{
    return cursorGame_ != nullptr ? cursorGame_->thumbnail : defaultThumbnailSize;
}

} // namespace schuimm::adventure
