#include "ActorDemo.h"

#include "Core/Application/Application.h"
#include "Core/Common/StringBuilder.h"
#include "Core/Input/InputState.h"
#include "Core/Common/GeometryPredicates.h"
#include "Graphics/Interface/Color.h"
#include "Graphics/Interface/Sprite.h"
#include "Resource/Image/ImageLoader.h"
#include "RoomGraphics/RoomRenderer.h"
#include "Screenshot.h"

#include <algorithm>
#include <chrono>
#include <array>
#include <cmath>

namespace schuimm::actordemo {

using room::ActorInstance;
using room::Facing;

namespace {

constexpr const char* category = "ActorDemo";

void drawRectangle(Renderer2D& renderer, RectF rectangle, Color colour, int layer)
{
    Sprite sprite;
    sprite.destination = rectangle;
    sprite.tint = colour;
    sprite.layer = layer;
    renderer.drawSprite(sprite);
}

// A line as a thin rotated solid sprite.
void drawLine(Renderer2D& renderer, Vec2 a, Vec2 b, float thickness, Color colour, int layer)
{
    const auto l = static_cast<float>(distance(a, b));
    if (!(l > 0.0f)) return;
    Sprite sprite;
    sprite.destination = {a.x, a.y - thickness / 2, l, thickness};
    sprite.origin = {0, thickness / 2};
    sprite.rotation = std::atan2(b.y - a.y, b.x - a.x);
    sprite.tint = colour;
    sprite.layer = layer;
    renderer.drawSprite(sprite);
}

void drawCross(Renderer2D& renderer, Vec2 p, float size, Color colour, int layer)
{
    drawLine(renderer, {p.x - size, p.y - size}, {p.x + size, p.y + size}, 2, colour, layer);
    drawLine(renderer, {p.x - size, p.y + size}, {p.x + size, p.y - size}, 2, colour, layer);
}

std::string describeActor(const ActorInstance& actor)
{
    return concat("'", actor.id(), "' (", actor.resource().id, ", handle ", actor.handle().id, ")");
}

} // namespace

ActorDemoListener::ActorDemoListener(Options options, const AssetLocator& assets, std::optional<AssetLocator> compiled)
    : options_(std::move(options))
    , assets_(assets)
    , compiled_(std::move(compiled))
{
}

ActorDemoListener::~ActorDemoListener() = default;

Status ActorDemoListener::onInitialize(Application& app)
{
    if (app.scripts() == nullptr) return makeError(ErrorCode::InvalidArgument, "ActorDemo needs a ScriptHost");
    // The adventure natives first: the game program is linked against them when it loads.
    auto natives = adventure::AdventureNatives::bind(app.scripts()->natives());
    if (!natives) return std::unexpected(natives.error());
    natives_ = std::move(*natives);
    images_ = std::make_unique<ResourceCache<Image>>(assets_, loadImage);
    textures_ = std::make_unique<TextureCache>(app.graphics().renderer(), *images_);
    if (auto status = createSession(app); !status) return status;
    if (session_->saves() != nullptr) app.logger().info(category, concat("Saves: ", session_->saves()->directory()));
    if (!options_.loadSave.empty()) {
        // As after a relaunch: the game starts, then the save replaces it.
        if (auto status = session_->loadSave(options_.loadSave); !status) {
            return makeError(ErrorCode::InvalidData, concat("cannot load the save '", options_.loadSave, "': ", status.error().message));
        }
    } else if (options_.automatic) {
        // The graphical smoke run: the game's own tour, a coroutine of the game session.
        if (auto tour = session_->runtime().start("auto_tour"); !tour) return std::unexpected(tour.error());
    }
    app.logger().info(category, "Menus: Esc (pauses the game)   Left-click: act   Right-click/C: cycle walk, look, use, talk   Wheel/Z: zoom   "
                                "B: inventory   Q: verb coin   S: cancel and stop   F: use fan directly   "
                                "M: move plate hotspot   P: scripted walkthrough   Tab/R: next room / re-enter room   "
                                "I/Shift+I: thumbnail preview   F5/F9: quicksave/quickload");
    app.logger().info(category, "Kitchen and speech: A: automatic/manual speech   K: skip speech   T: text/voice   "
                                "N/E: music/effects volume   X: pause music");
    app.logger().info(category, "Debugging: G: overlay   1-9: select actor   arrows: facing   Space: pause animation   "
                                "V: visibility   =/-: scale   Shift+F5/Shift+F9: capture/restore a snapshot (in memory)");
    updateTitle(app);
    return {};
}

Status ActorDemoListener::createSession(Application& app)
{
    std::optional<std::string> saves;
    if (!options_.saveDirectory.empty()) saves = options_.saveDirectory;
    const auto started = std::chrono::steady_clock::now();
    auto session = adventure::GameSession::create({.host = app.scripts(),
                                                   .natives = &*natives_,
                                                   .assets = &assets_,
                                                   .compiledAssets = compiled_ ? &*compiled_ : nullptr,
                                                   .game = AssetPath::parse("ActorDemo.game.json").value(),
                                                   .images = images_.get(),
                                                   .textures = textures_.get(),
                                                   .audio = app.audio(),
                                                   .window = &app.window(),
                                                   .presentation = app.graphics().presentation(),
                                                   .saveDirectory = std::move(saves),
                                                   // A save or load stalls the frame; that time is not game time.
                                                   .discardElapsedTime = [&app](std::chrono::nanoseconds spent) { app.discardElapsedTime(spent); }});
    if (!session) return std::unexpected(session.error());
    const auto elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started);
    app.logger().info(category, concat("Game session started in ", static_cast<long long>(elapsed.count() * 1000.0) / 1000.0,
                                       " ms (keyframe clips: ", compiled_ ? concat("compiled, ", compiled_->root()) : std::string("JSON"), ")"));
    session_ = std::move(*session);
    return {};
}

