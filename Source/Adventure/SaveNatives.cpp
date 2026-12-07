// The save natives (SaveFiles.md, "Saving and loading during play"). save_game() and load_game()
// accept one request of each kind into the adventure context; GameSession carries them out at the
// next safe boundary between script updates and completes their tokens. The others read or
// delete saves at once. Every one of them sets or clears its coroutine's get_save_error().

#include "Adventure/AdventureContext.h"
#include "Adventure/GameResource.h"
#include "Adventure/SaveContainer.h"
#include "Adventure/SaveRepository.h"
#include "Core/Common/StringBuilder.h"
#include "Core/Text/Utf8.h"

#include <algorithm>
#include <cstdio>
#include <ctime>

namespace schuimm::adventure {

namespace {

using script::NativeContext;
using script::NativeResult;
using script::Value;
using Arguments = std::span<const Value>;

constexpr std::string_view category = "Saves";

std::optional<std::string> invalidId(std::string_view id)
{
    if (isValidSaveId(id)) return std::nullopt;
    return concat("'", id, "' is not a save id: use 1 to ", maxSaveIdLength,
                  " lowercase letters, digits, '_' and '-' (not con, prn, aux, nul, com1-com9 or lpt1-lpt9)");
}

// What get_save_error() says about a failure (the details go to the log).
std::string failureText(std::string_view action, std::string_view id, const Error& error)
{
    std::string text;
    switch (error.code) {
    case ErrorCode::NotFound: text = concat("There is no save '", id, "'."); break;
    case ErrorCode::InvalidData: text = concat("The save '", id, "' is damaged."); break;
    case ErrorCode::Incompatible: text = concat("The save '", id, "' was made by another version of the game."); break;
    case ErrorCode::PermissionDenied: text = concat("Could not ", action, " '", id, "': permission denied."); break;
    default: text = concat("Could not ", action, " '", id, "': ", error.message, "."); break;
    }
    if (text.size() > maxSaveErrorBytes) text = concat("Could not ", action, " '", id, "'.");
    return text;
}

// Seconds since the Unix epoch, rounded down.
std::int64_t unixSeconds(std::int64_t nanoseconds) noexcept
{
    constexpr std::int64_t perSecond = 1'000'000'000;
    std::int64_t seconds = nanoseconds / perSecond;
    if (nanoseconds % perSecond < 0) --seconds;
    return seconds;
}

// "YYYY-MM-DD HH:MM" in the player's time zone; empty when the time cannot be shown.
std::string localDate(std::int64_t nanoseconds)
{
    const auto seconds = static_cast<std::time_t>(unixSeconds(nanoseconds));
    std::tm local{};
#if defined(_WIN32)
    if (localtime_s(&local, &seconds) != 0) return {};
#else
    if (localtime_r(&seconds, &local) == nullptr) return {};
#endif
    char text[32];
    const int length = std::snprintf(text, sizeof text, "%04d-%02d-%02d %02d:%02d", local.tm_year + 1900, local.tm_mon + 1,
                                     local.tm_mday, local.tm_hour, local.tm_min);
    if (length <= 0 || static_cast<std::size_t>(length) >= sizeof text) return {};
    return std::string(text, static_cast<std::size_t>(length));
}

} // namespace

std::string_view AdventureContext::saveError(script::CoroutineHandle coroutine) const noexcept
{
    const auto found = std::ranges::find(saveErrors_, coroutine, &SaveError::coroutine);
    return found != saveErrors_.end() ? std::string_view(found->message) : std::string_view();
}

void AdventureContext::setSaveError(script::CoroutineHandle coroutine, std::string message)
{
    // Errors of coroutines that have ended go (also this one's, if it has ended).
    const auto running = [this](script::CoroutineHandle handle) {
        if (scheduler_ == nullptr) return false;
        const auto state = scheduler_->state(handle);
        return state && !script::isTerminal(*state);
    };
    std::erase_if(saveErrors_, [&](const SaveError& error) { return !running(error.coroutine); });
    const auto found = std::ranges::find(saveErrors_, coroutine, &SaveError::coroutine);
    if (message.empty()) {
        if (found != saveErrors_.end()) saveErrors_.erase(found);
    } else if (found != saveErrors_.end()) {
        found->message = std::move(message);
    } else if (running(coroutine)) {
        saveErrors_.push_back({coroutine, std::move(message)});
    }
}

void AdventureContext::addSaveNatives(std::unordered_map<std::string, script::NativeImplementation>& natives)
{
    // The repository of an operation, or (having set the caller's error) none.
    const auto repository = [this](const NativeContext& context, std::string_view action, std::string_view id) -> SaveRepository* {
        if (saves_ != nullptr) return saves_;
        const Error error = savesUnavailable_.value_or(Error{ErrorCode::Unsupported, "there is no save directory"});
        if (logger_ != nullptr) logger_->warning(category, concat(action, " '", id, "' failed: ", error.message));
        setSaveError(context.coroutine, concat("Could not ", action, " '", id, "': saving is not available."));
        return nullptr;
    };
    // Records a failure for the caller and logs its details.
    const auto failed = [this](const NativeContext& context, std::string_view action, std::string_view id, const Error& error) {
        if (logger_ != nullptr) logger_->warning(category, concat(action, " '", id, "' failed: ", error.message));
        setSaveError(context.coroutine, failureText(action, id, error));
    };
    const auto succeeded = [this](const NativeContext& context) { setSaveError(context.coroutine, {}); };
    // The metadata natives: read the save's metadata (never its snapshot), or the neutral value.
    const auto withMetadata = [=](std::string_view action, Value neutral, auto read) {
        return [=](NativeContext& context, Arguments a) -> NativeResult {
            const std::string_view id = a[0].asString();
            if (auto problem = invalidId(id)) return NativeResult::error(*problem);
            SaveRepository* saves = repository(context, action, id);
            if (saves == nullptr) return NativeResult::returnValue(neutral);
            auto metadata = saves->readMetadata(id);
            if (!metadata) {
                failed(context, action, id, metadata.error());
                return NativeResult::returnValue(neutral);
            }
            succeeded(context);
            return NativeResult::returnValue(read(*metadata));
        };
    };

    // save_game(id[, name][, thumbnail]): true once the save is on disk.
    natives["save_game"] = [=, this](NativeContext& context, Arguments a) -> NativeResult {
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
                // Kept as it is, never resized: an image a save could not hold is the caller's error.
                const Extent2D size = image->shared()->size();
                if (size.width > maxThumbnailSize || size.height > maxThumbnailSize) {
                    return NativeResult::error(concat("the thumbnail is ", size.width, " x ", size.height, " pixels: at most ",
                                                      maxThumbnailSize, " x ", maxThumbnailSize));
                }
                thumbnail = image->shared();
            }
        }
        if (name.size() > maxSaveNameBytes || !utf8::isValid(name)) {
            return NativeResult::error(concat("the save name is ", name.size(), " bytes long: at most ", maxSaveNameBytes, " are kept"));
        }
        // Without a save directory (a runtime outside a GameSession, or none could be made) the
        // request fails at once instead of waiting for a session that will never carry it out.
        if (repository(context, "save", id) == nullptr) return NativeResult::returnValue(Value::fromBool(false));
        if (saveRequest_) {
            if (logger_ != nullptr) logger_->warning(category, concat("save '", id, "' refused: '", saveRequest_->id, "' is being saved"));
            setSaveError(context.coroutine, "Another save is already in progress.");
            return NativeResult::returnValue(Value::fromBool(false));
        }
        auto token = script::CompletionToken::create();
        saveRequest_ = SaveRequest{std::string(id), std::move(name), std::move(thumbnail), token, context.coroutine};
        // The session's: cancelling the caller does not withdraw the save.
        return NativeResult::await(std::move(token), false);
    };
    // load_game(id): replaces the session; the caller only continues (with false) when it fails.
    natives["load_game"] = [=, this](NativeContext& context, Arguments a) -> NativeResult {
        const std::string_view id = a[0].asString();
        if (auto problem = invalidId(id)) return NativeResult::error(*problem);
        if (repository(context, "load", id) == nullptr) return NativeResult::returnValue(Value::fromBool(false));
        if (loadRequest_) {
            if (logger_ != nullptr) logger_->warning(category, concat("load '", id, "' refused: '", loadRequest_->id, "' is being loaded"));
            setSaveError(context.coroutine, "Another load is already in progress.");
            return NativeResult::returnValue(Value::fromBool(false));
        }
        auto token = script::CompletionToken::create();
        loadRequest_ = LoadRequest{std::string(id), token, context.coroutine};
        return NativeResult::await(std::move(token), false);
    };

    // delete_save(id): true when deleted; false (with an error) when there was none or it failed.
    natives["delete_save"] = [=, this](NativeContext& context, Arguments a) -> NativeResult {
        const std::string_view id = a[0].asString();
        if (auto problem = invalidId(id)) return NativeResult::error(*problem);
        SaveRepository* saves = repository(context, "delete", id);
        if (saves == nullptr) return NativeResult::returnValue(Value::fromBool(false));
        auto removed = saves->remove(id);
        if (!removed) {
            failed(context, "delete", id, removed.error());
            return NativeResult::returnValue(Value::fromBool(false));
        }
        if (!*removed) {
            setSaveError(context.coroutine, concat("There is no save '", id, "'."));
            return NativeResult::returnValue(Value::fromBool(false));
        }
        succeeded(context);
        return NativeResult::returnValue(Value::fromBool(true));
    };
    // has_save(id): whether a save with readable metadata exists (not whether it loads). A missing
    // save is an answer, not a failure.
    natives["has_save"] = [=](NativeContext& context, Arguments a) -> NativeResult {
        const std::string_view id = a[0].asString();
        if (auto problem = invalidId(id)) return NativeResult::error(*problem);
        SaveRepository* saves = repository(context, "find", id);
        if (saves == nullptr) return NativeResult::returnValue(Value::fromBool(false));
        auto metadata = saves->readMetadata(id);
        if (!metadata && metadata.error().code != ErrorCode::NotFound) {
            failed(context, "read", id, metadata.error());
            return NativeResult::returnValue(Value::fromBool(false));
        }
        succeeded(context);
        return NativeResult::returnValue(Value::fromBool(metadata.has_value()));
    };
    // get_saves(): the ids of the readable saves, newest first, in a new array.
    natives["get_saves"] = [=, this](NativeContext& context, Arguments) -> NativeResult {
        const Value none = Value::fromArray(script::ScriptType::String);
        if (saves_ == nullptr) {
            const Error error = savesUnavailable_.value_or(Error{ErrorCode::Unsupported, "there is no save directory"});
            if (logger_ != nullptr) logger_->warning(category, concat("listing the saves failed: ", error.message));
            setSaveError(context.coroutine, "Could not list the saves: saving is not available.");
            return NativeResult::returnValue(none);
        }
        auto catalogue = saves_->list();
        if (!catalogue) {
            if (logger_ != nullptr) logger_->warning(category, concat("listing the saves failed: ", catalogue.error().message));
            setSaveError(context.coroutine, concat("Could not list the saves: ", catalogue.error().message, "."));
            return NativeResult::returnValue(none);
        }
        if (logger_ != nullptr) {
            for (const Error& skipped : catalogue->skipped) logger_->info(category, concat("not listed: ", skipped.message));
        }
        std::vector<Value> ids;
        ids.reserve(catalogue->saves.size());
        for (const SaveMetadata& save : catalogue->saves) ids.push_back(Value::fromString(save.id));
        succeeded(context);
        return NativeResult::returnValue(Value::fromArray(script::ScriptType::String, std::move(ids)));
    };
    natives["get_save_name"] = withMetadata("read", Value::fromString(""), [](const SaveMetadata& m) { return Value::fromString(m.name); });
    natives["get_save_date"] = withMetadata("read", Value::fromString(""),
                                            [](const SaveMetadata& m) { return Value::fromString(localDate(m.timestampNanoseconds)); });
    natives["get_save_timestamp"] = withMetadata("read", Value::fromInt(0),
                                                 [](const SaveMetadata& m) { return Value::fromInt(unixSeconds(m.timestampNanoseconds)); });
    natives["get_save_playtime"] = withMetadata("read", Value::fromFloat(0.0), [](const SaveMetadata& m) {
        return Value::fromFloat(static_cast<double>(m.playtimeNanoseconds) / 1e9);
    });

    // The save's thumbnail, or (with the caller's error set) none.
    const auto thumbnailOf = [=, this](const NativeContext& context, std::string_view id) -> std::shared_ptr<const Image> {
        SaveRepository* saves = repository(context, "read", id);
        if (saves == nullptr) return nullptr;
        auto image = saves->readThumbnail(id);
        if (!image) {
            failed(context, "read", id, image.error());
            return nullptr;
        }
        if (!*image) {
            setSaveError(context.coroutine, concat("The save '", id, "' has no thumbnail."));
            return nullptr;
        }
        succeeded(context);
        return std::make_shared<const Image>(std::move(**image));
    };
    natives["get_save_thumbnail"] = [=](NativeContext& context, Arguments a) -> NativeResult {
        const std::string_view id = a[0].asString();
        if (auto problem = invalidId(id)) return NativeResult::error(*problem);
        auto image = thumbnailOf(context, id);
        return NativeResult::returnValue(image ? Value::fromImage(std::move(image)) : Value::nullImage());
    };
    // set_save_thumbnail(target, id): set_image() with the save's thumbnail; on failure the
    // object keeps what it shows.
    natives["set_save_thumbnail"] = [=, this](NativeContext& context, Arguments a) -> NativeResult {
        auto entity = resolve(a[0]);
        if (!entity) return NativeResult::error(entity.error().message);
        if (entity->object == nullptr) return NativeResult::error("only room and interface objects show images");
        const std::string_view id = a[1].asString();
        if (auto problem = invalidId(id)) return NativeResult::error(*problem);
        auto image = thumbnailOf(context, id);
        if (!image) return NativeResult::returnValue(Value::fromBool(false));
        const Vec2 size{static_cast<float>(image->width()), static_cast<float>(image->height())};
        entity->object->setImage(std::move(image), size);
        return NativeResult::returnValue(Value::fromBool(true));
    };
    natives["get_save_error"] = [this](NativeContext& context, Arguments) -> NativeResult {
        return NativeResult::returnValue(Value::fromString(std::string(saveError(context.coroutine))));
    };
}

void AdventureContext::completeSave(bool succeeded, std::optional<Error> failure)
{
    if (!saveRequest_) return;
    SaveRequest request = std::move(*saveRequest_);
    saveRequest_.reset();
    setSaveError(request.requester, failure ? failureText("save", request.id, *failure) : std::string());
    request.token->recordCompleted(Value::fromBool(succeeded));
    recorded_.push_back(std::move(request.token));
}

void AdventureContext::completeLoad(std::optional<Error> failure)
{
    if (!loadRequest_) return;
    LoadRequest request = std::move(*loadRequest_);
    loadRequest_.reset();
    setSaveError(request.requester, failure ? failureText("load", request.id, *failure) : std::string());
    request.token->recordCompleted(Value::fromBool(false));
    recorded_.push_back(std::move(request.token));
}

Extent2D AdventureContext::thumbnailBounds() const noexcept
{
    return cursorGame_ != nullptr ? cursorGame_->thumbnail : defaultThumbnailSize;
}

} // namespace schuimm::adventure
