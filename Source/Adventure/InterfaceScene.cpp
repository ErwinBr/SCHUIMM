#include "Adventure/InterfaceScene.h"

#include "Adventure/AdventureContext.h"
#include "Adventure/GameAudio.h"
#include "Adventure/Inventory.h"

#include "Core/Common/StringBuilder.h"
#include "Room/EntityProjection.h"
#include "RoomGraphics/RoomRenderer.h"
#include "Script/Runtime/EntityHandles.h"

#include <algorithm>
#include <cmath>

namespace schuimm::adventure {

InterfaceScene::InterfaceScene(room::LoadedInterface loaded, script::ScriptHost& host, script::ExecutionOwner owner,
                               bool pixelPerfect)
    : loaded_(std::move(loaded))
    , host_(host)
    , owner_(owner)
    , handle_(script::allocateEntityHandle())
    , position_(loaded_.resource->position)
    , visible_(loaded_.resource->visible)
    , modal_(loaded_.resource->modal)
    , pixelPerfect_(pixelPerfect)
    , order_(loaded_.resource->order)
    , pauseable_(loaded_.resource->pauseable)
{
    const auto& layers = loaded_.resource->layers;
    layers_.reserve(layers.size());
    for (std::size_t i = 0; i < layers.size(); ++i) {
        layers_.push_back(room::SceneryLayer::create(layers[i], loaded_.artwork.layerAnimations[i]));
        layers_.back().setPlaybackEventSink(&events_);
    }
    const auto& definitions = loaded_.resource->objects;
    objects_.reserve(definitions.size());
    for (std::size_t i = 0; i < definitions.size(); ++i) {
        objects_.push_back(room::RoomObject::create(definitions[i], loaded_.artwork.objectAnimations[i]));
        objects_.back().setPlaybackEventSink(&events_);
    }
    objectScripts_.resize(objects_.size());
}

Result<std::unique_ptr<InterfaceScene>> InterfaceScene::create(
    room::LoadedInterface loaded, script::ScriptHost& host, script::ExecutionOwner owner,
    const std::shared_ptr<script::GlobalState>& globals, bool pixelPerfect)
{
    const auto& program = *globals->program();
    if (auto status = room::validateInterfaceScript(*loaded.resource, program.module()); !status) {
        return std::unexpected(status.error());
    }
    std::unique_ptr<InterfaceScene> scene(new InterfaceScene(std::move(loaded), host, owner, pixelPerfect));
    const auto& source = scene->loaded_.resource->script;
    if (!source) return scene;
    const auto bind = [&](script::BehaviourKind kind, std::string_view name, script::Value self,
                          std::shared_ptr<script::BehaviourInstance>& binding) -> Status {
        const auto index = program.findBehaviour(kind, source->view(), name);
        if (!index) return {};
        auto instance = script::BehaviourInstance::create(globals, *index, std::move(self));
        if (!instance) return std::unexpected(instance.error());
        binding = std::move(*instance);
        return {};
    };
    if (auto status = bind(script::BehaviourKind::Interface, {}, script::Value::fromInterface(scene->handle_),
                           scene->script_); !status) {
        return std::unexpected(status.error());
    }
    for (std::size_t i = 0; i < scene->objects_.size(); ++i) {
        const auto& object = scene->objects_[i];
        if (auto status = bind(script::BehaviourKind::InterfaceObject, object.id(),
                               script::Value::fromObject(object.handle()), scene->objectScripts_[i]); !status) {
            return std::unexpected(status.error());
        }
    }
    return scene;
}

InterfaceScene::~InterfaceScene()
{
    for (const auto& instance : objectScripts_) {
        if (instance) instance->expire();
    }
    if (script_) script_->expire();
}

Status InterfaceScene::setPosition(Vec2 position)
{
    if (!std::isfinite(position.x) || !std::isfinite(position.y) ||
        std::fabs(position.x) > room::maxActorCoordinate || std::fabs(position.y) > room::maxActorCoordinate) {
        return makeError(ErrorCode::InvalidArgument, "interface position exceeds the coordinate range");
    }
    position_ = position;
    return {};
}

room::SceneryLayer* InterfaceScene::layer(std::string_view id) noexcept
{
    const auto found = std::ranges::find_if(layers_, [id](const auto& entry) { return entry.id() == id; });
    return found == layers_.end() ? nullptr : &*found;
}

room::SceneryLayer* InterfaceScene::layer(script::ObjectRef handle) noexcept
{
    if (handle.isNull()) return nullptr;
    const auto found = std::ranges::find(layers_, handle, &room::SceneryLayer::handle);
    return found == layers_.end() ? nullptr : &*found;
}

room::RoomObject* InterfaceScene::object(std::string_view id) noexcept
{
    const auto found = std::ranges::find_if(objects_, [id](const auto& entry) { return entry.id() == id; });
    return found == objects_.end() ? nullptr : &*found;
}

room::RoomObject* InterfaceScene::object(script::ObjectRef handle) noexcept
{
    const auto found = std::ranges::find(objects_, handle, &room::RoomObject::handle);
    return found == objects_.end() ? nullptr : &*found;
}

std::shared_ptr<script::BehaviourInstance> InterfaceScene::behaviour(const room::RoomObject* object) const
{
    if (object == nullptr) return script_;
    const auto found = std::ranges::find_if(objects_, [object](const auto& entry) { return &entry == object; });
    return found == objects_.end() ? nullptr : objectScripts_[static_cast<std::size_t>(found - objects_.begin())];
}

script::CompletionRef InterfaceScene::fade(bool in, double seconds, std::vector<script::CompletionRef>& recorded)
{
    const bool fading = fadeToken_ && fadeToken_->isPending();
    if (in && visible_ && opacity_ >= 1.0f && !fading) return {}; // Shown already.
    if (!in && !visible_) return {};                               // Hidden already.
    if (fading) {
        fadeToken_->recordCancelled("replaced");
        recorded.push_back(std::move(fadeToken_));
    }
    fadeToken_ = {};
    if (in && !visible_) {
        visible_ = true; // Shown from transparent.
        opacity_ = 0.0f;
    }
    fadeTarget_ = in ? 1.0f : 0.0f;
    if (seconds <= 0.0) {
        opacity_ = fadeTarget_;
        if (!in) visible_ = false;
        return {};
    }
    fadeRate_ = std::abs(static_cast<double>(fadeTarget_ - opacity_)) / seconds;
    fadeToken_ = script::CompletionToken::create();
    return fadeToken_;
}

void InterfaceScene::stopFade(std::string_view reason, std::vector<script::CompletionRef>& recorded)
{
    if (fadeToken_ && fadeToken_->isPending()) {
        fadeToken_->recordCancelled(std::string(reason));
        recorded.push_back(std::move(fadeToken_));
    }
    fadeToken_ = {};
    opacity_ = 1.0f;
    fadeTarget_ = 1.0f;
}

void InterfaceScene::updateFade(double deltaSeconds, std::vector<script::CompletionRef>& recorded)
{
    if (!fadeToken_) return;
    if (opacity_ != fadeTarget_ && deltaSeconds > 0.0) {
        const auto step = static_cast<float>(fadeRate_ * deltaSeconds);
        if (std::abs(fadeTarget_ - opacity_) <= step + 1e-5f) {
            opacity_ = fadeTarget_;
        } else {
            opacity_ += opacity_ < fadeTarget_ ? step : -step;
        }
    }
    if (opacity_ != fadeTarget_) return;
    if (fadeTarget_ <= 0.0f) visible_ = false; // Faded out: hidden (and no longer picked).
    fadeToken_->recordCompleted();
    recorded.push_back(std::move(fadeToken_));
    fadeToken_ = {};
}

std::vector<script::ObjectRef> InterfaceScene::handles() const
{
    std::vector<script::ObjectRef> out{handle_};
    for (const room::SceneryLayer& layer : layers_) out.push_back(layer.handle());
    for (const room::RoomObject& object : objects_) out.push_back(object.handle());
    return out;
}

Result<script::InvokeResult> InterfaceScene::invoke(std::string_view event)
{
    if (!script_) return script::InvokeResult{};
    return host_.invokeNow(script_, event, owner_, handle_.id);
}

Result<script::DispatchResult> InterfaceScene::dispatch(const room::RoomObject* object, std::string_view event,
                                                         std::vector<script::Value> arguments,
                                                         script::CompletionRef completion)
{
    const auto instance = behaviour(object);
    if (!instance) return script::DispatchResult{};
    return host_.dispatch(instance, event, std::move(arguments), owner_, std::move(completion),
                          object != nullptr ? object->handle().id : handle_.id);
}

void InterfaceScene::update(double seconds, bool gamePaused)
{
    // Each object keeps its exact playback position: a frozen one resumes where it stopped.
    for (auto& object : objects_) {
        if (!(gamePaused && isPauseable(object))) object.advanceAnimation(seconds);
    }
    for (auto& layer : layers_) {
        if (!(gamePaused && isPauseable(layer))) layer.advanceAnimation(seconds);
    }
}

Status InterfaceScene::prepareTextures(TextureCache& textures)
{
    if (textures_) return {};
    auto prepared = room::RoomTextures::prepareScene(textures, loaded_.artwork);
    if (!prepared) return std::unexpected(prepared.error());
    textures_.emplace(std::move(*prepared));
    return {};
}

std::vector<room::ScenePlacement> InterfaceScene::sceneOrder(std::span<ItemInstance* const> items) const
{
    auto order = room::scenePlacements(layers_, objects_, items.size());
    const auto firstItem = layers_.size() + objects_.size();
    for (std::size_t i = 0; i < items.size(); ++i) {
        order.push_back({room::RoomDrawKind::Item, items[i]->position.y, firstItem + i, i});
    }
    room::sortScenePlacements(order);
    return order;
}

namespace {

// Scaled about the anchor (the local position) by the manual scale, then mirrored around it.
std::optional<room::RoomSprite> flipped(std::optional<room::RoomSprite> sprite, Vec2 anchor, const room::Appearance& a)
{
    if (sprite) sprite->destination = room::scaledAbout(sprite->destination, anchor, a.scale);
    if (sprite && (a.flipX || a.flipY)) sprite = room::flippedSprite(std::move(*sprite), anchor, a.flipX, a.flipY);
    return sprite;
}

} // namespace

std::optional<room::RoomSprite> InterfaceScene::objectSprite(const room::RoomObject& object) const
{
    return flipped(object.sprite(loaded_.artwork.imageSizes), object.position(), object.appearance());
}

std::optional<room::RoomSprite> InterfaceScene::sprite(const room::ScenePlacement& entry) const
{
    if (entry.kind == room::RoomDrawKind::Layer) {
        const room::SceneryLayer& layer = layers_[entry.index];
        return flipped(layer.sprite(loaded_.artwork.imageSizes), layer.position(), layer.appearance());
    }
    return objectSprite(objects_[entry.index]);
}

Vec2 InterfaceScene::anchorOnScreen(Vec2 local, const std::optional<room::RoomSprite>& shown) const
{
    if (pixelPerfect_ && shown) {
        // The artwork's snap offset applies to its anchor too, including fractional pivots.
        const Vec2 topLeft{shown->destination.x, shown->destination.y};
        return screenPosition(topLeft) + (local - topLeft);
    }
    return screenPosition(local);
}

Vec2 InterfaceScene::screenAnchor(const room::ScenePlacement& entry) const
{
    if (entry.kind == room::RoomDrawKind::Layer) return anchorOnScreen(layers_[entry.index].position(), sprite(entry));
    return hitAreaOrigin(objects_[entry.index]);
}

const room::Appearance& InterfaceScene::appearanceOf(const room::ScenePlacement& entry,
                                                     std::span<ItemInstance* const> items) const noexcept
{
    if (entry.kind == room::RoomDrawKind::Layer) return layers_[entry.index].appearance();
    if (entry.kind == room::RoomDrawKind::Object) return objects_[entry.index].appearance();
    return items[entry.index]->appearance;
}

Vec2 InterfaceScene::screenPosition(Vec2 local) const noexcept
{
    const Vec2 screen = position_ + local;
    if (pixelPerfect_) return {std::round(screen.x), std::round(screen.y)};
    return screen;
}

room::RoomSprite InterfaceScene::screenSprite(room::RoomSprite frame) const
{
    const Vec2 topLeft = screenPosition({frame.destination.x, frame.destination.y});
    frame.destination.x = topLeft.x;
    frame.destination.y = topLeft.y;
    return frame;
}

std::optional<RectF> InterfaceScene::textScreenBounds(const room::RoomObject& object) const
{
    const auto local = object.textBounds(textMetrics_, object.position());
    if (!local) return std::nullopt;
    const Vec2 topLeft = screenPosition({local->x, local->y});
    return RectF{topLeft.x, topLeft.y, local->width, local->height};
}

std::optional<RectF> InterfaceScene::scaledTextScreenBounds(const room::RoomObject& object) const
{
    const auto bounds = textScreenBounds(object);
    if (!bounds) return bounds;
    return room::scaledAbout(*bounds, hitAreaOrigin(object), object.appearance().scale);
}

std::optional<RectF> InterfaceScene::artworkScreenBounds(const room::RoomObject& object) const
{
    std::optional<RectF> bounds;
    if (object.showsText()) bounds = scaledTextScreenBounds(object);
    else if (const auto frame = objectSprite(object)) bounds = screenSprite(*frame).destination;
    if (!bounds || object.appearance().rotation == 0.0f) return bounds;
    return room::transformedBounds(room::rotationAbout(hitAreaOrigin(object), object.appearance().rotation), *bounds);
}

RectF InterfaceScene::itemScreenBounds(const ItemInstance& item) const
{
    // An animated item without a frame shown has no extent: a point at its hotspot.
    const auto shown = item.sprite();
    if (!shown) return RectF{screenPosition(item.position).x, screenPosition(item.position).y, 0.0f, 0.0f};
    return screenSprite(*shown).destination;
}

std::vector<std::string> InterfaceScene::unknownFonts(const std::function<bool(std::string_view)>& known) const
{
    std::vector<std::string> unknown;
    for (const room::RoomObject& object : objects_) {
        if (const auto* text = object.text(); text != nullptr && !known(text->font)) {
            unknown.push_back(text->font);
        }
    }
    return unknown;
}

Vec2 InterfaceScene::hitAreaOrigin(const room::RoomObject& object) const
{
    if (pixelPerfect_ && object.showsText()) {
        // The text's snap offset applies to its authored hit area too.
        if (const auto local = object.textBounds(textMetrics_, object.position())) {
            const Vec2 topLeft{local->x, local->y};
            return screenPosition(topLeft) + (object.position() - topLeft);
        }
    }
    return anchorOnScreen(object.position(), object.showsText() ? std::nullopt : objectSprite(object));
}

InterfaceScene::PickResult InterfaceScene::pick(Vec2 screenPosition, std::span<ItemInstance* const> items) const
{
    if (!visible_ || !std::isfinite(screenPosition.x) || !std::isfinite(screenPosition.y)) return {};
    const auto order = sceneOrder(items);
    for (auto entry = order.rbegin(); entry != order.rend(); ++entry) {
        const room::Appearance& appearance = appearanceOf(*entry, items);
        const bool transparent = appearance.opacity <= 0.0f;
        if (entry->kind == room::RoomDrawKind::Item) {
            const auto& item = *items[entry->index];
            const auto shown = item.sprite();
            if (item.interactive && !transparent && shown && item.covers(screenSprite(*shown), screenPosition)) {
                return {script::Value::fromItem(item.handle)};
            }
            continue;
        }
        // The point in the entry's unrotated screen artwork.
        const Vec2 anchor = screenAnchor(*entry);
        Vec2 point = screenPosition;
        if (appearance.rotation != 0.0f) {
            const auto inverse = room::rotationAbout(anchor, appearance.rotation).inverse();
            const auto mapped = inverse ? inverse->applyChecked(screenPosition) : std::nullopt;
            if (!mapped) continue;
            point = *mapped;
        }
        const auto spriteHits = [&] {
            const auto frame = sprite(*entry);
            return frame && room::sceneSpriteCovers(screenSprite(*frame), point, loaded_.artwork.alphaMasks);
        };
        if (entry->kind == room::RoomDrawKind::Layer) {
            if (layers_[entry->index].blocksPicking() && !transparent && spriteHits()) return {.blocked = true};
            continue;
        }
        const auto& object = objects_[entry->index];
        if (!object.interactive()) continue;
        if (transparent && (object.showsText() || objectSprite(object))) continue; // Artwork-free regions stay.
        const auto& area = object.definition().hitArea;
        if (!area && object.showsText()) {
            if (room::textCovers(scaledTextScreenBounds(object), point)) return {script::Value::fromObject(object.handle())};
            continue;
        }
        bool hit = false;
        if (area) {
            // The area turns with the artwork (above), and scales and mirrors with it around the
            // anchor.
            const Vec2 local = point - anchor;
            hit = room::sceneAreaCovers(*area, {appearance.flipX ? -local.x : local.x, appearance.flipY ? -local.y : local.y},
                                        {}, appearance.scale);
        } else {
            hit = spriteHits();
        }
        if (hit) return {script::Value::fromObject(object.handle())};
    }
    return {};
}

Extent2D InterfaceScene::imageSize(const AssetPath& path) const noexcept
{
    const auto size = loaded_.artwork.imageSizes.find(path);
    return size != loaded_.artwork.imageSizes.end() ? size->second : Extent2D{};
}

Status InterfaceScene::draw(Renderer2D& renderer, std::span<ItemInstance* const> items, const room::FontLookup& fonts,
                            DynamicTextureCache* dynamic) const
{
    if (!textures_) return makeError(ErrorCode::InvalidState, concat("interface textures not prepared for '", id(), "'"));
    for (const auto& entry : sceneOrder(items)) {
        const room::Appearance& appearance = appearanceOf(entry, items);
        if (entry.kind == room::RoomDrawKind::Item) {
            const auto& item = *items[entry.index];
            if (!item.texture && !item.textures) {
                return makeError(ErrorCode::InvalidState, concat("item texture not prepared for '", item.resource->id, "'"));
            }
            const auto shown = item.sprite();
            if (appearance.opacity <= 0.0f || !shown) continue;
            const room::RoomSprite placed = screenSprite(*shown);
            Sprite drawn;
            if (item.isAnimated()) {
                drawn = room::makeSprite(placed, *item.textures, 0, nullptr); // The frame's page and rectangle.
            } else {
                drawn.texture = item.texture.get();
                drawn.destination = placed.destination;
            }
            drawn.tint = room::tintColor(appearance.tint, appearance.opacity);
            renderer.drawSprite(drawn);
        } else if (entry.kind == room::RoomDrawKind::Object && objects_[entry.index].showsText()) {
            const room::RoomObject& object = objects_[entry.index];
            const TextBlock* block = object.textBlock(textMetrics_);
            const room::TextAppearance* text = object.text();
            const auto bounds = textScreenBounds(object);
            Font* font = fonts && text != nullptr ? fonts(text->font) : nullptr;
            if (block == nullptr || text == nullptr || !bounds || font == nullptr || appearance.opacity <= 0.0f) continue;
            const TextPaint paint = room::textPaint(*text, 0, appearance.tint, appearance.opacity);
            const bool scaled = appearance.scale.x != 1.0f || appearance.scale.y != 1.0f;
            if (appearance.rotation == 0.0f && !scaled) {
                drawTextBlock(renderer, *font, *block, {bounds->x, bounds->y}, paint);
                continue;
            }
            // Text turns and scales through the view: the layout's glyphs (font size, wrapping)
            // stay as they are.
            const Transform2D saved = renderer.view();
            const Vec2 origin = hitAreaOrigin(object);
            renderer.setView(saved * room::rotationAbout(origin, appearance.rotation) * Transform2D::translation(origin) *
                             Transform2D::scaling(appearance.scale.x, appearance.scale.y) * Transform2D::translation(-origin));
            drawTextBlock(renderer, *font, *block, {bounds->x, bounds->y}, paint);
            renderer.setView(saved);
        } else if (const auto frame = sprite(entry)) {
            if (auto status = room::prepareDynamicSprite(*frame, dynamic); !status) return status;
            if (appearance.opacity <= 0.0f) continue;
            Sprite drawn = room::makeSprite(screenSprite(*frame), *textures_, 0, dynamic);
            room::applyAppearance(drawn, screenAnchor(entry), appearance.rotation, appearance.tint, appearance.opacity);
            renderer.drawSprite(drawn);
        }
    }
    return {};
}

InterfaceScene* AdventureContext::findInterface(std::string_view id) const noexcept
{
    if (interfaces_ == nullptr) return nullptr;
    for (const auto& scene : *interfaces_) {
        if (scene->id() == id) return scene.get();
    }
    return nullptr;
}

Result<InterfaceScene*> AdventureContext::resolveInterface(const script::Value& reference) const
{
    if (!reference.is(script::ScriptType::Interface) || reference.asReference().isNull()) {
        return makeError(ErrorCode::InvalidArgument, "the interface reference is null or invalid");
    }
    if (interfaces_ != nullptr) {
        for (const auto& scene : *interfaces_) {
            if (scene->handle() == reference.asReference()) return scene.get();
        }
    }
    return makeError(ErrorCode::NotFound, "the interface reference has expired");
}

void AdventureContext::setInterfaces(const std::vector<std::unique_ptr<InterfaceScene>>* scenes)
{
    if (interfaces_ != nullptr) {
        for (const auto& scene : *interfaces_) scene->setEventListener(nullptr);
    }
    interfaces_ = scenes;
    if (interfaces_ != nullptr) {
        for (const auto& scene : *interfaces_) scene->setEventListener(this);
    }
}

bool AdventureContext::isPersistentOwner(script::ExecutionOwner owner) const noexcept
{
    if (owner == sessionOwner_) return true;
    if (interfaces_ != nullptr) {
        for (const auto& scene : *interfaces_) {
            if (scene->owner() == owner) return true;
        }
    }
    return false;
}

void AdventureContext::forgetScene(InterfaceScene& scene, std::string_view reason)
{
    scene.stopFade(reason, recorded_);
    const std::vector<script::ObjectRef> handles = scene.handles();
    const auto ofScene = [&handles](script::ObjectRef handle) { return std::ranges::find(handles, handle) != handles.end(); };
    endSpeechWhere([&](const SpeechLine& line) { return ofScene(line.speaker); }, false, reason);
    std::erase_if(speechOverrides_, [&](const auto& entry) { return ofScene(script::ObjectRef{entry.first}); });
    if (audio_ != nullptr) {
        audio_->stopOwned([owner = scene.owner()](script::ExecutionOwner o) { return o == owner; }, reason, recorded_);
    }
    for (auto it = playbacks_.begin(); it != playbacks_.end();) {
        if (!ofScene(it->entity)) {
            ++it;
            continue;
        }
        it->token->recordCancelled(std::string(reason));
        recorded_.push_back(std::move(it->token));
        it = playbacks_.erase(it);
    }
    // The scene's, its children's, and the positions of the items placed in it (they go back to
    // the origin when the scene detaches them).
    cancelPropertyOperationsWhere([&](const PropertyOperation& operation) {
        const script::ObjectRef target = operation.target.asReference();
        if (ofScene(target)) return true;
        if (operation.property != AnimatedProperty::Position || !operation.target.is(script::ScriptType::Item)) return false;
        const ItemInstance* item = inventory_ != nullptr ? inventory_->find(target) : nullptr;
        return item != nullptr && item->scene == scene.handle();
    }, reason);
    if (inventory_ != nullptr) inventory_->detachScene(scene.handle());
}

void AdventureContext::addInterfaceNatives(std::unordered_map<std::string, script::NativeImplementation>& natives)
{
    using script::NativeContext;
    using script::NativeResult;
    using script::Value;
    using Arguments = std::span<const Value>;
    // load_interface(id): the interface, loaded and initialised now if it was not loaded.
    natives["load_interface"] = [this](NativeContext&, Arguments args) {
        if (!loadInterface_) return NativeResult::error("no game session is running");
        auto scene = loadInterface_(args[0].asString());
        if (!scene) return NativeResult::error(scene.error().message);
        return NativeResult::returnValue(Value::fromInterface(*scene));
    };
    // unload_interface(scene): waits until the interface is destroyed (between script updates).
    // A caller that belongs to that interface ends with it.
    natives["unload_interface"] = [this](NativeContext&, Arguments args) {
        if (!unloadInterface_) return NativeResult::error("no game session is running");
        if (args[0].asReference().isNull()) return NativeResult::error("the interface reference is null");
        auto token = unloadInterface_(args[0].asReference());
        if (!token) return NativeResult::error(token.error().message);
        if (!*token) return NativeResult::returnValue(); // Not loaded: nothing to do.
        return NativeResult::await(std::move(*token), false);
    };
    natives["get_interface"] = [this](NativeContext&, Arguments args) {
        if (args[0].is(script::ScriptType::Item)) {
            const auto item = resolveItem(args[0]);
            if (!item) return NativeResult::error(item.error().message);
            return NativeResult::returnValue(Value::fromInterface((*item)->scene));
        }
        const auto* scene = findInterface(args[0].asString());
        return NativeResult::returnValue(Value::fromInterface(scene != nullptr ? scene->handle() : script::ObjectRef{}));
    };
    natives["get_interface_object"] = [this](NativeContext&, Arguments args) {
        auto scene = resolveInterface(args[0]);
        if (!scene) return NativeResult::error(scene.error().message);
        const auto* object = (*scene)->object(args[1].asString());
        return NativeResult::returnValue(Value::fromObject(object != nullptr ? object->handle() : script::ObjectRef{}));
    };
    natives["get_interface_layer"] = [this](NativeContext&, Arguments args) {
        auto scene = resolveInterface(args[0]);
        if (!scene) return NativeResult::error(scene.error().message);
        const auto* layer = (*scene)->layer(args[1].asString());
        return NativeResult::returnValue(Value::fromLayer(layer != nullptr ? layer->handle() : script::ObjectRef{}));
    };
    natives["is_modal"] = [this](NativeContext&, Arguments args) {
        const auto scene = resolveInterface(args[0]);
        if (!scene) return NativeResult::error(scene.error().message);
        return NativeResult::returnValue(Value::fromBool((*scene)->modal()));
    };
    natives["set_modal"] = [this](NativeContext&, Arguments args) {
        const auto scene = resolveInterface(args[0]);
        if (!scene) return NativeResult::error(scene.error().message);
        (*scene)->setModal(args[1].asBool());
        return NativeResult::returnValue();
    };
    natives["get_order"] = [this](NativeContext&, Arguments args) {
        const auto scene = resolveInterface(args[0]);
        if (!scene) return NativeResult::error(scene.error().message);
        return NativeResult::returnValue(Value::fromInt((*scene)->order()));
    };
    natives["set_order"] = [this](NativeContext&, Arguments args) {
        const auto scene = resolveInterface(args[0]);
        if (!scene) return NativeResult::error(scene.error().message);
        (*scene)->setOrder(args[1].asInt());
        return NativeResult::returnValue();
    };
}

InterfaceScene::State InterfaceScene::captureState() const
{
    return {position_, visible_, modal_, order_, pauseable_, opacity_, fadeTarget_, fadeRate_, fadeToken_};
}

Status InterfaceScene::restoreState(State state)
{
    const auto unit = [](float value) { return std::isfinite(value) && value >= 0.0f && value <= 1.0f; };
    if (!unit(state.opacity) || !unit(state.fadeTarget) || !std::isfinite(state.fadeRate) || state.fadeRate < 0.0) {
        return makeError(ErrorCode::InvalidData, concat("interface '", id(), "': invalid fade"));
    }
    if (auto status = setPosition(state.position); !status) return status;
    visible_ = state.visible;
    modal_ = state.modal;
    order_ = state.order;
    pauseable_ = state.pauseable;
    opacity_ = state.opacity;
    fadeTarget_ = state.fadeTarget;
    fadeRate_ = state.fadeRate;
    fadeToken_ = std::move(state.fadeToken);
    lifecycle_ = Lifecycle::Ready;
    return {};
}

} // namespace schuimm::adventure
