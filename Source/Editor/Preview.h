#pragma once
#include "Editor/Visual.h"
#include "Room/RoomResource.h"
#include "Room/RoomDrawList.h"
#include "Room/TextAppearance.h"
#include "Room/ActorLibrary.h"
#include "Resource/Json/JsonDecoder.h"

namespace schuimm::editor::visual {
// Invalidation follows asset inputs, independent of validation and UI refreshes.
using Inputs = std::map<std::string,std::uint64_t>;
Inputs previewInputs(const Session& owner, const std::string& path);
struct Playback;
struct Appearance {
    std::shared_ptr<Playback> player;
    std::vector<room::RoomSprite> parts;
    std::optional<room::TextAppearance> text;
    std::optional<TextBlock> block;
    std::string font;
    int pixels = 0;
    Keys animations;
};
struct PreviewResources {
    explicit PreviewResources(const Session& session,bool forInterface=false);
    bool forInterface=false;
    Status resolve(Element& e, const json::Json& entry);
    Result<room::RoomResource> decode(const std::string& collection, const json::Json& entry) const;
    Result<AssetLocator> locator;
    std::unique_ptr<room::ActorLibrary> library;
    std::map<std::string,std::pair<std::string,int>> fonts;
};
void advance(Element& e, double seconds);
Status restart(Element& e, std::string animation = {}, std::string facing = {});
} // namespace schuimm::editor::visual
