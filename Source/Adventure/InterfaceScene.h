#pragma once

#include "Room/RoomInstance.h"
#include "RoomGraphics/RoomRenderer.h"
#include "RoomGraphics/RoomTextures.h"

namespace schuimm::adventure {

struct ItemInstance;

class InterfaceScene {
public:
    [[nodiscard]] static Result<std::unique_ptr<InterfaceScene>> create(
        room::LoadedInterface loaded, script::ScriptHost& host, script::ExecutionOwner owner,
        const std::shared_ptr<script::GlobalState>& globals, bool pixelPerfect = false);
    ~InterfaceScene();
    InterfaceScene(const InterfaceScene&) = delete;
    InterfaceScene& operator=(const InterfaceScene&) = delete;

    [[nodiscard]] const std::string& id() const noexcept { return loaded_.resource->id; }
    [[nodiscard]] bool persistent() const noexcept { return loaded_.resource->persistent; }
    // The execution owner of the scene's coroutines (its handlers and what they spawn): cancelled
    // when the scene is unloaded.
    [[nodiscard]] script::ExecutionOwner owner() const noexcept { return owner_; }
    // Where the scene is in its lifecycle (Adventure.md, "Interface lifecycle"), kept by the
    // adventure runtime: created and waiting for its init(), running init(), initialised, or
    // running exit() before it is destroyed. load_interface() returns only Ready scenes.
    enum class Lifecycle : std::uint8_t { AwaitingInit, Initializing, Ready, Exiting };
    [[nodiscard]] Lifecycle lifecycle() const noexcept { return lifecycle_; }
    void setLifecycle(Lifecycle lifecycle) noexcept { lifecycle_ = lifecycle; }
    // The scene's own handle and those of its layers and objects.
    [[nodiscard]] std::vector<script::ObjectRef> handles() const;
    [[nodiscard]] script::ObjectRef handle() const noexcept { return handle_; }
    [[nodiscard]] Vec2 position() const noexcept { return position_; }
    [[nodiscard]] Status setPosition(Vec2 position);
    [[nodiscard]] bool visible() const noexcept { return visible_; }
    void setVisible(bool visible) noexcept { visible_ = visible; }

    // Interface fades (Adventure.md, "Interface fades"): the opacity of the whole scene, 0 to 1.
    // fade(true) shows a hidden scene from 0 and goes to 1; fade(false) goes to 0 and then hides
    // it. A new fade replaces the one in progress from where it is (its waiter is cancelled into
    // `recorded`). The completion token, or null when there is nothing to wait for.
    [[nodiscard]] float opacity() const noexcept { return opacity_; }
    [[nodiscard]] script::CompletionRef fade(bool in, double seconds, std::vector<script::CompletionRef>& recorded);
    // Ends a fade in progress (its waiter cancelled with `reason`) and restores full opacity.
    void stopFade(std::string_view reason, std::vector<script::CompletionRef>& recorded);
    void updateFade(double deltaSeconds, std::vector<script::CompletionRef>& recorded);
    [[nodiscard]] bool modal() const noexcept { return modal_; }
    void setModal(bool modal) noexcept { modal_ = modal; }
    // Stacking among interfaces ("order"): higher is drawn in front and picked first.
    [[nodiscard]] std::int64_t order() const noexcept { return order_; }
    void setOrder(std::int64_t order) noexcept { order_ = order; }
    // Pausing: the scene's pauseability (the resource's, replaced by set_pauseable); an object
    // inherits it unless it has its own. The scene's coroutines carry its handle as pause key.
    [[nodiscard]] bool pauseable() const noexcept { return pauseable_; }
    void setPauseable(bool pauseable) noexcept { pauseable_ = pauseable; }
    [[nodiscard]] bool isPauseable(const room::RoomObject& object) const noexcept
    {
        return object.pauseable().value_or(pauseable_);
    }
    [[nodiscard]] bool isPauseable(const room::SceneryLayer& layer) const noexcept
    {
        return layer.pauseable().value_or(pauseable_);
    }
    // Layers in resource order.
    [[nodiscard]] std::span<const room::SceneryLayer> layers() const noexcept { return layers_; }
    [[nodiscard]] std::span<room::SceneryLayer> layers() noexcept { return layers_; }
    [[nodiscard]] room::SceneryLayer* layer(std::string_view id) noexcept;
    [[nodiscard]] room::SceneryLayer* layer(script::ObjectRef handle) noexcept;
    // Objects in resource order.
    [[nodiscard]] std::span<const room::RoomObject> objects() const noexcept { return objects_; }
    [[nodiscard]] std::span<room::RoomObject> objects() noexcept { return objects_; }
    // The interface's own behaviour instance (null without an "interface:" declaration).
    [[nodiscard]] const std::shared_ptr<script::BehaviourInstance>& script() const noexcept { return script_; }

    // Session snapshots (Snapshots.md): the scene's own state, without its objects.
    struct State {
        Vec2 position;
        bool visible = true;
        bool modal = false;
        std::int64_t order = 0;
        bool pauseable = true;
        float opacity = 1.0f;
        float fadeTarget = 1.0f;
        double fadeRate = 0.0;
        script::CompletionRef fadeToken;
    };
    [[nodiscard]] State captureState() const;
    // Applies a captured state (checked first: nothing changes on failure); the scene is Ready.
    [[nodiscard]] Status restoreState(State state);

