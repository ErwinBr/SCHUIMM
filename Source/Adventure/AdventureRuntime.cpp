#include "Adventure/AdventureRuntime.h"

#include "Adventure/AdventureInterface.h"
#include "Core/Common/Assert.h"
#include "Core/Common/StringBuilder.h"
#include "Room/RoomResourceLoader.h"
#include "Room/RoomScript.h"
#include "RoomGraphics/RoomRenderer.h"
#include "Script/Runtime/EntityHandles.h"

#include <algorithm>
#include <cmath>

namespace schuimm::adventure {

Result<AdventureNatives> AdventureNatives::bind(script::NativeRegistry& registry)
{
    auto state = std::make_shared<State>();
    std::unordered_map<std::string, script::NativeImplementation> natives = state->context.implementations();
    // Each native keeps the state (and so the context) alive, and acts only during a session.
    for (auto& [name, implementation] : natives) {
        implementation = [state, inner = std::move(implementation)](script::NativeContext& context,
                                                                    std::span<const script::Value> arguments) {
            if (!state->session) return script::NativeResult::error("no adventure game session is running");
            return inner(context, arguments);
        };
    }
    if (auto status = registry.bind(adventureInterface(), std::move(natives)); !status) {
        return std::unexpected(status.error());
    }
    // Authored identifiers resolve to null references outside a session.
    // Like the natives, the resolvers keep the state (and so the context) alive.
    if (auto status = state->context.bindExternals(registry, [state] { return state->session; }); !status) {
        return std::unexpected(status.error());
    }
    return AdventureNatives(std::move(state));
}

AdventureRuntime::AdventureRuntime(script::ScriptHost& host, AdventureNatives& natives, const AssetLocator& locator,
                                   GameResource game, std::shared_ptr<const script::Program> program,
                                   InputFunctions inputFunctions, room::ResourceSources sources)
    : host_(host)
    , natives_(natives)
    , game_(std::move(game))
    , program_(program)
    , globals_(script::GlobalState::create(program))
    , library_(locator, std::move(program), std::move(sources))
    , owner_(host.createOwner())
    , inventory_(host, owner_)
    , inputFunctions_(std::move(inputFunctions))
{
}

Result<std::unique_ptr<AdventureRuntime>> AdventureRuntime::create(script::ScriptHost& host, AdventureNatives& natives,
                                                                   const AssetLocator& locator, const AssetPath& game,
                                                                   Camera2D* camera, ResourceCache<Image>* images,
                                                                   AudioDevice* audio, GameResourceSources sources,
                                                                   const GameManifest* manifest)
{
    if (natives.inSession()) {
        return makeError(ErrorCode::InvalidState, "another adventure game session is running");
    }
    auto resource = loadGameResource(locator, game, images, sources, sources.game);
    if (!resource) return std::unexpected(resource.error());
    auto bytes = locator.readBytes(resource->program);
    if (!bytes) {
        return makeError(bytes.error().code, concat(game.view(), ": program: ", bytes.error().message));
    }
    if (manifest != nullptr && programFingerprint(*bytes) != manifest->fingerprints.program) {
        return makeError(ErrorCode::InvalidData,
                         concat(game.view(), ": the program '", resource->program.view(),
                                "' is not the one the game's manifest was made from; rebuild the game"));
    }
    if (manifest != nullptr) {
        bool same = manifest->rooms.size() == resource->rooms.size();
        for (std::size_t i = 0; same && i < resource->rooms.size(); ++i) same = manifest->rooms[i].path == resource->rooms[i];
        if (!same) {
            return makeError(ErrorCode::InvalidData,
                             concat(game.view(), ": the rooms of the game's manifest are not the game's rooms; rebuild the game"));
        }
    }
    auto program = host.load(*bytes, resource->program.string());
    if (!program) {
        return makeError(program.error().code, concat(game.view(), ": program '", resource->program.view(),
                                                      "' cannot be loaded: ", program.error().message));
    }
    InputFunctions inputFunctions;
    const auto& module = (*program)->module();
    for (std::size_t i = 0; i < inputFunctions.size(); ++i) {
        const auto& signature = inputHandlers()[i];
        inputFunctions[i] = (*program)->findFunction(signature.name);
        if (inputFunctions[i] && !matchesInputHandler(module, module.functions[*inputFunctions[i]], signature)) {
            return makeError(ErrorCode::InvalidData, inputHandlerSignatureError(signature));
        }
    }
    auto fonts = GameFonts::load(locator, resource->fonts, &host.logger());
    if (!fonts) return makeError(fonts.error().code, concat(game.view(), ": ", fonts.error().message));
    auto items = loadGameItems(locator, resource->items, sources, sources.items);
    if (!items) return makeError(items.error().code, concat(game.view(), ": ", items.error().message));
    std::unique_ptr<AdventureRuntime> runtime(
        new AdventureRuntime(host, natives, locator, std::move(*resource), std::move(*program), std::move(inputFunctions),
                             sources));
    runtime->fonts_ = std::move(*fonts);
    runtime->audio_ = std::make_unique<GameAudio>(locator, runtime->game_.audio, audio, &host.logger());
    runtime->music_ = std::make_unique<MusicPlayer>(*runtime->audio_);
    runtime->audio_->setFreezePredicate(
        [&context = natives.context()](const script::PauseContext& pause) { return context.frozen(pause); });
    const auto knownFont = [&fontsOwner = *runtime->fonts_](std::string_view font) { return fontsOwner.contains(font); };
    if (auto status = runtime->inventory_.initialize(*items, runtime->globals_, runtime->library_); !status) {
        return std::unexpected(status.error());
    }
    // Every authored interface is loaded as a resource and checked now; only the persistent ones
    // become scenes (in declaration order). The others wait for load_interface().
    auto loaded = runtime->library_.loadInterfaces(runtime->game_.interfaces);
    if (!loaded) return std::unexpected(loaded.error());
    for (const auto& entry : *loaded) {
        for (const auto& object : entry.resource->objects) {
            if (object.text && !knownFont(object.text->font)) {
                return makeError(ErrorCode::InvalidData, concat("interface '", entry.resource->id, "' uses the font '",
                                                                object.text->font, "', which the game does not declare"));
            }
        }
        if (auto status = room::validateInterfaceScript(*entry.resource, runtime->program_->module()); !status) {
            return std::unexpected(status.error());
        }
    }
    runtime->interfaceDefinitions_ = std::move(*loaded);
    for (const auto& entry : runtime->interfaceDefinitions_) {
        if (!entry.resource->persistent) continue;
        auto scene = runtime->createScene(entry);
        if (!scene) return std::unexpected(scene.error());
        runtime->interfaces_.push_back(std::move(*scene));
    }
    natives.context().setInterfaces(&runtime->interfaces_);
    natives.context().inventory_ = &runtime->inventory_;
    runtime->inventory_.setEventListener(&natives.context());
    natives.context().fonts_ = runtime->fonts_.get();
    natives.context().audio_ = runtime->audio_.get();
    natives.context().music_ = runtime->music_.get();
    natives.context().sessionOwner_ = runtime->owner_;
    natives.context().resetSpeech(&runtime->game_);
    // The game's rooms: authored identities for this session (fresh handles, so a room reference
    // from an earlier session never resolves).
    natives.context().rooms_.clear();
    if (manifest != nullptr) {
        for (const ManifestRoom& room : manifest->rooms) {
            natives.context().rooms_.push_back({room.id, room.path, script::allocateEntityHandle()});
        }
    } else {
        for (const AssetPath& path : runtime->game_.rooms) {
            auto roomResource = sources.loadRoom(locator, path);
            if (!roomResource) {
                return makeError(roomResource.error().code, concat(game.view(), ": ", roomResource.error().message));
            }
            natives.context().rooms_.push_back({roomResource->id, path, script::allocateEntityHandle()});
        }
    }
    natives.context().refreshExternals();
    natives.context().requestTransition_ = [runtime = runtime.get()](const AdventureContext::SessionRoom& room, std::string entry,
                                                                     AdventureContext::TransitionOptions options) {
        return runtime->requestTransition(room, std::move(entry), options);
    };
    natives.context().logger_ = &host.logger();
    natives.context().roomFade_ = {};
    natives.context().cameraDirection_ = {};
    natives.context().sessionRequest_ = AdventureContext::SessionRequest::None;
    // Waiting saves and loads belong to the game that asked: a new game starts without them.
    natives.context().saveRequest_.reset();
    natives.context().loadRequest_.reset();
    natives.context().saveErrors_.clear();
    natives.context().scheduler_ = &host.scheduler();
    natives.context().saves_ = nullptr; // GameSession gives its save directory.
    natives.context().savesUnavailable_ = Error{ErrorCode::Unsupported, "this game has no save directory"};
    natives.context().gamePaused_ = false; // A new session (also a restart's) starts unpaused.
    host.scheduler().setPauseResolver(&natives.context().pauseResolver());
    natives.state_->session = true;
    if (camera != nullptr) camera->setPixelSnap(runtime->game_.pixelPerfect);
    natives.context().setCamera(camera);
    natives.context().setCursorGame(&runtime->game_);
    natives.context().loadInterface_ = [runtime = runtime.get()](std::string_view id) { return runtime->loadInterface(id); };
    natives.context().unloadInterface_ = [runtime = runtime.get()](script::ObjectRef scene) { return runtime->requestUnload(scene); };
    // Every persistent interface exists now; their init() handlers run when the game starts
    // (startGame(), or the first update()), after the host has configured the viewport.
    return runtime;
}

AdventureRuntime::~AdventureRuntime()
{
    SCHUIMM_VERIFY(!host_.isUpdating(), "an AdventureRuntime must not be destroyed while the ScriptHost updates");
    if (!natives_.inSession()) return; // Creation failed before publishing the session.
    if (cursorWindow_ != nullptr) cursorWindow_->setNativeCursorHidden(false);
    host_.cancelOwner(owner_);
    for (const auto& scene : interfaces_) host_.cancelOwner(scene->owner()); // Theirs end too.
    leaveRoom();
    natives_.context().setInterfaces(nullptr);
    natives_.context().loadInterface_ = nullptr;
    natives_.context().unloadInterface_ = nullptr;
    natives_.context().cancelAll("destroyed", true);
    natives_.context().inventory_ = nullptr;
    inventory_.setEventListener(nullptr);
    natives_.context().resetSpeech(nullptr);
    natives_.context().fonts_ = nullptr;
    natives_.context().audio_ = nullptr;
    natives_.context().music_ = nullptr;
    natives_.context().sessionOwner_ = script::noExecutionOwner;
    natives_.context().rooms_.clear();
    natives_.context().currentRoom_ = {};
    natives_.context().previousRoom_ = {};
    natives_.context().entryObject_ = {};
    natives_.context().requestTransition_ = nullptr;
    natives_.context().roomFade_ = {};
    natives_.context().cameraDirection_ = {};
    natives_.context().transitioning_ = false;
    natives_.context().sessionRequest_ = AdventureContext::SessionRequest::None;
    natives_.context().saveRequest_.reset();
    natives_.context().loadRequest_.reset();
    natives_.context().saveErrors_.clear();
    natives_.context().scheduler_ = nullptr;
    natives_.context().saves_ = nullptr;
    natives_.context().savesUnavailable_.reset();
    natives_.context().gamePaused_ = false;
    if (host_.scheduler().pauseResolver() == &natives_.context().pauseResolver()) host_.scheduler().setPauseResolver(nullptr);
    natives_.context().inRoomInit_ = false;
    natives_.context().exitCoroutine_ = {};
    natives_.context().refreshExternals();
    natives_.context().setCamera(nullptr);
    natives_.context().cursorTextureCache_ = nullptr;
    natives_.context().setCursorGame(nullptr);
    natives_.context().input() = {};
    natives_.state_->session = false;
}

Status AdventureRuntime::enterRoom(const AssetPath& room)
{
    SCHUIMM_VERIFY(!host_.isUpdating(), "rooms must not be entered while the ScriptHost updates");
    auto loaded = prepareRoom(room);
    if (!loaded) return std::unexpected(loaded.error());
    return enterPrepared(room, *loaded, false);
}

Result<room::LoadedRoom> AdventureRuntime::prepareRoom(const AssetPath& room)
{
    if (!game_.hasRoom(room)) {
        return makeError(ErrorCode::InvalidArgument, concat("'", room.view(), "' is not a room of the game '", game_.id, "'"));
    }
    auto loaded = library_.load(room);
    if (!loaded) return std::unexpected(loaded.error());
    for (const auto& session : natives_.context().rooms_) {
        if (session.path == room && session.id != loaded->resource->id) {
            return makeError(ErrorCode::InvalidData,
                             concat("room '", room.view(), "' has the id '", loaded->resource->id, "', but the game's manifest says '",
                                    session.id, "'; rebuild the game"));
        }
    }
    for (const auto& object : loaded->resource->objects) {
        if (object.text && !fonts_->contains(object.text->font)) {
            return makeError(ErrorCode::InvalidData, concat("room '", loaded->resource->id, "': object '", object.id,
                                                            "' uses the font '", object.text->font,
                                                            "', which the game does not declare"));
        }
    }
    return std::move(*loaded);
}

Status AdventureRuntime::enterPrepared(const AssetPath& room, const room::LoadedRoom& loaded, bool leaveFirst)
{
    SCHUIMM_VERIFY(!host_.isUpdating(), "rooms must not be entered while the ScriptHost updates");
    const script::ObjectRef from = natives_.context().currentRoom_;
    // A transition destroys the departing room before it creates the next one (one live room
    // at a time); enterRoom() keeps the current room if the new one cannot be created.
    if (leaveFirst) leaveRoom();
    // A room without scripts has no program in LoadedRoom; it still shares the session's.
    auto instance = room::RoomInstance::create(loaded, host_, loaded.script ? globals_ : nullptr);
    if (!instance) return std::unexpected(instance.error());
    leaveRoom();
    room_ = std::move(*instance);
    room_->setTextMetrics(fonts_.get());
    // Current and previous rooms before anything of the new room runs.
    AdventureContext& context = natives_.context();
    const auto* entered = context.findRoomByPath(room);
    context.previousRoom_ = from;
    context.currentRoom_ = entered != nullptr ? entered->handle : script::ObjectRef{};
    context.entryObject_ = {};
    // Every room starts with its own camera: the authored one, or (0, 0) at zoom 1, within the
    // room, following nobody, with the room's smoothing and dead zone and no operations. Nothing
    // carries over from the previous room.
    context.resetCamera(room_->resource().camera);
    if (Camera2D* camera = context.camera()) {
        const room::RoomResource& resource = room_->resource();
        camera->setBounds(RectF{0, 0, static_cast<float>(resource.size.width), static_cast<float>(resource.size.height)});
        camera->setZoom(resource.camera.zoom);
        camera->setPosition(resource.camera.position);
    }
    context.setActiveRoom(room_.get());
    roomPath_ = room;
    ++roomGeneration_;
    return {};
}

AdventureRuntime::Preferences AdventureRuntime::preferences() const
{
    Preferences preferences;
    for (std::size_t i = 0; i < preferences.busVolumes.size(); ++i) {
        preferences.busVolumes[i] = audio_->busVolume(static_cast<ScriptAudioBus>(i));
    }
    preferences.speech = natives_.context().speechPreferences();
    return preferences;
}

void AdventureRuntime::restorePreferences(const Preferences& preferences)
{
    for (std::size_t i = 0; i < preferences.busVolumes.size(); ++i) {
        audio_->setBusVolume(static_cast<ScriptAudioBus>(i), preferences.busVolumes[i]);
    }
    natives_.context().setSpeechPreferences(preferences.speech);
}

void AdventureRuntime::leaveRoom()
{
    SCHUIMM_VERIFY(!host_.isUpdating(), "rooms must not be left while the ScriptHost updates");
    if (!room_) return;
    natives_.context().setActiveRoom(nullptr);
    natives_.context().currentRoom_ = {};
    room_.reset();
    roomPath_.reset();
}

Result<script::DispatchResult> AdventureRuntime::dispatchRoom(std::string_view event, std::vector<script::Value> arguments)
{
    if (!room_) return script::DispatchResult{};
    return room_->dispatchRoom(event, std::move(arguments));
}

Result<script::DispatchResult> AdventureRuntime::dispatchObject(std::string_view object, std::string_view event,
                                                                std::vector<script::Value> arguments)
{
    if (!room_) return script::DispatchResult{};
    return room_->dispatch(object, event, std::move(arguments));
}

Result<script::DispatchResult> AdventureRuntime::dispatchActor(std::string_view actor, std::string_view event,
                                                               std::vector<script::Value> arguments)
{
    if (!room_) return script::DispatchResult{};
    return room_->dispatchActor(actor, event, std::move(arguments));
}

Result<script::DispatchResult> AdventureRuntime::dispatchItem(std::string_view id, std::string_view event,
                                                               std::vector<script::Value> arguments)
{
    if (failure_) return makeError(ErrorCode::InvalidState, "the game session has stopped");
    const auto* item = inventory_.find(id);
    if (item == nullptr) {
        return makeError(ErrorCode::NotFound, concat("no inventory item with id '", id, "'"));
    }
    return inventory_.dispatch(*item, event, std::move(arguments));
}

Result<script::CoroutineHandle> AdventureRuntime::start(std::string_view function, std::vector<script::Value> arguments)
{
    if (failure_) return makeError(ErrorCode::InvalidState, "the game session has stopped");
    return host_.start(globals_, function, std::move(arguments), owner_);
}

Status AdventureRuntime::initializeInterfaces()
{
    if (interfacesInitialized_) return {};
    interfacesInitialized_ = true;
    // In declaration order, synchronously; each may refer to every other persistent interface.
    const std::vector<script::ObjectRef> scenes = [this] {
        std::vector<script::ObjectRef> handles;
        for (const auto& scene : interfaces_) handles.push_back(scene->handle());
        return handles;
    }();
    for (const script::ObjectRef handle : scenes) {
        for (const auto& scene : interfaces_) {
            if (scene->handle() != handle) continue;
            if (auto status = initializeScene(*scene); !status) return status;
            break;
        }
    }
    return {};
}

Result<bool> AdventureRuntime::startGame()
{
    if (failure_) return makeError(ErrorCode::InvalidState, "the game session has stopped");
    if (auto initialized = initializeInterfaces(); !initialized) {
        fail(initialized.error().message);
        return std::unexpected(initialized.error());
    }
    if (started_) return true;
    const auto index = program_->findFunction(startGameFunction);
    if (!index) {
        started_ = true;
        return false; // A game without start_game() starts with nothing running.
    }
    if (!hasLifecycleSignature(program_->module().functions[*index])) {
        return makeError(ErrorCode::InvalidData, "Invalid start_game signature. Expected func start_game() with no parameters and no return value.");
    }
    // Its outcome is watched through a token: the coroutine's own record is released after the
    // update it ends in, possibly before the runtime looks.
    auto outcome = script::CompletionToken::create();
    auto started = host_.start(globals_, startGameFunction, {}, owner_, script::Suspension::Allowed, outcome);
    if (!started) return std::unexpected(started.error());
    started_ = true;
    startOutcome_ = std::move(outcome);
    return true;
}

void AdventureRuntime::configureInput(Extent2D window, Extent2D framebuffer, PresentationSettings presentation,
                                      bool focused, bool minimized)
{
    context().input().configure(window, framebuffer, presentation, focused, minimized);
    if (cursorWindow_ != nullptr) {
        context().input().syncPointer(focused && !minimized ? cursorWindow_->pointerPosition() : std::nullopt);
        updateNativeCursor();
    }
}

void AdventureRuntime::collectInput(const WindowEvent& event)
{
    SCHUIMM_VERIFY(!host_.isUpdating(), "native events are collected before the ScriptHost update");
    context().input().collect(event, context().camera(), room_ != nullptr, [this](Vec2 screen) {
        return context().entityAtScreen(screen);
    });
    if (cursorWindow_ != nullptr) {
        const auto* focus = std::get_if<FocusChangedEvent>(&event);
        const auto* minimized = std::get_if<MinimizedChangedEvent>(&event);
        if ((focus != nullptr && focus->focused) || (minimized != nullptr && !minimized->minimized) ||
            std::holds_alternative<WindowResizedEvent>(event)) {
            context().input().syncPointer(cursorWindow_->isFocused() && !cursorWindow_->isMinimized()
                                              ? cursorWindow_->pointerPosition() : std::nullopt);
        }
        updateNativeCursor();
    }
}

Status AdventureRuntime::attachCursorDisplay(Window& window, TextureCache& textures, PresentationSettings presentation)
{
    if (cursorWindow_ != nullptr) return makeError(ErrorCode::InvalidState, "a cursor display is already attached");
    std::vector<TextureCache::Handle> loaded;
    loaded.reserve(game_.cursors.size());
    std::map<AssetPath, TextureCache::Handle> pages;
    for (const auto& cursor : game_.cursors) {
        if (cursor.isAnimated()) {
            // Every image the clip's frames use, each once; each frame lies inside its image.
            for (const auto& frame : cursor.resolved.clip().frames) {
                const animation::SpriteDefinition& sprite = frame.sprite;
                if (!pages.contains(sprite.image)) {
                    auto texture = textures.load(ResourceId<Image>(sprite.image));
                    if (!texture) return std::unexpected(texture.error());
                    pages.emplace(sprite.image, std::move(*texture));
                }
                const Extent2D size = pages.at(sprite.image)->size();
                if (sprite.source.x + sprite.source.width > size.width || sprite.source.y + sprite.source.height > size.height) {
                    return makeError(ErrorCode::InvalidData, concat("cursor '", cursor.id, "': a frame exceeds '",
                                                                    sprite.image.view(), "'"));
                }
            }
            loaded.emplace_back();
            continue;
        }
        auto texture = textures.load(ResourceId<Image>(*cursor.image));
        if (!texture) return std::unexpected(texture.error());
        loaded.push_back(std::move(*texture));
    }
    if (auto* item = inventory_.find(context().cursorItem_)) {
        if (auto status = item->prepareTexture(textures); !status) return status;
    }
    cursorTextures_ = std::move(loaded);
    cursorPages_ = std::move(pages);
    context().cursorTextureCache_ = &textures;
    cursorWindow_ = &window;
    configureInput(window.size(), window.framebufferSize(), presentation, window.isFocused(), window.isMinimized());
    return {};
}

void AdventureRuntime::updateNativeCursor()
{
    if (cursorWindow_ != nullptr) {
        const bool hideNative = context().cursor_.has_value() || !context().cursorItem_.isNull() ||
                                !context().cursorVisible_;
        cursorWindow_->setNativeCursorHidden(hideNative && context().input().screenPosition().has_value());
    }
}

void AdventureRuntime::drawRoomFade(Renderer2D& renderer)
{
    const AdventureContext::RoomFade& fade = context().roomFade();
    if (fade.amount <= 0.0f) return;
    Color color = room::colorFromCode(fade.color);
    color.a *= fade.amount;
    const Transform2D view = renderer.view();
    renderer.resetView(); // Screen space: the camera does not move or scale it.
    const Extent2D screen = renderer.virtualResolution();
    renderer.fillRect(RectF{0, 0, static_cast<float>(screen.width), static_cast<float>(screen.height)}, color);
    renderer.setView(view);
}

Status AdventureRuntime::drawInterfaces(Renderer2D& renderer, TextureCache& textures)
{
    const auto visible = context().visibleInterfaces();
    if (visible.empty()) return {};
    std::vector<std::vector<ItemInstance*>> items;
    items.reserve(visible.size());
    for (auto* scene : visible) {
        if (auto status = scene->prepareTextures(textures); !status) return status;
        auto& presented = items.emplace_back(inventory_.presentedItems(scene->handle()));
        for (auto* item : presented) {
            if (auto status = item->prepareTexture(textures); !status) return status;
        }
    }
    const Transform2D saved = renderer.view();
    renderer.resetView();
    const auto fonts = fonts_->lookup(renderer);
    DynamicTextureCache& dynamic = dynamicTextures(renderer);
    for (std::size_t i = 0; i < visible.size(); ++i) {
        InterfaceScene& scene = *visible[i];
        Status status;
        if (scene.opacity() >= 1.0f) {
            status = scene.draw(renderer, items[i], fonts, &dynamic); // Opaque: drawn directly.
        } else if (scene.opacity() > 0.0f) {
            status = drawFadingScene(renderer, scene, items[i], fonts);
        }
        if (!status) {
            renderer.setView(saved);
            return status;
        }
    }
    renderer.setView(saved);
    return {};
}

Status AdventureRuntime::drawFadingScene(Renderer2D& renderer, InterfaceScene& scene, std::span<ItemInstance* const> items,
                                         const room::FontLookup& fonts)
{
    // The whole scene is drawn into a transparent target, then put on the screen at the scene's
    // opacity: overlapping artwork of the scene blends with itself as when it is opaque, and
    // only the result fades (multiplying every sprite's alpha would show the overlaps). One
    // target, the size of the virtual screen, serves every fading scene in turn.
    const Extent2D screen = renderer.virtualResolution();
    if (!fadeTarget_ || fadeTargetRenderer_ != &renderer || fadeTarget_->size() != screen) {
        fadeTarget_.reset();
        auto created = renderer.createRenderTarget({screen, {TextureFilter::Nearest}});
        if (!created) return std::unexpected(created.error());
        fadeTarget_ = std::move(*created);
        fadeTargetRenderer_ = &renderer;
    }
    renderer.beginRenderTarget(*fadeTarget_);
    renderer.clear(Color{0.0f, 0.0f, 0.0f, 0.0f});
    const Status status = scene.draw(renderer, items, fonts, dynamicTextures_.get());
    renderer.endRenderTarget();
    if (!status) return status;
    // The target holds premultiplied colour and tints are straight alpha, so a tint of
    // (1, 1, 1, a) scales every channel of the composite by a. Flushed at once: the composite's
    // sprite layer must not sort it against the scenes drawn after it.
    const float a = scene.opacity();
    renderer.drawTexture(fadeTarget_->texture(), RectF{0, 0, static_cast<float>(screen.width), static_cast<float>(screen.height)},
                         RectF{0.0f, 0.0f, 1.0f, 1.0f}, Color{1.0f, 1.0f, 1.0f, a});
    renderer.flush();
    return {};
}

DynamicTextureCache& AdventureRuntime::dynamicTextures(Renderer2D& renderer)
{
    if (!dynamicTextures_ || &dynamicTextures_->renderer() != &renderer) {
        dynamicTextures_ = std::make_unique<DynamicTextureCache>(renderer);
    }
    dynamicTextures_->purge();
    return *dynamicTextures_;
}

void AdventureRuntime::releaseRenderTargets() noexcept
{
    dynamicTextures_.reset();
    fadeTarget_.reset();
    fadeTargetRenderer_ = nullptr;
}

void AdventureRuntime::drawCursor(Renderer2D& renderer)
{
    if (cursorWindow_ == nullptr) return;
    updateNativeCursor();
    auto position = context().input().screenPosition();
    if (!position || !context().cursorVisible_) return;

    const Texture* texture = nullptr;
    Vec2 hotspot;
    if (game_.pixelPerfect) *position = {std::round(position->x), std::round(position->y)};
    if (const animation::AnimationPlayer* playback = context().cursorPlayback()) {
        // The current frame of the animated cursor, its pivot on the pointer (screen space).
        const animation::SpriteDefinition& frame = playback->currentSprite();
        const auto page = cursorPages_.find(frame.image);
        if (page == cursorPages_.end()) return;
        const Vec2 topLeft = *position - frame.pivot;
        Sprite drawn;
        drawn.texture = page->second.get();
        drawn.destination = {topLeft.x, topLeft.y, static_cast<float>(frame.source.width), static_cast<float>(frame.source.height)};
        drawn.source = RectF{static_cast<float>(frame.source.x), static_cast<float>(frame.source.y),
                             static_cast<float>(frame.source.width), static_cast<float>(frame.source.height)};
        const Transform2D previousView = renderer.view();
        renderer.resetView();
        renderer.drawSprite(drawn);
        renderer.setView(previousView);
        return;
    }
    if (const auto selected = context().cursor_) {
        texture = cursorTextures_[*selected].get();
        hotspot = game_.cursors[*selected].hotspot;
    } else if (const auto* item = inventory_.find(context().cursorItem_)) {
        if (item->isAnimated()) {
            // The item's current frame (its own playback, never advanced here), its pivot on the
            // pointer.
            const auto shown = item->spriteAt(*position);
            if (!shown || item->textures == nullptr) return;
            const Transform2D previousView = renderer.view();
            renderer.resetView();
            renderer.drawSprite(room::makeSprite(*shown, *item->textures, 0, nullptr));
            renderer.setView(previousView);
            return;
        }
        // A static item: its texture in its (scaled) rectangle, the hotspot on the pointer.
        const auto shown = item->spriteAt(*position);
        if (!shown || !item->texture) return;
        const Transform2D previousView = renderer.view();
        renderer.resetView();
        renderer.drawTexture(*item->texture.get(), shown->destination);
        renderer.setView(previousView);
        return;
    }
    if (texture == nullptr) return;
    const auto size = texture->size();
    const Vec2 topLeft = *position - hotspot;
    const Transform2D previousView = renderer.view();
    renderer.resetView();
    renderer.drawTexture(*texture, {topLeft.x, topLeft.y, static_cast<float>(size.width), static_cast<float>(size.height)});
    renderer.setView(previousView);
}

void AdventureRuntime::queueInput(InputHandler handler, std::vector<script::Value> arguments)
{
    const auto handlerIndex = static_cast<std::size_t>(handler);
    const auto& signature = inputHandlers()[handlerIndex];
    const auto index = inputFunctions_[handlerIndex];
    if (!index) return;
    if (!arguments.empty() && arguments.front().is(script::ScriptType::Enum)) {
        const auto type = program_->module().functions[*index].parameters.front();
        arguments.front() = script::Value::fromEnum(type.enumIndex, arguments.front().enumOrdinal());
    }
    // Input handlers stay available while the game is paused; inventory_changed is gameplay.
    const script::PauseKey pause =
        handler == InputHandler::InventoryChanged ? script::pauseKeyGlobal : script::pauseKeyGlobalUnpauseable;
    (void)host_.start(globals_, signature.name, std::move(arguments), owner_,
                      signature.maySuspend ? script::Suspension::Allowed : script::Suspension::Forbidden, {}, pause);
}

void AdventureRuntime::update(double deltaSeconds)
{
    // Lifecycle work happens here, between script updates: failures stop the session, and room
    // transitions destroy and create rooms.
    if (!interfacesInitialized_) {
        if (auto initialized = initializeInterfaces(); !initialized) fail(initialized.error().message);
    }
    watchLifecycle();
    if (failure_) return;
    processUnloads();
    if (failure_) return;
    advanceTransition();
    if (failure_) return;
    // Game pausing (Adventure.md, "Game pausing"): each system skips what is frozen; the clocks
    // and everything unpauseable go on.
    const bool paused = context().isGamePaused();
    // Playtime counts like the game clock: not while the game is paused (the scheduler charges
    // waits at the same boundary).
    if (!paused && std::isfinite(deltaSeconds) && deltaSeconds > 0.0) {
        playtime_ += static_cast<std::int64_t>(std::llround(std::min(deltaSeconds, 3600.0) * 1e9));
    }
    const bool roomFrozen = context().frozen(context().roomPauseKey());
    context().prepareApproaches();
    if (room_) room_->update(deltaSeconds, paused);
    // Animated properties once the actors walked (a walk started by a script already replaced a
    // move_to()), before the camera follows and anything is drawn or picked.
    context().updatePropertyOperations(deltaSeconds);
    // Continuous walking (Adventure.md): an actor that arrived keeps its walk clip until the
    // scripts resumed by the arrival had their turn in this frame; whatever they did not replace
    // with another walk or animation turns idle then, before the frame is drawn. Queued in every
    // update with a room, since the scripts themselves can complete a walk (a zero-distance
    // request while walking). It is queued before any interaction dispatch of this update; those
    // act only on a walk that has already ended, so they leave no idle pending. The queue is
    // empty again when the frame ends, so snapshots are not held up.
    if (room_) {
        host_.scheduler().afterUpdate([self = std::weak_ptr<AdventureRuntime*>(self_)] {
            if (const auto runtime = self.lock(); runtime && (*runtime)->room_) (*runtime)->room_->settlePendingIdles();
        });
    }
    // Likewise, the talking animations of lines that ended (Speech.md, "Talking animations") are
    // released once the scripts had their turn to start the next line.
    host_.scheduler().afterUpdate([self = std::weak_ptr<AdventureRuntime*>(self_)] {
        if (const auto runtime = self.lock()) (*runtime)->context().settleTalking();
    });
    // Once the actors have moved: the scripted zoom, then the scripted movement or else the
    // following of the camera's target. Their completions are delivered by publish() below.
    if (room_ && !roomFrozen) context().updateCamera(deltaSeconds);
    for (const auto& scene : interfaces_) scene->update(deltaSeconds, paused);
    // Animated items, possessed or not, shown or not: once per update, after the interfaces
    // (their events and ends are delivered by publish() below). A pauseable item freezes with
    // the game; one that is not plays on.
    inventory_.updateAnimations(animation::animationFlicks(deltaSeconds), [this](const ItemInstance& item) {
        return context().frozen(item.handle.id);
    });
    // The animated cursor turns while the game is paused too (Adventure.md, "Animated cursors").
    context().advanceCursor(animation::animationFlicks(deltaSeconds));
    // Speech timers run on the same clock as the room: their outcomes are delivered just below.
    // Audio first: a voiced line ends in the same update as its recording. Music fades first
    // of all, so a faded-out voice is released in the same update.
    if (music_) music_->update(deltaSeconds);
    if (audio_) audio_->update(deltaSeconds, context().recorded_);
    if (!roomFrozen) context().updateRoomFade(deltaSeconds);
    context().updateSpeech(deltaSeconds);
    context().publish();
    if (inventory_.takeChange()) queueInput(InputHandler::InventoryChanged, {});
    for (auto& event : context().input().takeEvents()) {
        const auto index = static_cast<std::size_t>(event.handler);
        if (!inputFunctions_[index]) continue;
        const auto& signature = inputHandlers()[index];
        std::vector<script::Value> arguments;
        arguments.reserve(signature.parameters.size());
        for (const auto& parameter : signature.parameters) {
            if (parameter.kind == script::ScriptType::Enum) {
                arguments.push_back(script::Value::fromEnum(0, event.ordinal));
            } else if (parameter.kind == script::ScriptType::Entity) {
                arguments.push_back(std::move(event.target));
            } else {
                arguments.push_back(script::Value::fromVec2(static_cast<double>(event.value.x),
                                                           static_cast<double>(event.value.y)));
            }
        }
        queueInput(event.handler, std::move(arguments));
    }
    if (!inputFunctions_[static_cast<std::size_t>(InputHandler::MouseOverChanged)]) return;
    auto mouseOver = context().mouseOver();
    if (mouseOver.asReference() != lastMouseOver_) {
        lastMouseOver_ = mouseOver.asReference();
        queueInput(InputHandler::MouseOverChanged, {std::move(mouseOver)});
    }
}

} // namespace schuimm::adventure
