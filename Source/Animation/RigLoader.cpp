#include "Animation/RigLoader.h"

#include "Resource/ResourceName.h"
#include "Animation/NodeValueDecoder.h"
#include "Animation/SpriteReferenceDecoder.h"
#include "Core/Common/StringBuilder.h"
#include "Resource/Json/JsonDecoder.h"

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace schuimm::animation {

namespace {

using json::element;
using json::Json;
using json::member;

constexpr std::uint64_t maxRigFileBytes = 16u << 20;

constexpr NodeProperty restProperties[] = {
    NodeProperty::Position, NodeProperty::Rotation, NodeProperty::Scale,  NodeProperty::Opacity,
    NodeProperty::Tint,     NodeProperty::Visible,  NodeProperty::FlipX,  NodeProperty::FlipY,
    NodeProperty::DrawOrder,
};

class Decoder : public json::Decoder {
public:
    Decoder(std::string_view source, const ImageSizeFunction& imageSize, const SpriteSheetFunction& spriteSheet)
        : json::Decoder(source)
        , sprites_(*this, imageSize, spriteSheet)
    {
    }

    Result<Rig> decodeRoot(const Json& root)
    {
        int version = 0;
        SCHUIMM_JSON_TRY(readVersion(root, "rig", 1, rigVersion, version));
        SCHUIMM_JSON_TRY(onlyKnown(root, "", {"version", "spritesheets", "nodes"}));
        if (const Json* sheets = optional(root, "spritesheets")) {
            SCHUIMM_JSON_TRY(sprites_.readSpriteSheets(*sheets, "spritesheets"));
        }
        const Json* nodes = nullptr;
        SCHUIMM_JSON_TRY(required(root, "", "nodes", nodes));
        SCHUIMM_JSON_TRY(readArray(*nodes, "nodes"));
        if (nodes->empty()) return fail("nodes", "a rig needs at least one node");
        if (nodes->size() > maxRigNodes) {
            return fail("nodes", concat("a rig has at most ", maxRigNodes, " nodes, found ", nodes->size()));
        }

        Rig rig;
        std::map<std::string, std::size_t, std::less<>> byName;
        std::vector<std::optional<std::string>> parents;
        for (std::size_t i = 0; i < nodes->size(); ++i) {
            const std::string path = element("nodes", i);
            const Json& value = (*nodes)[i];
            SCHUIMM_JSON_TRY(readJsonObject(value, path));
            SCHUIMM_JSON_TRY(onlyKnown(value, path, {"name", "parent", "sprite", "position", "rotation", "scale",
                                                     "opacity", "tint", "visible", "flip_x", "flip_y", "draw_order"}));
            RigNode node;
            const Json* field = nullptr;
            SCHUIMM_JSON_TRY(required(value, path, "name", field));
            SCHUIMM_JSON_TRY(readIdentifier(*field, member(path, "name"), node.name));
            if (const auto existing = byName.find(node.name); existing != byName.end()) {
                return fail(member(path, "name"), concat("duplicate node name '", node.name, "' (first declared by ",
                                                         element("nodes", existing->second), ")"));
            }
            byName.emplace(node.name, i);
            std::optional<std::string> parent;
            if (const Json* parentValue = optional(value, "parent")) {
                std::string name;
                SCHUIMM_JSON_TRY(readIdentifier(*parentValue, member(path, "parent"), name));
                parent = std::move(name);
            }
            parents.push_back(std::move(parent));
            if (const Json* sprite = optional(value, "sprite")) {
                auto definition = sprites_.readSprite(*sprite, member(path, "sprite"), "a sprite", {});
                if (!definition) return std::unexpected(definition.error());
                node.restSprite = std::move(*definition);
            }
            for (const NodeProperty property : restProperties) {
                const char* key = nodePropertyName(property);
                if (const Json* field2 = optional(value, key)) {
                    KeyValue read;
                    SCHUIMM_JSON_TRY(readNodeValue(*this, property, *field2, member(path, key), read));
                    applyNodeValue(property, read, node.rest);
                }
            }
            rig.nodes.push_back(std::move(node));
        }

        // Parents by name, then depths: a cycle or a chain beyond the depth limit is an error.
        for (std::size_t i = 0; i < rig.nodes.size(); ++i) {
            if (!parents[i]) continue;
            const std::string path = member(element("nodes", i), "parent");
            const auto found = byName.find(*parents[i]);
            if (found == byName.end()) return fail(path, concat("unknown node '", *parents[i], "'"));
            if (found->second == i) return fail(path, concat("node '", rig.nodes[i].name, "' cannot be its own parent"));
            rig.nodes[i].parent = found->second;
        }
        // A cycle: walking up from one of its nodes comes back to that node (a node that only
        // leads into a cycle is reported through the cycle's own nodes).
        for (std::size_t i = 0; i < rig.nodes.size(); ++i) {
            std::size_t steps = 0;
            auto parent = rig.nodes[i].parent;
            while (parent && *parent != i && steps <= rig.nodes.size()) {
                parent = rig.nodes[*parent].parent;
                ++steps;
            }
            if (!parent || *parent != i) continue;
            std::string chain = rig.nodes[i].name;
            for (auto p = rig.nodes[i].parent; p && *p != i; p = rig.nodes[*p].parent) {
                chain += concat(" -> ", rig.nodes[*p].name);
            }
            chain += concat(" -> ", rig.nodes[i].name);
            return fail(member(element("nodes", i), "parent"), concat("the parents form a cycle (", chain, ")"));
        }
        for (std::size_t i = 0; i < rig.nodes.size(); ++i) {
            std::size_t depth = 1;
            for (auto parent = rig.nodes[i].parent; parent; parent = rig.nodes[*parent].parent) ++depth;
            if (depth > maxRigDepth) {
                return fail(member(element("nodes", i), "parent"),
                            concat("node '", rig.nodes[i].name, "' is ", depth, " levels deep (a rig's hierarchy has at most ",
                                   maxRigDepth, " levels)"));
            }
            rig.nodes[i].depth = depth;
        }
        rig.evaluationOrder.resize(rig.nodes.size());
        for (std::size_t i = 0; i < rig.nodes.size(); ++i) rig.evaluationOrder[i] = i;
        std::stable_sort(rig.evaluationOrder.begin(), rig.evaluationOrder.end(),
                         [&rig](std::size_t a, std::size_t b) { return rig.nodes[a].depth < rig.nodes[b].depth; });
        rig.spriteSheets = sprites_.spriteSheets();
        rig.images = sprites_.images();
        return rig;
    }

private:
    SpriteReferenceDecoder sprites_;
};

} // namespace

Result<Rig> decodeRig(std::span<const std::byte> data, std::string_view sourceName, const ImageSizeFunction& imageSize,
                      const SpriteSheetFunction& spriteSheet)
{
    if (!hasResourceSuffix(sourceName, ".rig.json"))
        return makeError(ErrorCode::InvalidData, std::string(sourceName) + ": expected a .rig.json filename");
    Decoder decoder(sourceName, imageSize, spriteSheet);
    return json::decodeDocument<Rig>(decoder, data, [&decoder](const Json& root) { return decoder.decodeRoot(root); });
}

Result<Rig> loadRig(const AssetLocator& locator, const AssetPath& asset, ResourceCache<ImageInfo>& images,
                    const SpriteSheetFunction& spriteSheet)
{
    auto bytes = locator.readBytes(asset, maxRigFileBytes);
    if (!bytes) return std::unexpected(bytes.error());
    const ImageSizeFunction imageSize = [&images](const AssetPath& image) -> Result<Extent2D> {
        auto info = images.load(ResourceId<ImageInfo>(image));
        if (!info) return std::unexpected(info.error());
        return (*info)->size;
    };
    return decodeRig(*bytes, asset.view(), imageSize, spriteSheet);
}

} // namespace schuimm::animation
