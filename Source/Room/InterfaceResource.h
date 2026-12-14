#pragma once

#include "Core/Common/Error.h"
#include "Resource/AssetLocator.h"
#include "Room/RoomResource.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace schuimm::script { struct Module; }

namespace schuimm::room {

struct InterfaceResource {
    std::string id;
    std::optional<AssetPath> script;
    Vec2 position{};
    bool visible = false;
    bool modal = false;
    // Loaded when the game starts and kept across room changes (until unloaded); otherwise loaded
    // with load_interface() and destroyed when the room changes.
    bool persistent = false;
    std::int64_t order = 0; // Stacking among interfaces: higher is in front.
    bool pauseable = true; // Whether the interface freezes while the game is paused.
    std::vector<SceneryLayerDefinition> layers;
    std::vector<RoomObjectDefinition> objects;

    friend bool operator==(const InterfaceResource&, const InterfaceResource&) = default;
};

// Parses and validates an interface resource (*.interface.json); errors "<sourceName>: <field>: ...".
[[nodiscard]] Result<InterfaceResource> decodeInterfaceResource(std::span<const std::byte> data, std::string_view sourceName);
// Reads `path` (at most 16 MiB) and decodes it.
[[nodiscard]] Result<InterfaceResource> loadInterfaceResource(const AssetLocator& locator, const AssetPath& path);

[[nodiscard]] Status validateInterfaceScript(const InterfaceResource& scene, const script::Module& program);

} // namespace schuimm::room
