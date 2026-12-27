#include "Room/AnimationEndLoader.h"

#include "Resource/ResourceName.h"
#include "Core/Common/StringBuilder.h"

namespace schuimm::room {
namespace {

using json::member;

Status checkName(const json::Decoder& decoder, const std::string& name, const std::string& path, std::string_view what)
{
    if (!json::isValidIdentifier(name)) {
        return decoder.fail(path, concat("invalid ", what, " name '", name,
                                         "' (letters, digits and '_' only, not starting with a digit)"));
    }
    return {};
}

} // namespace

Status readChannels(const json::Decoder& decoder, const json::Json& value, const std::string& path,
                    std::vector<std::string>& out)
{
    SCHUIMM_JSON_TRY(decoder.readArray(value, path));
    for (std::size_t i = 0; i < value.size(); ++i) {
        std::string name;
        SCHUIMM_JSON_TRY(decoder.readString(value[i], json::element(path, i), name));
        out.push_back(std::move(name));
    }
    if (auto status = checkChannelNames(out); !status) {
        // "[1]: reason" names an entry; other messages describe the whole list.
        const std::string& message = status.error().message;
        const std::size_t colon = message.find("]: ");
        if (message.starts_with("[") && colon != std::string::npos) {
            return decoder.fail(concat(path, message.substr(0, colon + 1)), message.substr(colon + 3));
        }
        return decoder.fail(path, message);
    }
    return {};
}

Status readAnimationEnd(const json::Decoder& decoder, const json::Json& value, const std::string& path, AnimationEnd& out)
{
    std::string name;
    SCHUIMM_JSON_TRY(decoder.readString(value, path, name));
    const auto end = parseAnimationEnd(name);
    if (!end) return decoder.fail(path, concat("unknown completion '", name, "' (expected \"hold\" or \"release\")"));
    out = *end;
    return {};
}

Status readObjectAnimation(const json::Decoder& decoder, const json::Json& value, const std::string& path,
                           ObjectAnimationConfig& out)
{
    const json::Json* field = nullptr;
    const std::string resourcesPath = member(path, "animation_resources");
    SCHUIMM_JSON_TRY(decoder.required(value, path, "animation_resources", field));
    SCHUIMM_JSON_TRY(decoder.readJsonObject(*field, resourcesPath));
    SCHUIMM_JSON_TRY(decoder.readCount(*field, resourcesPath, maxAnimationEntries, "animation resources"));
    if (field->empty()) return decoder.fail(resourcesPath, "needs at least one animation resource");
    for (const auto& item : field->items()) {
        const std::string itemPath = member(resourcesPath, item.key());
        SCHUIMM_JSON_TRY(checkName(decoder, item.key(), itemPath, "animation resource"));
        std::optional<AssetPath> asset;
        SCHUIMM_JSON_TRY(decoder.readAssetPath(item.value(), itemPath, asset));
        if (!hasResourceSuffix(asset->view(), ".anim.json"))
            return decoder.fail(itemPath, "expected a file ending in .anim.json");
        out.resources.emplace(item.key(), std::move(*asset));
    }
    const std::string animationsPath = member(path, "animations");
    SCHUIMM_JSON_TRY(decoder.required(value, path, "animations", field));
    SCHUIMM_JSON_TRY(decoder.readJsonObject(*field, animationsPath));
    SCHUIMM_JSON_TRY(decoder.readCount(*field, animationsPath, maxAnimationEntries, "animations"));
    if (field->empty()) return decoder.fail(animationsPath, "needs at least one animation");
    for (const auto& item : field->items()) {
        const std::string itemPath = member(animationsPath, item.key());
        SCHUIMM_JSON_TRY(checkName(decoder, item.key(), itemPath, "animation"));
        SCHUIMM_JSON_TRY(decoder.readJsonObject(item.value(), itemPath));
        SCHUIMM_JSON_TRY(decoder.onlyKnown(item.value(), itemPath, {"resource", "clip", "on_finish"}));
        ObjectClipMapping mapping;
        const json::Json* part = nullptr;
        SCHUIMM_JSON_TRY(decoder.required(item.value(), itemPath, "resource", part));
        SCHUIMM_JSON_TRY(decoder.readString(*part, member(itemPath, "resource"), mapping.resource));
        if (!out.resources.contains(mapping.resource)) {
            return decoder.fail(member(itemPath, "resource"),
                                concat("no animation resource '", mapping.resource, "' in animation_resources"));
        }
        SCHUIMM_JSON_TRY(decoder.required(item.value(), itemPath, "clip", part));
        SCHUIMM_JSON_TRY(decoder.readString(*part, member(itemPath, "clip"), mapping.clip));
        if (const json::Json* end = decoder.optional(item.value(), "on_finish")) {
            SCHUIMM_JSON_TRY(readAnimationEnd(decoder, *end, member(itemPath, "on_finish"), mapping.end));
        }
        out.animations.emplace(item.key(), std::move(mapping));
    }
    SCHUIMM_JSON_TRY(decoder.required(value, path, "default_animation", field));
    SCHUIMM_JSON_TRY(decoder.readIdentifier(*field, member(path, "default_animation"), out.defaultAnimation));
    if (!out.animations.contains(out.defaultAnimation)) {
        return decoder.fail(member(path, "default_animation"), concat("no animation '", out.defaultAnimation, "'"));
    }
    if (const json::Json* channels = decoder.optional(value, "channels")) {
        SCHUIMM_JSON_TRY(readChannels(decoder, *channels, member(path, "channels"), out.channels));
    }
    return {};
}

} // namespace schuimm::room
