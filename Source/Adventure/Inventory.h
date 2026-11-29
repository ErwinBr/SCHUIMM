#pragma once

#include "Adventure/ItemResource.h"
#include "Script/Runtime/ScriptHost.h"

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace schuimm::adventure {

struct ItemInstance {
    const std::shared_ptr<const ItemResource> resource;
    const script::ObjectRef handle;
    const std::shared_ptr<script::BehaviourInstance> behaviour;
    std::string name;
    bool visible = true;
    bool interactive = true;
};

class Inventory {
public:
    Inventory(script::ScriptHost& host, script::ExecutionOwner owner) : host_(host), owner_(owner) {}
    [[nodiscard]] Status initialize(std::span<const std::shared_ptr<const ItemResource>> resources,
                                    const std::shared_ptr<script::GlobalState>& globals);
    [[nodiscard]] ItemInstance* find(std::string_view id) noexcept;
    [[nodiscard]] ItemInstance* find(script::ObjectRef handle) noexcept;
    [[nodiscard]] Result<ItemInstance*> resolve(const script::Value& item);

    [[nodiscard]] bool contains(script::ObjectRef handle) const noexcept;
    void add(script::ObjectRef handle);
    void remove(script::ObjectRef handle);
    [[nodiscard]] std::span<const script::ObjectRef> contents() const noexcept { return contents_; }
    [[nodiscard]] Status replace(std::span<const script::Value> items);

    [[nodiscard]] Result<script::DispatchResult> dispatch(const ItemInstance& item, std::string_view event,
                                                          std::vector<script::Value> arguments = {},
                                                          script::CompletionRef completion = {});

private:
    script::ScriptHost& host_;
    script::ExecutionOwner owner_;
    std::vector<ItemInstance> items_;
    std::vector<script::ObjectRef> contents_;
};

} // namespace schuimm::adventure
