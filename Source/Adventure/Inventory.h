#pragma once

#include "Adventure/ItemResource.h"
#include "GraphicsResources/TextureCache.h"
#include "Room/AlphaMask.h"
#include "Room/ArtworkAnimation.h"
#include "Room/EntityAppearance.h"
#include "Room/RoomDrawList.h"
#include "Room/RoomEvents.h"
#include "RoomGraphics/RoomTextures.h"
#include "Script/Runtime/ScriptHost.h"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace schuimm::room { class RoomLibrary; }

namespace schuimm::adventure {

struct ItemInstance {
    const std::shared_ptr<const ItemResource> resource;
    const script::ObjectRef handle;
    const std::shared_ptr<script::BehaviourInstance> behaviour;
    std::string name;
    bool visible = true;
    bool interactive = true;
    bool pauseable = true; // The resource's, replaced by set_pauseable.
    Vec2 position{};
    room::Appearance appearance{}; // Opacity, tint and scale: items are not projected, turned or flipped.
    script::ObjectRef scene{};
    const std::shared_ptr<const room::AlphaMask> mask{}; // A static item's.
    TextureCache::Handle texture{};                      // A static item's.
    // An animated item's playback (ArtworkAnimation.h; static: not animated), the alpha mask of
    // every image its frames use, and their textures once prepared.
    room::ArtworkAnimation animation{};
    std::map<AssetPath, std::shared_ptr<const room::AlphaMask>> masks{};
    std::shared_ptr<const room::RoomTextures> textures{};

    [[nodiscard]] bool isAnimated() const noexcept { return resource->animations != nullptr; }
    // The artwork shown, placed with its hotspot on `position`: the sprite, or the current
    // frame with its pivot as the hotspot (nothing when no channel shows a frame).
    [[nodiscard]] std::optional<room::RoomSprite> sprite() const { return spriteAt(position); }
    [[nodiscard]] std::optional<room::RoomSprite> spriteAt(Vec2 hotspotPosition) const;
    // Whether `sprite` (this item's, mapped as drawn) covers `point` with an opaque pixel.
    [[nodiscard]] bool covers(const room::RoomSprite& sprite, Vec2 point) const;
    // The texture of a static item, or the textures of every frame of an animated one.
    [[nodiscard]] Status prepareTexture(TextureCache& textures);
    // The texture `sprite` (this item's) is drawn from; nullptr until prepared.
    [[nodiscard]] const Texture* textureOf(const room::RoomSprite& sprite) const;
};

class Inventory {
public:
    Inventory(script::ScriptHost& host, script::ExecutionOwner owner) : host_(host), owner_(owner) {}
    [[nodiscard]] Status initialize(std::span<const std::shared_ptr<const ItemResource>> resources,
                                    const std::shared_ptr<script::GlobalState>& globals, room::RoomLibrary& assets);
    [[nodiscard]] ItemInstance* find(std::string_view id) noexcept;
    [[nodiscard]] ItemInstance* find(script::ObjectRef handle) noexcept;
    [[nodiscard]] Result<ItemInstance*> resolve(const script::Value& item);

    [[nodiscard]] bool contains(script::ObjectRef handle) const noexcept;
    void add(script::ObjectRef handle);
    void remove(script::ObjectRef handle);
    [[nodiscard]] std::span<const script::ObjectRef> contents() const noexcept { return contents_; }
    [[nodiscard]] Status replace(std::span<const script::Value> items);
    void setName(ItemInstance& item, std::string_view name);
    [[nodiscard]] bool takeChange() noexcept;
    // Session snapshots: every item of the game (declaration order), and restoring the
    // possessed items and the pending change without notifying anyone.
    [[nodiscard]] std::span<ItemInstance> items() noexcept { return items_; }
    [[nodiscard]] std::span<const ItemInstance> items() const noexcept { return items_; }
    [[nodiscard]] bool changePending() const noexcept { return changed_; }
    void restoreContents(std::vector<script::ObjectRef> contents, bool changed)
    {
        contents_ = std::move(contents);
        changed_ = changed;
    }
    [[nodiscard]] std::vector<ItemInstance*> presentedItems(script::ObjectRef scene);
    // The scene `scene` is gone: its items are placed nowhere, back at their default position
    // and visible (their logical state, possession and order stay).
    void detachScene(script::ObjectRef scene) noexcept;

    // Animated items: where the ends and events of their playbacks are reported (the session's
    // AdventureContext), and the reporter of one item's.
    void setEventListener(room::RoomEventListener* listener) noexcept { events_.listener = listener; }
    [[nodiscard]] room::PlaybackReporter reporter(const ItemInstance& item) const noexcept
    {
        return {item.handle, &events_, false};
    }
    // Advances every animated item's playback once per update, possessed or not, shown or not;
    // `frozen` says which ones the game's pause holds (Adventure.md, "Animated items").
    void updateAnimations(std::uint64_t flicks, const std::function<bool(const ItemInstance&)>& frozen) noexcept;

    [[nodiscard]] Result<script::DispatchResult> dispatch(const ItemInstance& item, std::string_view event,
                                                          std::vector<script::Value> arguments = {},
                                                          script::CompletionRef completion = {});

private:
    script::ScriptHost& host_;
    script::ExecutionOwner owner_;
    std::vector<ItemInstance> items_;
    std::vector<script::ObjectRef> contents_;
    bool changed_ = false;
    room::RoomEventSink events_;
};

} // namespace schuimm::adventure
