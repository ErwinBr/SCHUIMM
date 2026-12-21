#include "Editor/Resources.h"

#include "Adventure/GameResource.h"
#include "Adventure/ItemResource.h"
#include "Animation/AnimationResourceLoader.h"
#include "Animation/KeyframeClipLoader.h"
#include "Animation/RigLoader.h"
#include "Animation/Rig.h"
#include "Room/Facing.h"
#include "Animation/SpriteSheetLoader.h"
#include "Resource/Image/ImageDecoder.h"
#include "Resource/Json/JsonDecoder.h"
#include "Room/ActorResourceLoader.h"
#include "Room/InterfaceResource.h"
#include "Room/RoomResourceLoader.h"

#include <algorithm>
#include <cstdio>
#include <set>

namespace schuimm::editor {
std::vector<std::string> valueChoices(std::string_view property)
{
    std::vector<std::string> result;
    if (property == "property") {
        for (std::size_t i = 0; i < animation::nodePropertyCount; ++i)
            result.emplace_back(animation::nodePropertyName(static_cast<animation::NodeProperty>(i)));
    } else if (property == "facing" || property == "default_facing") {
        for (auto facing : room::allFacings) result.emplace_back(room::facingName(facing));
    }
    return result;
}


namespace {
using namespace animation;

// Match the decoder's member/index spelling against the parsed tree. Reuse
// its escaped pointer, even for keys containing dots, slashes or tildes.
// A missing property navigates to the nearest existing container.
std::string diagnosticPointer(const Analysis& model, std::string_view location)
{
    if (model.fields.empty() || location.empty()) return {};
    std::vector<std::size_t> matched(model.fields.size(), location.npos);
    std::size_t closest = 0;
    for (std::size_t i = 1; i < model.fields.size(); ++i) {
        const auto& field = model.fields[i];
        const auto prefix = field.parent == 0 ? 0 : matched[field.parent];
        if (prefix == location.npos) continue;
        const auto parent = location.substr(0, prefix);
        const auto candidate = model.fields[field.parent].type == Value::Array ?
            std::string(parent) + "[" + field.name + "]" : json::member(parent, field.name);
        if (candidate == location) return field.pointer;
        if (!location.starts_with(candidate)) continue;
        const auto next = location[candidate.size()];
        if (next != '.' && next != '[') continue;
        matched[i] = candidate.size();
        if (closest == 0 || matched[i] > matched[closest]) closest = i;
    }
    return model.fields[closest].pointer;
}

template<class T> Result<std::shared_ptr<const T>> share(Result<T> decoded)
{
    if (!decoded) return std::unexpected(decoded.error());
    return std::make_shared<const T>(std::move(*decoded));
}

template<class T> Status check(const Result<T>& decoded)
{
    if (!decoded) return std::unexpected(decoded.error());
    return {};
}

// Resolve only from the inventory. Missing files must never trigger a path
// traversal, fallback to a compiled object or use of an older saved buffer.
Status decode(const Session& session, const std::string& path, Kind kind)
{
    const auto bytes = [&](const std::string& name) {
        return std::as_bytes(std::span(session.source(name)));
    };
    const ImageSizeFunction image = [&](const AssetPath& p) -> Result<Extent2D> {
        auto it = session.index().find(p.string());
        if (it == session.index().end() || it->second.kind != Kind::Image || it->second.dimensions.isEmpty())
            return makeError(ErrorCode::InvalidData, "Missing or unreadable image " + p.string());
        return it->second.dimensions;
    };
    const SpriteSheetFunction sheet = [&](const AssetPath& p) {
        return share(decodeSpriteSheet(bytes(p.string()), p.view(), image));
    };
    const room::AnimationResolver animation = [&](const AssetPath& p) {
        return share(decodeAnimationResource(bytes(p.string()), p.view(), image, sheet));
    };
    const room::RigResolvers rigs{
        [&](const AssetPath& p) { return share(decodeRig(bytes(p.string()), p.view(), image, sheet)); },
        [&](const AssetPath& p) { return share(decodeKeyframeClip(bytes(p.string()), p.view(), image, sheet)); }};
    const auto data = bytes(path);
    switch (kind) {
        case Kind::Game: return check(adventure::decodeGameResource(data, path));
        case Kind::Room: return check(room::decodeRoomResource(data, path));
        case Kind::Actor: return check(room::decodeActorResource(data, path, animation, rigs));
        case Kind::Item: return check(adventure::decodeItemDefinition(data, path));
        case Kind::Interface: return check(room::decodeInterfaceResource(data, path));
        case Kind::Sheet: return check(decodeSpriteSheet(data, path, image));
        case Kind::Animation: return check(decodeAnimationResource(data, path, image, sheet));
        case Kind::Rig: return check(decodeRig(data, path, image, sheet));
        case Kind::Clip: return check(decodeKeyframeClip(data, path, image, sheet));
        default: return {};
    }
}
} // namespace

const Analysis& Session::model(const std::string& path) const
{
    if (auto doc = docs_.find(path); doc != docs_.end()) return doc->second->model;
    static const Analysis empty;
    auto it = index_.find(path);
    return it == index_.end() ? empty : it->second.saved;
}

const std::string& Session::source(const std::string& path) const
{
    if (auto doc = docs_.find(path); doc != docs_.end()) return doc->second->text;
    static const std::string empty;
    auto it = index_.find(path);
    return it == index_.end() ? empty : it->second.disk;
}

std::vector<std::string> Session::choices(Kind kind) const
{
    std::vector<std::string> result;
    for (const auto& [path, entry] : index_)
        if (entry.kind == kind) result.push_back(path);
    return result;
}

std::vector<std::string> Session::dependents(const std::string& path) const
{
    std::set<std::string> found;
    auto collect = [&](const std::string& name, const Analysis& analysis) {
        for (const auto& ref : analysis.references)
            if (within(ref.target, path)) found.insert(name);
    };
    for (const auto& [name, entry] : index_) collect(name, entry.saved);
    for (const auto& [name, doc] : docs_) collect(name, doc->model);
    return {found.begin(), found.end()};
}

std::optional<Severity> Session::severity(const std::string& path) const
{
    std::optional<Severity> highest;
    for (const auto& issue : problems_)
        if (issue.path == path && (!highest || issue.severity < *highest)) highest = issue.severity;
    return highest;
}

bool Session::needsSaveConfirmation(const Document& doc) const
{
    return doc.modified() && severity(doc.path) == Severity::Error;
}

void Session::validate()
{
    std::erase_if(problems_, [](const auto& p) { return p.origin != Origin::Compiler; });
    validateScripts();
    std::map<std::string, std::string> spelling;
    for (auto& [path, entry] : index_) {
        entry.reachable = entry.registered = false;
        if (auto [it, ok] = spelling.emplace(fold(path), path); !ok)
            problems_.push_back({path, "Case collision with " + it->second, {}});
    }
    if (blocked_) problems_.push_back({{}, "Project structure changed or transaction interrupted. Inspect and reopen.", {}});
    if (!index_.contains(project_.game) || index_.at(project_.game).kind != Kind::Game)
        problems_.push_back({project_.game, "Authoritative game definition missing or incorrectly cased. Restore it and refresh.", {}});
    std::vector<std::string> queue{project_.game};
    std::map<std::pair<Kind, std::string>, std::string> ids;
    for (std::size_t n = 0; n < queue.size(); ++n) {
        auto it = index_.find(queue[n]);
        if (it == index_.end() || it->second.reachable) continue;
        it->second.reachable = true;
        for (const auto& ref : model(it->first).references) {
            queue.push_back(ref.target);
            if (n == 0 && !registration(ref.expected).empty() && index_.contains(ref.target) &&
                index_.at(ref.target).kind == ref.expected)
                index_.at(ref.target).registered = true;
        }
    }
    for (const auto& [path, doc] : docs_) {
        if (doc->missing || doc->conflict)
            problems_.push_back({path, doc->missing ? "File missing. Locate or preserve this document." :
                                 "Changed on disk. Resolve the conflict before saving.", {}});
    }
    for (const auto& [path, entry] : index_) {
        if (!entry.issue.empty()) problems_.push_back({path, entry.issue, {}});
        const auto& a = model(path);
        if (!a.syntax.empty()) {
            Problem problem{path, a.syntax, {}};
            const auto at = a.syntax.find("invalid JSON at line ");
            if (at != std::string::npos) {
                const auto message = a.syntax.substr(at);
                const auto comma = message.find(", column ");
                if (comma != std::string::npos) {
                    problem.line = std::atoi(message.c_str() + 21);
                    problem.column = std::atoi(message.c_str() + comma + 9);
                }
            }
            problems_.push_back(std::move(problem));
            continue;
        }
        if (entry.kind > Kind::Clip) continue;
        if (!a.id.empty() && entry.kind <= Kind::Interface) {
            auto [other, unique] = ids.emplace(std::make_pair(entry.kind, a.id), path);
            if (!unique) problems_.push_back({path, "Identifier also used by " + other->second, "/id"});
        }
        if (auto status = decode(*this, path, entry.kind); !status) {
            const auto& message = status.error().message;
            const auto end = message.find(": ", path.size() + 2);
            std::string property;
            if (end != message.npos && message.starts_with(path + ": "))
                property = message.substr(path.size() + 2, end - path.size() - 2);
            problems_.push_back({path, message, diagnosticPointer(a, property)});
        }
        for (const auto& ref : a.references) {
            auto target = index_.find(ref.target);
            if (target == index_.end()) {
                auto similar = spelling.find(fold(ref.target));
                problems_.push_back({path, similar == spelling.end() ? "Missing " + ref.target :
                                     "Incorrect case. Use " + similar->second, ref.pointer});
            } else if (target->second.kind != ref.expected)
                problems_.push_back({path, "Expected " + category(ref.expected) + " at " + ref.target, ref.pointer});
        }
    }
}
} // namespace schuimm::editor