    [[nodiscard]] room::RoomObject* object(std::string_view id) noexcept;
    [[nodiscard]] room::RoomObject* object(script::ObjectRef handle) noexcept;
    [[nodiscard]] std::shared_ptr<script::BehaviourInstance> behaviour(const room::RoomObject* object) const;
    [[nodiscard]] Result<script::DispatchResult> dispatch(const room::RoomObject* object, std::string_view event,
                                                          std::vector<script::Value> arguments = {},
                                                          script::CompletionRef completion = {});
    // Runs the "interface:" handler `event` (init, exit) to completion now, without suspending.
    [[nodiscard]] Result<script::InvokeResult> invoke(std::string_view event);
    void setEventListener(room::RoomEventListener* listener) noexcept { events_.listener = listener; }
    // The fonts its text objects are laid out with (as RoomInstance::setTextMetrics).
    void setTextMetrics(room::TextMetricsProvider* fonts) noexcept { textMetrics_ = fonts; }
    [[nodiscard]] room::TextMetricsProvider* textMetrics() const noexcept { return textMetrics_; }
    // A text object's rectangle on the virtual screen (alignment, outline and pixel snapping
    // applied), as it is drawn and picked; nullopt without text or fonts.
    [[nodiscard]] std::optional<RectF> textScreenBounds(const room::RoomObject& object) const;
    // The same, scaled about the object's anchor by its manual scale (picking, bounds).
    [[nodiscard]] std::optional<RectF> scaledTextScreenBounds(const room::RoomObject& object) const;
    // Virtual-screen geometry (pixel snapping applied): a local point, the rectangle an object's
    // sprite, frame or text covers (nullopt without artwork), and a presented item's rectangle.
    [[nodiscard]] Vec2 toScreen(Vec2 local) const noexcept { return screenPosition(local); }
    [[nodiscard]] std::optional<RectF> artworkScreenBounds(const room::RoomObject& object) const;
    [[nodiscard]] RectF itemScreenBounds(const ItemInstance& item) const;
    // The ids of the fonts its text objects use that `known` rejects (empty if all are known).
    [[nodiscard]] std::vector<std::string> unknownFonts(const std::function<bool(std::string_view)>& known) const;
    // Advances its objects' and layers' animations; while `gamePaused` the pauseable ones are frozen.
    void update(double seconds, bool gamePaused = false);

    struct PickResult {
        script::Value target = script::Value::fromObject({});
        bool blocked = false;
    };
    [[nodiscard]] PickResult pick(Vec2 screenPosition, std::span<ItemInstance* const> items = {}) const;
    [[nodiscard]] Extent2D imageSize(const AssetPath& path) const noexcept;
    // The sizes of the scene's images (RoomObject::sprite).
    [[nodiscard]] const std::map<AssetPath, Extent2D>& imageSizes() const noexcept { return loaded_.artwork.imageSizes; }

    [[nodiscard]] Status prepareTextures(TextureCache& textures);
    // Objects showing a run-time image (set_image) need `dynamic`.
    [[nodiscard]] Status draw(Renderer2D& renderer, std::span<ItemInstance* const> items, const room::FontLookup& fonts = {},
                              DynamicTextureCache* dynamic = nullptr) const;

private:
    [[nodiscard]] std::vector<room::ScenePlacement> sceneOrder(std::span<ItemInstance* const> items) const;
    // What a layer or object shows, its manual flips applied (mirrored around its position).
    [[nodiscard]] std::optional<room::RoomSprite> sprite(const room::ScenePlacement& entry) const;
    [[nodiscard]] std::optional<room::RoomSprite> objectSprite(const room::RoomObject& object) const;
    // A layer's or object's position on the screen, snapped like the artwork it shows: the centre
    // its rotation turns around.
    [[nodiscard]] Vec2 anchorOnScreen(Vec2 local, const std::optional<room::RoomSprite>& shown) const;
    [[nodiscard]] Vec2 screenAnchor(const room::ScenePlacement& entry) const;
    [[nodiscard]] const room::Appearance& appearanceOf(const room::ScenePlacement& entry,
                                                      std::span<ItemInstance* const> items) const noexcept;
    [[nodiscard]] Vec2 screenPosition(Vec2 local) const noexcept;
    [[nodiscard]] room::RoomSprite screenSprite(room::RoomSprite frame) const;
    [[nodiscard]] Vec2 hitAreaOrigin(const room::RoomObject& object) const;
    InterfaceScene(room::LoadedInterface loaded, script::ScriptHost& host, script::ExecutionOwner owner, bool pixelPerfect);

    room::LoadedInterface loaded_;
    script::ScriptHost& host_;
    script::ExecutionOwner owner_;
    Lifecycle lifecycle_ = Lifecycle::AwaitingInit;
    script::ObjectRef handle_;
    Vec2 position_;
    bool visible_;
    bool modal_;
    const bool pixelPerfect_;
    std::int64_t order_;
    bool pauseable_;
    float opacity_ = 1.0f;
    float fadeTarget_ = 1.0f;
    double fadeRate_ = 0.0;
    script::CompletionRef fadeToken_;
    room::RoomEventSink events_;
    std::vector<room::SceneryLayer> layers_;
    std::vector<room::RoomObject> objects_;
    std::vector<std::shared_ptr<script::BehaviourInstance>> objectScripts_;
    std::shared_ptr<script::BehaviourInstance> script_;
    std::optional<room::RoomTextures> textures_;
    room::TextMetricsProvider* textMetrics_ = nullptr;
};

} // namespace schuimm::adventure
