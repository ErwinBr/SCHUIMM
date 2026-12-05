#include "Adventure/GameSession.h"

#include "Core/Common/StringBuilder.h"
#include "RoomGraphics/RoomRenderer.h"
#include "RoomGraphics/RoomTextures.h"

namespace schuimm::adventure {

namespace {
constexpr const char* category = "GameSession";
}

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
    if (environment.host == nullptr || environment.natives == nullptr || environment.assets == nullptr ||
        !environment.game) {
        return makeError(ErrorCode::InvalidArgument, "a game session needs a script host, natives, assets and a game");
    }
    auto manifest = buildGameManifest(*environment.assets, *environment.game);
    if (!manifest) return std::unexpected(manifest.error());
    std::unique_ptr<GameSession> session(new GameSession(std::move(environment)));
    session->compatibility_ = currentCompatibility(manifest->fingerprints, session->environment_.host->natives());
    session->manifest_ = std::move(*manifest);
    if (auto status = session->startRuntime(); !status) return std::unexpected(status.error());
    if (auto started = session->runtime_->startGame(); !started) return std::unexpected(started.error());
    return session;
}

Status GameSession::startRuntime()
{
    const GameSessionEnvironment& e = environment_;
    if (!e.presentation.virtualResolution.isEmpty()) camera_.setViewport(e.presentation.virtualResolution);
    auto created = AdventureRuntime::create(*e.host, *e.natives, *e.assets, *e.game, &camera_, e.images, e.audio);
    if (!created) return std::unexpected(created.error());
    runtime_ = std::move(*created);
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
    switch (runtime_->sessionRequest()) {
    case AdventureContext::SessionRequest::Quit:
        quit_ = true;
        environment_.host->logger().info(category, "The game asked to quit");
        return;
    case AdventureContext::SessionRequest::Restart: (void)restart(); break;
    case AdventureContext::SessionRequest::None: break;
    }
    checkFailure();
    if (failure_) return;
    runtime_->update(deltaSeconds);
    checkFailure();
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
    return room::drawRoom(renderer, room->drawList(), *roomTextures_, 0, runtime_->fontLookup(renderer),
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
    if (!runtime_ || runtime_->context().pendingCaptures() == 0) return;
    runtime_->context().completeCaptures(renderCapture(renderer));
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
