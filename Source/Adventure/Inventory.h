#pragma once

#include "Adventure/ItemResource.h"
#include "GraphicsResources/TextureCache.h"
#include "Room/AlphaMask.h"
#include "Room/EntityAppearance.h"
#include "Room/RoomDrawList.h"
#include "Script/Runtime/ScriptHost.h"

#include <memory>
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
    room::Appearance appearance{}; // Opacity and tint only: items are not projected, turned or flipped.
    script::ObjectRef scene{};
    const std::shared_ptr<const room::AlphaMask> mask{};
    TextureCache::Handle texture{};

    [[nodiscard]] room::RoomSprite sprite() const;
    [[nodiscard]] Status prepareTexture(TextureCache& textures);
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

    [[nodiscard]] Result<script::DispatchResult> dispatch(const ItemInstance& item, std::string_view event,
                                                          std::vector<script::Value> arguments = {},
                                                          script::CompletionRef completion = {});

private:
    script::ScriptHost& host_;
    script::ExecutionOwner owner_;
    std::vector<ItemInstance> items_;
    std::vector<script::ObjectRef> contents_;
    bool changed_ = false;
};

} // namespace schuimm::adventure
