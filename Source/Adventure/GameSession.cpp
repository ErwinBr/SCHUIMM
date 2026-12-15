#include "Adventure/GameSession.h"

#include "Core/Common/StringBuilder.h"
#include "Core/Image/ImageOperations.h"
#include "Core/Text/Utf8.h"
#include "Platform/FileSystem/Path.h"
#include "Resource/Image/ImageEncoder.h"
#include "RoomGraphics/RoomRenderer.h"
#include "RoomGraphics/RoomTextures.h"
#include "Adventure/GameResourceSources.h"
#include "Adventure/RuntimeManifest.h"

#include <chrono>

namespace schuimm::adventure {

namespace {
constexpr const char* category = "GameSession";

GameResourceSources resourceSources(const GameSessionEnvironment& environment)
{
    if (environment.compiledAssets == nullptr) return {};
    return compiledGameResourceSources(*environment.compiledAssets);
}
} // namespace

GameSession::GameSession(GameSessionEnvironment environment)
    : environment_(std::move(environment))
{
}

GameSession::~GameSession()
{
    // Scripts stop before the session's natives' context goes; textures before the room.
    if (runtime_) environment_.host->stopAll();
    roomTextures_.reset();
    runtime_.reset();
}

Result<std::unique_ptr<GameSession>> GameSession::create(GameSessionEnvironment environment)
{
    if (environment.host == nullptr || environment.natives == nullptr ||
        (environment.assets == nullptr && environment.compiledAssets == nullptr) || !environment.game) {
        return makeError(ErrorCode::InvalidArgument, "a game session needs a script host, natives, assets and a game");
    }
    // A compiled game reads the manifest the build wrote; the loose game hashes its files now.
    auto manifest = environment.compiledAssets != nullptr
                        ? readRuntimeManifest(*environment.compiledAssets, *environment.game)
                        : buildGameManifest(*environment.assets, *environment.game, resourceSources(environment));
    if (!manifest) return std::unexpected(manifest.error());
    if (environment.saveDirectory && !path::isAbsolute(*environment.saveDirectory)) {
        return makeError(ErrorCode::InvalidArgument, concat("the save directory '", *environment.saveDirectory, "' is not an absolute path"));
    }
    std::unique_ptr<GameSession> session(new GameSession(std::move(environment)));
    session->compatibility_ = currentCompatibility(manifest->fingerprints, session->environment_.host->natives());
    session->manifest_ = std::move(*manifest);
    if (!session->environment_.saveHooks.now) session->environment_.saveHooks.now = steadyNow;
    if (session->environment_.saveDirectory) {
        session->saves_.emplace(*session->environment_.saveDirectory, session->environment_.saveHooks);
    } else if (auto directory = SaveRepository::defaultDirectory(session->compatibility_.gameId)) {
        session->saves_.emplace(std::move(*directory), session->environment_.saveHooks);
    } else {
        session->savesUnavailable_ = directory.error();
        session->environment_.host->logger().warning(category, concat("saving is not available: ", directory.error().message));
    }
    if (session->saves_) {
        // The immediate save natives' disk work is not game time either.
        GameSession* self = session.get();
        session->saves_->setTimeObserver([self](std::chrono::nanoseconds spent) {
            if (self->saveOperations_ == 0 && spent > std::chrono::nanoseconds{0}) self->discardElapsedTime(spent);
        });
    }
    if (auto status = session->startRuntime(); !status) return std::unexpected(status.error());
    if (auto started = session->runtime_->startGame(); !started) return std::unexpected(started.error());
    return session;
}

Status GameSession::startRuntime()
{
    const GameSessionEnvironment& e = environment_;
    if (!e.presentation.virtualResolution.isEmpty()) camera_.setViewport(e.presentation.virtualResolution);
    // A compiled game's output is a complete asset root: the program and the media are there too.
    const AssetLocator& root = e.compiledAssets != nullptr ? *e.compiledAssets : *e.assets;
    auto created = AdventureRuntime::create(*e.host, *e.natives, root, *e.game, &camera_, e.images, e.audio,
                                            resourceSources(e), &manifest_);
    if (!created) return std::unexpected(created.error());
    runtime_ = std::move(*created);
    runtime_->context().setSaves(saves_ ? &*saves_ : nullptr, savesUnavailable_);
    texturedRoom_ = 0;
    if (e.window != nullptr && e.textures != nullptr) {
        if (auto status = runtime_->attachCursorDisplay(*e.window, *e.textures, e.presentation); !status) return status;
    }
    if (input_) {
        runtime_->configureInput(input_->window, input_->framebuffer, input_->presentation, input_->focused, input_->minimized);
    }
    return {};
}

Status GameSession::restart()
{
    std::optional<AdventureRuntime::Preferences> kept;
    if (runtime_) kept = runtime_->preferences();
    // Every coroutine ends first (none resumes into the old game), then the old game goes: its
    // rooms, interfaces, sounds and music. The window, renderer, device and caches stay.
    environment_.host->stopAll();
    roomTextures_.reset();
    runtime_.reset();
    quit_ = false;
    failure_.reset();
    saveThumbnail_.reset();
    ++restarts_;
    if (auto status = startRuntime(); !status) {
        failure_ = describe(status.error());
        environment_.host->logger().error(category, concat("restarting failed: ", *failure_));
        return status;
    }
    if (kept) runtime_->restorePreferences(*kept);
    environment_.host->logger().info(category, "Restarted the game");
    if (auto started = runtime_->startGame(); !started) {
        failure_ = describe(started.error());
        environment_.host->logger().error(category, concat("restarting failed: ", *failure_));
        return std::unexpected(started.error());
    }
    return {};
}

std::optional<std::string> GameSession::snapshotIneligibility() const
{
    if (!runtime_) return std::string("no game is running");
    if (quit_) return std::string("the game is quitting");
    if (failure_) return std::string("the game has stopped");
    return runtime_->snapshotIneligibility();
}

Result<SessionSnapshot> GameSession::captureSnapshot()
{
    if (auto reason = snapshotIneligibility()) {
        return std::unexpected(script::snapshot::toError(
            {script::snapshot::DiagnosticKind::Ineligible, "session", {}, {}, std::move(*reason)}));
    }
    auto snapshot = runtime_->captureSnapshot();
    if (!snapshot) return std::unexpected(snapshot.error());
    snapshot->compatibility = compatibility_;
    return snapshot;
}

Status GameSession::validateSnapshot(const SessionSnapshot& snapshot)
{
    if (!runtime_) return makeError(ErrorCode::InvalidState, "no game is running");
    if (auto status = checkCompatibility(compatibility_, snapshot.compatibility); !status) return status;
    return runtime_->validateSnapshot(snapshot);
}

Status GameSession::restoreSnapshot(const SessionSnapshot& snapshot)
{
    if (environment_.host->isUpdating()) {
        return makeError(ErrorCode::InvalidState, "a snapshot cannot be restored while the scripts run");
    }
    if (auto status = validateSnapshot(snapshot); !status) return status;
    const AdventureRuntime::Preferences kept = runtime_->preferences();
    // The old game goes as for a restart: every coroutine ends first, then the game.
    environment_.host->stopAll();
    roomTextures_.reset();
    runtime_.reset();
    quit_ = false;
    failure_.reset();
    const auto fatal = [this](const Error& error) {
        failure_ = describe(script::snapshot::toError(
            {script::snapshot::DiagnosticKind::Fatal, "session", {}, {}, describe(error)}));
        environment_.host->logger().error(category, concat("restoring a snapshot failed: ", *failure_));
        return std::unexpected(Error{ErrorCode::InvalidState, *failure_});
    };
    if (auto status = startRuntime(); !status) return fatal(status.error());
    runtime_->restorePreferences(kept);
    if (auto status = runtime_->applySnapshot(snapshot); !status) {
        // Nothing of the half-built game may run.
        environment_.host->stopAll();
        return fatal(status.error());
    }
    environment_.host->logger().info(category, "Restored a snapshot");
    return {};
}

void GameSession::collectInput(const WindowEvent& event)
{
    if (runtime_) runtime_->collectInput(event);
}

void GameSession::configureInput(Extent2D window, Extent2D framebuffer, PresentationSettings presentation, bool focused,
                                 bool minimized)
{
    input_ = InputConfiguration{window, framebuffer, presentation, focused, minimized};
    if (runtime_) runtime_->configureInput(window, framebuffer, presentation, focused, minimized);
}

void GameSession::checkFailure()
{
    if (failure_ || !runtime_ || !runtime_->failure()) return;
    failure_ = runtime_->failure();
    environment_.host->logger().error(category, concat("the game stopped: ", *failure_));
}

void GameSession::update(double deltaSeconds)
{
    if (!runtime_ || quit_) return;
    // A thumbnail drawn since the last update shows exactly this boundary.
    std::optional<Image> framed;
    if (saveThumbnail_ && saveThumbnailAt_ == updates_) framed = std::move(saveThumbnail_);
    saveThumbnail_.reset();
    ++updates_;
    // Precedence: quit, restart, load, save. A restart or a load that works ends the old game
    // with every request still waiting in it.
    switch (runtime_->sessionRequest()) {
    case AdventureContext::SessionRequest::Quit:
        quit_ = true;
        environment_.host->logger().info(category, "The game asked to quit");
        return;
    case AdventureContext::SessionRequest::Restart: (void)restart(); break;
    case AdventureContext::SessionRequest::None:
        // A loaded game goes on in this update, as if it had been restored between frames (a
        // new game has no requests).
        if (processLoad()) break;
        if (runtime_->context().saveRequest() && !runtime_->snapshotIneligibility(true)) processSave(std::move(framed));
        break;
    }
    checkFailure();
    if (failure_) return;
    runtime_->update(deltaSeconds);
    checkFailure();
}

namespace {

// A missing save directory, as the scripts hear it (whatever made it unavailable).
Error unavailable(const Error& reason) { return {ErrorCode::Unsupported, concat("saving is not available (", reason.message, ")")}; }

} // namespace

void GameSession::discardElapsedTime(std::chrono::nanoseconds elapsed)
{
    if (environment_.discardElapsedTime) environment_.discardElapsedTime(elapsed);
}

GameSession::SaveOperation::SaveOperation(GameSession& session) : session_(session)
{
    if (session_.saveOperations_++ == 0) start_ = session_.environment_.saveHooks.now();
}

GameSession::SaveOperation::~SaveOperation()
{
    if (--session_.saveOperations_ != 0) return;
    session_.discardElapsedTime(session_.environment_.saveHooks.now() - start_);
}

bool GameSession::processLoad()
{
    AdventureContext& context = runtime_->context();
    if (!context.loadRequest()) return false;
    const std::string id = context.loadRequest()->id;
    Logger& logger = environment_.host->logger();
    // Everything that can be checked is, before the running game is touched; only a failure
    // after the old game has gone is fatal (restoreSnapshot).
    const Status loaded = loadSave(id);
    if (loaded) return true;
    if (failure_ || !runtime_) return true; // Failed after the old game had gone: the session has stopped.
    logger.warning(category, concat("loading '", id, "' failed: ", loaded.error().message));
    runtime_->context().completeLoad(loaded.error());
    return false;
}

Status GameSession::loadSave(std::string_view id)
{
    if (environment_.host->isUpdating()) return makeError(ErrorCode::InvalidState, "a save cannot be loaded while the scripts run");
    Status loaded = savesUnavailable_ ? Status(std::unexpected(unavailable(*savesUnavailable_))) : Status{};
    if (loaded) {
        const SaveOperation operation(*this);
        // A save of another game build is refused from its metadata, before its snapshot is read.
        auto snapshot = saves_->readSnapshot(id, compatibility_);
        loaded = snapshot ? restoreSnapshot(*snapshot) : Status(std::unexpected(snapshot.error()));
    }
    if (!loaded) return loaded;
    saveThumbnail_.reset();
    environment_.host->logger().info(category, concat("Loaded the save '", id, "'"));
    return {};
}

Status GameSession::writeSave(std::string_view id, std::string_view name)
{
    if (environment_.host->isUpdating()) return makeError(ErrorCode::InvalidState, "the game cannot be saved while the scripts run");
    if (!isValidSaveId(id)) return makeError(ErrorCode::InvalidArgument, concat("'", id, "' is not a save id"));
    if (name.size() > maxSaveNameBytes || !utf8::isValid(name)) {
        return makeError(ErrorCode::InvalidArgument, concat("the save name must be at most ", maxSaveNameBytes, " bytes of UTF-8"));
    }
    if (savesUnavailable_) return std::unexpected(unavailable(*savesUnavailable_));
    const SaveOperation operation(*this);
    auto snapshot = captureSnapshot();
    if (!snapshot) return std::unexpected(snapshot.error());
    return writeSnapshot(id, name, {}, *snapshot);
}

Status GameSession::writeSnapshot(std::string_view id, std::string_view name, std::span<const std::byte> thumbnailPng,
                                  const SessionSnapshot& snapshot)
{
    SaveMetadata metadata;
    metadata.id = std::string(id);
    metadata.name = std::string(name);
    metadata.timestampNanoseconds =
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    metadata.playtimeNanoseconds = snapshot.playtimeNanoseconds;
    metadata.compatibility = compatibility_;
    auto written = saves_->write(metadata, thumbnailPng, snapshot);
    if (!written) return std::unexpected(written.error());
    Logger& logger = environment_.host->logger();
    if (written->durabilityWarning) {
        logger.warning(category, concat("saved '", id, "', but it may not survive a power loss: ", written->durabilityWarning->message));
    }
    logger.info(category, concat("Saved '", id, "'"));
    return {};
}

void GameSession::processSave(std::optional<Image> framed)
{
    AdventureContext& context = runtime_->context();
    const AdventureContext::SaveRequest& request = *context.saveRequest();
    const std::string id = request.id;
    Logger& logger = environment_.host->logger();
    const SaveOperation operation(*this);
    const auto fail = [&](const Error& error) {
        logger.warning(category, concat("saving '", id, "' failed: ", error.message));
        context.completeSave(false, error);
    };
    if (savesUnavailable_) return fail(unavailable(*savesUnavailable_));

    // The thumbnail is optional: without one (or when it cannot be encoded, or its PNG is larger
    // than a save may hold) the save goes on.
    std::vector<std::byte> thumbnail;
    const Image* image = request.thumbnail ? request.thumbnail.get() : (framed ? &*framed : nullptr);
    if (image != nullptr) {
        if (auto png = encodePng(*image); png && png->size() > maxSaveThumbnailBytes) {
            logger.warning(category, concat("saving '", id, "' without a thumbnail: its PNG is ", png->size(), " bytes, more than ",
                                            maxSaveThumbnailBytes));
        } else if (png) {
            thumbnail = std::move(*png);
        } else {
            logger.warning(category, concat("saving '", id, "' without a thumbnail: ", png.error().message));
        }
    } else {
        logger.info(category, concat("saving '", id, "' without a thumbnail: no frame was drawn at the moment of saving"));
    }

    auto snapshot = runtime_->captureSaveSnapshot();
    if (!snapshot) return fail(snapshot.error());
    snapshot->compatibility = compatibility_;
    if (auto written = writeSnapshot(id, request.name, thumbnail, *snapshot); !written) return fail(written.error());
    context.completeSave(true, std::nullopt);
}

Status GameSession::prepareRoomTextures()
{
    room::RoomInstance* room = runtime_->activeRoom();
    if (room == nullptr || environment_.textures == nullptr) {
        roomTextures_.reset();
        return {};
    }
    if (roomTextures_ && texturedRoom_ == runtime_->roomGeneration()) return {};
    roomTextures_.reset();
    const auto& path = runtime_->activeRoomPath();
    if (!path) return {};
    auto loaded = runtime_->library().load(*path);
    if (!loaded) return std::unexpected(loaded.error());
    auto textures = room::RoomTextures::prepare(*environment_.textures, *loaded, TextureSettings{TextureFilter::Nearest});
    if (!textures) return std::unexpected(textures.error());
    roomTextures_ = std::make_unique<room::RoomTextures>(std::move(*textures));
    texturedRoom_ = runtime_->roomGeneration();
    // The textures exist: the decoded images are not needed any more.
    if (environment_.images != nullptr) environment_.images->unloadAll();
    return {};
}

Status GameSession::drawRoom(Renderer2D& renderer)
{
    if (!runtime_ || environment_.textures == nullptr) return {};
    if (auto status = prepareRoomTextures(); !status) return status;
    room::RoomInstance* room = runtime_->activeRoom();
    if (room == nullptr || !roomTextures_) return {};
    renderer.setView(camera_.viewTransform());
    return room::drawRoom(renderer, room->drawList(room::sceneView(camera_)), *roomTextures_, 0, runtime_->fontLookup(renderer),
                          &runtime_->dynamicTextures(renderer));
}

Status GameSession::drawGameOverlay(Renderer2D& renderer)
{
    if (!runtime_ || environment_.textures == nullptr) return {};
    renderer.resetView();
    runtime_->drawRoomFade(renderer);
    if (auto status = runtime_->drawInterfaces(renderer, *environment_.textures); !status) return status;
    runtime_->drawSpeech(renderer);
    return {};
}

Status GameSession::drawOverlay(Renderer2D& renderer)
{
    if (auto status = drawGameOverlay(renderer); !status) return status;
    if (runtime_ && environment_.textures != nullptr) runtime_->drawCursor(renderer);
    return {};
}

Status GameSession::draw(Renderer2D& renderer)
{
    serviceCaptures(renderer);
    if (auto status = drawRoom(renderer); !status) return status;
    return drawOverlay(renderer);
}

void GameSession::serviceCaptures(Renderer2D& renderer)
{
    if (!runtime_) return;
    AdventureContext& context = runtime_->context();
    if (context.pendingCaptures() != 0) context.completeCaptures(renderCapture(renderer));
    // A waiting save without a thumbnail of its own gets this frame, when it can be saved at
    // this boundary: nothing changes between here and the next update.
    const auto& save = context.saveRequest();
    if (!save || save->thumbnail || runtime_->snapshotIneligibility(true)) return;
    auto frame = renderCapture(renderer);
    if (!frame) {
        environment_.host->logger().warning(category, concat("no thumbnail for the save '", save->id, "': ", frame.error().message));
        return;
    }
    auto fitted = resizeImageArea(*frame, thumbnailSize(frame->size(), context.thumbnailBounds()));
    if (!fitted) {
        environment_.host->logger().warning(category, concat("no thumbnail for the save '", save->id, "': ", fitted.error().message));
        return;
    }
    saveThumbnail_ = std::move(*fitted);
    saveThumbnailAt_ = updates_;
}

Result<Image> GameSession::renderCapture(Renderer2D& renderer)
{
    if (environment_.textures == nullptr) return makeError(ErrorCode::InvalidState, "the game is not drawn (it has no textures)");
    // The game as the frame shows it, in virtual pixels: no letterbox, no cursor and nothing a
    // host draws on top (debugging aids).
    const Extent2D screen = renderer.virtualResolution();
    if (!captureTarget_ || captureRenderer_ != &renderer || captureTarget_->size() != screen) {
        captureTarget_.reset();
        auto created = renderer.createRenderTarget({screen, {TextureFilter::Nearest}});
        if (!created) return std::unexpected(created.error());
        captureTarget_ = std::move(*created);
        captureRenderer_ = &renderer;
    }
    renderer.beginRenderTarget(*captureTarget_);
    renderer.clear(Color{0.0f, 0.0f, 0.0f, 1.0f});
    Status status = drawRoom(renderer);
    if (status) status = drawGameOverlay(renderer);
    renderer.endRenderTarget();
    if (!status) return std::unexpected(status.error());
    return renderer.readPixels(*captureTarget_);
}

void GameSession::releaseGraphics() noexcept
{
    roomTextures_.reset();
    captureTarget_.reset();
    captureRenderer_ = nullptr;
    if (runtime_) {
        runtime_->releaseRenderTargets();
        runtime_->fonts().releaseDrawingFonts();
    }
}

} // namespace schuimm::adventure