bool ActorDemoListener::relaunchFromDisk(Application& app)
{
    if (auto written = session_->writeSave("auto_relaunch", "Relaunch test"); !written) {
        app.logger().warning(category, concat("Relaunch: not saved: ", written.error().message));
        return false;
    }
    // Everything of the running game goes (its scripts, rooms, sounds); the natives stay, as the
    // compiled program does in a new process.
    session_->releaseGraphics();
    session_.reset();
    snapshot_.reset();
    if (auto created = createSession(app); !created) {
        app.logger().error(category, concat("Relaunch: no new session: ", created.error().message));
        return false;
    }
    if (auto loaded = session_->loadSave("auto_relaunch"); !loaded) {
        app.logger().error(category, concat("Relaunch: not loaded: ", loaded.error().message));
        return false;
    }
    app.logger().info(category, "Relaunch: the game was saved, closed, started again and loaded");
    return true;
}

room::RoomInstance* ActorDemoListener::room() const
{
    return session_ ? session_->runtime().activeRoom() : nullptr;
}

ActorInstance* ActorDemoListener::selected()
{
    room::RoomInstance* active = room();
    if (active == nullptr || active->actors().empty()) return nullptr;
    // A new room (or the same one entered again) starts with its first actor selected.
    if (selectedRoom_ != session_->runtime().roomGeneration()) {
        selectedRoom_ = session_->runtime().roomGeneration();
        selected_ = 0;
    }
    return &active->actors()[selected_ % active->actors().size()];
}

void ActorDemoListener::perform(Application& app, Action action)
{
    ActorInstance* actor = selected();
    const auto report = [&](const Status& status, std::string_view what) {
        if (!status) {
            app.logger().warning(category, concat(what, ": ", status.error().message));
        } else if (actor != nullptr) {
            app.logger().info(category, concat(describeActor(*actor), ": ", what));
        }
    };
    if (actor == nullptr) return;
    switch (action) {
    case Action::TogglePause:
        if (actor->playbackStatus() == animation::PlaybackStatus::Paused) {
            actor->resumeAnimation();
            report({}, "resumed");
        } else {
            actor->pauseAnimation();
            report({}, "paused");
        }
        break;
    case Action::ToggleVisible:
        actor->setVisible(!actor->visible());
        report({}, actor->visible() ? "visible" : "invisible (still animating)");
        break;
    case Action::ScaleUp: {
        const Vec2 scale = actor->scale();
        report(actor->setScale({std::min(scale.x * 1.25f, 8.0f), std::min(scale.y * 1.25f, 8.0f)}), "scale up");
        break;
    }
    case Action::ScaleDown: {
        const Vec2 scale = actor->scale();
        report(actor->setScale({std::max(scale.x / 1.25f, 0.25f), std::max(scale.y / 1.25f, 0.25f)}), "scale down");
        break;
    }
    }
    updateTitle(app);
}

void ActorDemoListener::setFacing(Application& app, Facing facing)
{
    ActorInstance* actor = selected();
    if (actor == nullptr || actor->facing() == facing) return;
    const auto before = actor->player().clip();
    if (auto status = actor->setFacing(facing); !status) {
        app.logger().warning(category, status.error().message);
        return;
    }
    const bool restarted = !(before == actor->player().clip());
    app.logger().info(category, concat(describeActor(*actor), ": facing ", room::facingName(facing),
                                       restarted ? " (new clip)" : " (same clip, playback continues)",
                                       actor->flipX() ? ", mirrored" : ""));
    updateTitle(app);
}

void ActorDemoListener::captureSnapshot(Application& app)
{
    if (!session_) return;
    auto snapshot = session_->captureSnapshot();
    if (!snapshot) {
        app.logger().warning(category, concat("No snapshot: ", snapshot.error().message));
        return;
    }
    snapshot_ = std::move(*snapshot);
    app.logger().info(category, concat("Snapshot captured (", snapshot_->audio.sounds.size(), " sounds, ",
                                       snapshot_->script.coroutines.size(), " coroutines, playtime ",
                                       static_cast<double>(snapshot_->playtimeNanoseconds) / 1e9, " s)"));
}

bool ActorDemoListener::restoreSnapshot(Application& app)
{
    if (!session_ || !snapshot_) {
        app.logger().warning(category, "No snapshot to restore (F5 captures one)");
        return false;
    }
    if (auto status = session_->restoreSnapshot(*snapshot_); !status) {
        // Rejected: the game goes on unchanged; after a fatal failure the session has stopped.
        app.logger().warning(category, concat("Snapshot not restored: ", status.error().message));
        return false;
    }
    app.logger().info(category, "Snapshot restored");
    updateTitle(app);
    return true;
}

void ActorDemoListener::handleKeys(Application& app)
{
    // Engine debugging only: the game's own keys are handled by its scripts (key_pressed).
    const InputState& input = app.input();
    // Shift+F5 / Shift+F9 (F5 and F9 alone belong to the game: quicksave and quickload).
    const bool shift = input.isDown(Key::LeftShift) || input.isDown(Key::RightShift);
    if (shift && input.wasPressed(Key::F5)) captureSnapshot(app);
    if (shift && input.wasPressed(Key::F9)) (void)restoreSnapshot(app);
    if (input.wasPressed(Key::G)) {
        debug_ = !debug_;
        app.logger().info(category, debug_ ? "Debug overlay on" : "Debug overlay off");
    }
    if (input.wasPressed(Key::Space)) perform(app, Action::TogglePause);
    if (input.wasPressed(Key::V)) perform(app, Action::ToggleVisible);
    if (input.wasPressed(Key::Equals)) perform(app, Action::ScaleUp);
    if (input.wasPressed(Key::Minus)) perform(app, Action::ScaleDown);
    static constexpr std::array<Key, 9> digits = {Key::Digit1, Key::Digit2, Key::Digit3, Key::Digit4, Key::Digit5,
                                                  Key::Digit6, Key::Digit7, Key::Digit8, Key::Digit9};
    const room::RoomInstance* current = room();
    for (std::size_t i = 0; i < digits.size(); ++i) {
        if (input.wasPressed(digits[i]) && current != nullptr && i < current->actors().size()) {
            selected_ = i;
            updateTitle(app);
        }
    }
    // Arrows: held together they give the diagonals.
    const bool any = input.wasPressed(Key::Up) || input.wasPressed(Key::Down) || input.wasPressed(Key::Left) ||
                     input.wasPressed(Key::Right);
    if (!any) return;
    const int x = (input.isDown(Key::Right) ? 1 : 0) - (input.isDown(Key::Left) ? 1 : 0);
    const int y = (input.isDown(Key::Down) ? 1 : 0) - (input.isDown(Key::Up) ? 1 : 0);
    static constexpr Facing table[3][3] = {
        {Facing::NorthWest, Facing::North, Facing::NorthEast},
        {Facing::West, Facing::South, Facing::East},
        {Facing::SouthWest, Facing::South, Facing::SouthEast},
    };
    if (x == 0 && y == 0) return;
    setFacing(app, table[y + 1][x + 1]);
}

void ActorDemoListener::onWindowEvent(Application&, const WindowEvent& event)
{
    if (session_) session_->collectInput(event);
}

void ActorDemoListener::onUpdate(Application& app, double deltaSeconds)
{
    handleKeys(app);
    // The safe boundary: a restart or quit the scripts asked for, then movement and animation
    // advance and the adventure API publishes outcomes, which the ScriptHost update (after
    // onUpdate) resumes. Drawing only reads.
    if (session_ && options_.automatic) {
        // The smoke run captures and restores the game every two seconds wherever it is (walking,
        // speaking, crossfading music); a moment that is not a boundary is simply skipped.
        autoSnapshotTimer_ -= deltaSeconds;
        if (autoSnapshotTimer_ <= 0.0 && !session_->snapshotIneligibility()) {
            autoSnapshotTimer_ = 2.0;
            captureSnapshot(app);
            if (restoreSnapshot(app)) {
                ++autoRestores_;
            } else {
                exitCode_ = 1;
            }
        }
        autoRelaunchTimer_ -= deltaSeconds;
        if (autoRelaunchTimer_ <= 0.0 && !session_->snapshotIneligibility()) {
            autoRelaunchTimer_ = 5.0;
            if (relaunchFromDisk(app)) {
                ++autoRelaunches_;
            } else {
                exitCode_ = 1;
                app.requestQuit();
                return;
            }
        }
    }
    if (session_) {
        session_->update(deltaSeconds);
        if (session_->quitRequested()) app.requestQuit();
        if (session_->failure() && exitCode_ == 0) {
            exitCode_ = 1; // Logged by the session; the game has stopped.
            if (options_.automatic) app.requestQuit();
        }
        updateTitle(app);
    }
    if (captureRequested_) {
        if (std::optional<Image> frame = app.graphics().takeCapturedFrame()) {
            captureRequested_ = false;
            captured_ = true;
            if (demo::writePpm(options_.screenshotPath, *frame)) {
                app.logger().info(category, concat("Screenshot written to ", options_.screenshotPath));
            } else {
                app.logger().error(category, concat("Could not write ", options_.screenshotPath));
                exitCode_ = 1;
            }
        }
    }
    if (options_.frames != 0 && app.frameIndex() + 1 >= options_.frames) {
        if (!options_.screenshotPath.empty() && !captured_) {
            if (!captureRequested_) {
                app.graphics().requestFrameCapture();
                captureRequested_ = true;
            }
            return;
        }
        app.requestQuit();
    }
}

void ActorDemoListener::onRender(Application&, Renderer2D& renderer)
{
    // Thumbnails first: capture_thumbnail() sees the game without the cursor and the aids below.
    if (session_) session_->serviceCaptures(renderer);
    renderer.clear(Color::black());
    if (!session_) return;
    // The room through the camera, the debugging aids in room space, then the room fade,
    // interfaces, speech and cursor in screen space.
    if (auto status = session_->drawRoom(renderer); !status) exitCode_ = 1;
    if (room() != nullptr) {
        // A marker on the selected actor's ground point.
        if (ActorInstance* actor = selected()) {
            const Vec2 p = actor->position();
            drawRectangle(renderer, {p.x - 10, p.y - 1, 20, 3}, {1.0f, 0.9f, 0.2f, actor->visible() ? 0.9f : 0.4f}, 1);
        }
        if (debug_) drawDebug(renderer);
    }
    if (auto status = session_->drawOverlay(renderer); !status) exitCode_ = 1;
}

void ActorDemoListener::drawDebug(Renderer2D& renderer)
{
    constexpr int layer = 10;
    room::RoomInstance* current = room();
    if (current == nullptr) return; // Also tells GCC's -Wnull-dereference (Release) it is checked.
    room::RoomInstance& active = *current;
    if (const navigation::NavigationMap* map = active.navigation()) {
        // Visibility edges (faint), then the walkable polygons, then the graph's corner nodes.
        for (const auto& edge : map->edges()) {
            drawLine(renderer, map->nodes()[edge.from].point, map->nodes()[edge.to].point, 1, {0.3f, 0.6f, 1.0f, 0.25f},
                     layer);
        }
        for (const auto& polygon : map->polygons()) {
            for (std::size_t i = 0; i < polygon.size(); ++i) {
                drawLine(renderer, polygon[i], polygon[(i + 1) % polygon.size()], 2, {0.2f, 1.0f, 0.3f, 0.8f}, layer);
            }
        }
        for (const auto& node : map->nodes()) {
            drawRectangle(renderer, {node.point.x - 2, node.point.y - 2, 4, 4}, {1.0f, 1.0f, 0.2f, 0.9f}, layer);
        }
    }
    for (const ActorInstance& actor : active.actors()) {
        const Vec2 p = actor.position();
        drawRectangle(renderer, {p.x - 2, p.y - 2, 5, 5}, {1, 1, 1, 1}, layer + 1); // Ground point.
        const room::MovementState& movement = actor.movement();
        if (movement.status == room::MovementStatus::Idle) continue;
        if (actor.isWalking()) {
            Vec2 from = p;
            for (std::size_t i = movement.nextWaypoint; i < movement.path.size(); ++i) {
                drawLine(renderer, from, movement.path[i], 2, {1.0f, 0.5f, 0.1f, 0.9f}, layer + 1);
                from = movement.path[i];
            }
        }
        drawCross(renderer, movement.requested, 5, {1.0f, 0.2f, 0.2f, 0.9f}, layer + 1);
        drawRectangle(renderer, {movement.resolved.x - 3, movement.resolved.y - 3, 7, 7}, {0.2f, 1.0f, 0.4f, 0.9f},
                      layer + 1);
    }
}

void ActorDemoListener::updateTitle(Application& app)
{
    std::string title = "SCHUIMM ActorDemo";
    if (room::RoomInstance* active = room()) {
        title += concat(" - room '", active->resource().id, "'");
        if (const ActorInstance* actor = selected()) {
            title += concat(" - ", actor->id(), ": ", actor->animation(), ", ", room::facingName(actor->facing()),
                            ", x", actor->scale().x, actor->scale().x != actor->scale().y ? concat("/", actor->scale().y) : std::string(),
                            actor->visible() ? "" : ", invisible");
        }
        if (active->navigation() != nullptr) {
            title += concat(" - click to walk, G: debug");
        }
    }
    if (title != title_) {
        title_ = title;
        app.window().setTitle(title);
    }
}

void ActorDemoListener::onShutdown(Application& app)
{
    // The game ends (its scripts stop, then its session) before the textures and the graphics
    // device go.
    if (app.scripts() != nullptr && options_.automatic && app.scripts()->statistics().failed != 0) exitCode_ = 1;
    if (options_.automatic) {
        app.logger().info(category, concat("Snapshots restored during the tour: ", autoRestores_, ", relaunches from disk: ", autoRelaunches_));
        if (autoRestores_ == 0 || autoRelaunches_ == 0) exitCode_ = 1;
    }
    if (session_) session_->releaseGraphics();
    session_.reset();
    textures_.reset();
    images_.reset();
}

} // namespace schuimm::actordemo
