#include "Editor/Definitions.h"
#include "Adventure/GameResource.h"
#include "Animation/AnimationResourceLoader.h"
#include "Animation/SpriteSheetLoader.h"
#include "Animation/RigLoader.h"
#include "Animation/KeyframeClipLoader.h"
#include "Room/ActorInstance.h"
#include "Room/ActorResourceLoader.h"
#include "Room/ArtworkAnimation.h"
#include "Room/RoomResourceLoader.h"
#include "Room/InterfaceResource.h"

namespace schuimm::editor::visual {
using json::Json;
using room::ActorLibrary;

Inputs previewInputs(const Session& owner, const std::string& path)
{
    Inputs result;
    std::vector<std::string> pending{path,owner.project().game};
    while (!pending.empty()) {
        auto name = std::move(pending.back());
        pending.pop_back();
        if (result.contains(name)) continue;
        auto found = owner.index().find(name);
        if (found == owner.index().end()) continue;
        const auto& entry = found->second;
        auto doc = owner.documents().find(name);
        auto digest = doc == owner.documents().end() ? entry.fingerprint : sourceRevision(doc->second->text);
        if (doc != owner.documents().end() && (doc->second->missing || doc->second->conflict)) digest = ~digest;
        result.emplace(name,digest);
        for (const auto& reference : owner.model(name).references) {
            if (entry.kind == Kind::Game && reference.expected != Kind::Font) continue;
            if (reference.expected != Kind::Script) pending.push_back(reference.target);
        }
    }
    return result;
}

PreviewResources::PreviewResources(const Session& session,bool ui)
    : forInterface(ui),locator(AssetLocator::create(session.project().assetRoot()))
{
    // Resolve through the editor snapshot, including unsaved dependencies.
    const auto bytes = [&session](const AssetPath& p) -> std::span<const std::byte> {
        auto doc = session.documents().find(p.string());
        if (!session.index().contains(p.string()) ||
            (doc != session.documents().end() && (doc->second->missing || doc->second->conflict))) return {};
        return std::as_bytes(std::span(session.source(p.string())));
    };
    const auto image = [&session](const AssetPath& p) -> Result<Extent2D> {
        auto i = session.index().find(p.string());
        if (i == session.index().end() || i->second.kind != Kind::Image || i->second.dimensions.isEmpty() || !i->second.issue.empty())
            return makeError(ErrorCode::InvalidData,"Missing or invalid image: " + p.string());
        return i->second.dimensions;
    };
    room::ActorLibrarySources sources;
    sources.spriteSheets = [=](const AssetPath& p, ActorLibrary&) {
        return animation::decodeSpriteSheet(bytes(p),p.view(),image);
    };
    const auto decoder = [=](auto decode) {
        return [=](const AssetPath& p, ActorLibrary& lib) {
            return decode(bytes(p),p.view(),image,[&lib](const AssetPath& sheet) { return lib.loadSpriteSheet(sheet); });
        };
    };
    sources.animations = decoder(animation::decodeAnimationResource);
    sources.rigs = decoder(animation::decodeRig);
    sources.clips = decoder(animation::decodeKeyframeClip);
    sources.actors = [=](const AssetPath& p, ActorLibrary& lib) {
        return room::decodeActorResource(bytes(p),p.view(),[&](const AssetPath& file) { return lib.loadAnimation(file); },
            {[&](const AssetPath& file) { return lib.loadRig(file); },
             [&](const AssetPath& file) { return lib.loadKeyframeClip(file); }});
    };
    if (locator) library = std::make_unique<ActorLibrary>(*locator,std::move(sources));
    const auto& game = session.source(session.project().game);
    json::Decoder d(session.project().game);
    auto root = d.parse(std::as_bytes(std::span(game)));
    if (!root || !root->contains("fonts") || !root->at("fonts").is_array()) return;
    for (const auto& f : root->at("fonts")) {
        int size = 0;
        if (!f.contains("id") || !f.at("id").is_string() || !f.contains("file") || !f.at("file").is_string() ||
            !f.contains("size") || !d.readInteger(f.at("size"),"size",1,adventure::maxFontSize,size)) continue;
        auto name = f.at("file").get<std::string>();
        auto i = session.index().find(name);
        if (i != session.index().end() && i->second.kind == Kind::Font && i->second.issue.empty())
            fonts.emplace(f.at("id").get<std::string>(),std::pair{name,size});
    }
}

// Decode one entry so a broken neighbour cannot suppress the entire canvas.
Result<room::RoomResource> PreviewResources::decode(const std::string& collection, const Json& entry) const
{
    Json root = {{"version",room::roomResourceVersion},{"id","preview"},{"size",{{"width",128},{"height",96}}},
                 {collection.substr(1),Json::array({entry})}};
    if (forInterface) {
        root.erase("size");
        auto bytes=root.dump();
        auto scene=room::decodeInterfaceResource(std::as_bytes(std::span(bytes)),"Preview.interface.json");
        if (!scene) return std::unexpected(scene.error());
        room::RoomResource result;
        result.layers=std::move(scene->layers);
        result.objects=std::move(scene->objects);
        return result;
    }
    auto data = root.dump();
    return room::decodeRoomResource(std::as_bytes(std::span(data)),"Preview.room.json");
}

struct Playback {
    std::shared_ptr<const room::ActorResource> resource;
    room::ActorConfiguration initial;
    std::unique_ptr<room::ActorInstance> actor;
    std::shared_ptr<const room::ObjectAnimationSet> clips;
    std::optional<room::ArtworkAnimation> artwork;
};

Status PreviewResources::resolve(Element& e, const Json& entry)
{
    auto data = decode(e.collection,entry);
    if (!data) return std::unexpected(data.error());
    auto appearance = std::make_shared<Appearance>();
    if (e.form == Form::Text) {
        appearance->text = data->objects.front().text;
        auto found = fonts.find(appearance->text->font);
        if (found == fonts.end()) return makeError(ErrorCode::InvalidData,"Missing game font: " + appearance->text->font);
        std::tie(appearance->font,appearance->pixels) = found->second;
        e.appearance = std::move(appearance);
        return {};
    }
    if (!library) return std::unexpected(locator.error());
    auto& p = *(appearance->player = std::make_shared<Playback>());
    if (e.form == Form::Actor) {
        const auto& placement = data->actors.front();
        auto actor = library->load(placement.actor);
        if (!actor) return std::unexpected(actor.error());
        p.resource = *actor;
        if (e.features) {
            auto& f=*e.features;
            f.perspective=p.resource->perspectiveScale;
            f.lit=data->actors.front().lightMapEnabled.value_or(p.resource->lightMapEnabled);
            if (!entry.contains("hit_area") && p.resource->hitArea) {
                f.hit.inherited=true;
                if (auto* r=std::get_if<RectF>(&*p.resource->hitArea)) {
                    f.hit.rectangle=true;
                    f.hit.points={{r->x,r->y},{r->x+r->width,r->y+r->height}};
                } else f.hit.points=std::get<std::vector<Vec2>>(*p.resource->hitArea);
            }
            f.speech.inherited=true;
            if (p.resource->speech.offset) f.speech.points={*p.resource->speech.offset};
        }
        p.initial = room::placementConfiguration(placement,**actor);
        e.visible = p.initial.visible;
        e.placement.scale = p.initial.scale;
        p.initial.position = {};
        p.initial.scale = {1,1};
        for (const auto& [name,clip] : p.resource->animations) appearance->animations.insert(name);
    } else {
        const auto& config = data->layers.empty() ? data->objects.front().animation : data->layers.front().animation;
        auto clips = room::resolveObjectAnimations(*config,[this](const AssetPath& path) { return library->loadAnimation(path); });
        if (!clips) return std::unexpected(clips.error());
        p.clips = *clips;
        for (const auto& [name,clip] : p.clips->clips) appearance->animations.insert(name);
    }
    e.appearance = std::move(appearance);
    return restart(e);
}

Status restart(Element& e, std::string animation, std::string facing)
{
    if (!e.appearance || !e.appearance->player) return {};
    auto& p = *e.appearance->player;
    if (p.resource) {
        auto config = p.initial;
        if (!animation.empty()) config.animation = animation;
        if (!facing.empty()) {
            auto direction = room::parseFacing(facing);
            if (!direction) return makeError(ErrorCode::InvalidArgument,"Unknown facing.");
            config.facing = *direction;
        }
        auto actor = room::ActorInstance::create(e.id,p.resource,config);
        if (!actor) return std::unexpected(actor.error());
        p.actor = std::move(*actor);
        if (e.features) {
            const auto& pose=p.resource->interaction[room::facingIndex(p.actor->facing())];
            auto& target=e.features->approach;
            target.inherited=true;
            target.points.clear();
            if (pose.offset) target.points.push_back(*pose.offset);
            target.direction=pose.direction ? std::string(room::facingName(*pose.direction)) : "";
        }
    } else {
        room::ArtworkAnimation next(p.clips);
        if (!animation.empty()) {
            auto status = next.play(animation,"base",{},e.id);
            if (!status) return status;
        }
        p.artwork = std::move(next);
    }
    advance(e,0);
    return {};
}

void advance(Element& e, double seconds)
{
    if (!e.appearance || !e.appearance->player) return;
    auto& p = *e.appearance->player;
    auto& parts = e.appearance->parts;
    parts.clear();
    RectF bounds{-8,-8,16,16};
    if (p.artwork) {
        p.artwork->advance(seconds,{});
        if (auto sprite = p.artwork->frameSprite({})) {
            bounds = sprite->destination;
            parts.push_back(std::move(*sprite));
        }
    } else if (p.actor) {
        p.actor->update(animation::animationFlicks(seconds));
        if (p.actor->isRigged()) {
            const auto& pose = p.actor->pose();
            for (auto index : pose.drawOrder()) {
                const auto& node = pose.nodes()[index];
                const auto& sprite = *node.local.sprite;
                auto& part = parts.emplace_back();
                part.image = sprite.image;
                part.source = sprite.source;
                part.destination = {0,0,float(sprite.source.width),float(sprite.source.height)};
                part.transform = p.actor->rigTransform() * pose.spriteTransform(index);
                part.opacity = node.opacity;
                part.tint = node.tint;
            }
            bounds = p.actor->rigBounds().value_or(bounds);
        } else {
            auto frame = p.actor->renderState();
            auto& part = parts.emplace_back();
            part.image = frame.image;
            part.source = frame.source;
            part.flipX = frame.flipX;
            bounds = part.destination = frame.destination;
        }
    }
    e.offset = {bounds.x,bounds.y};
    e.size = {bounds.width,bounds.height};
}

// Resource previews keep a runtime player per open tab. No reporter calls scripts.
Status channelAction(Element& e,const std::string& channel,const std::string& name,const std::string& direction,bool stop)
{
    if (!e.appearance || !e.appearance->player) return makeError(ErrorCode::InvalidState,"No playable artwork.");
    auto& p=*e.appearance->player;
    Status result;
    if (p.actor) {
        if (!direction.empty()) {
            auto f=room::parseFacing(direction);
            if (!f) return makeError(ErrorCode::InvalidArgument,"Unknown facing.");
            if (!name.empty() && channel=="base") result=p.actor->setAnimation(name,*f);
            else result=p.actor->setFacing(*f);
            if (!result) return result;
            auto& target=e.features->approach;
            const auto& pose=p.resource->interaction[room::facingIndex(*f)];
            target.points.clear();
            if (pose.offset) target.points.push_back(*pose.offset);
            target.direction=pose.direction ? std::string(room::facingName(*pose.direction)) : "";
        }
        if (stop) result=p.actor->stopAnimation(channel);
        else if (!name.empty()) result=p.actor->playAnimation(name,channel);
        else if (direction.empty()) result=p.actor->restartAnimation(channel);
    } else if (p.artwork) {
        if (stop) result=p.artwork->stop(channel,{},e.id);
        else if (!name.empty()) result=p.artwork->play(name,channel,{},e.id);
        else result=p.artwork->restart(channel,{},e.id);
    } else return makeError(ErrorCode::InvalidState,"Repair the configuration first.");
    if (result) advance(e,0);
    return result;
}
std::string channelInfo(const Element& e)
{
    if (!e.appearance || !e.appearance->player) return {};
    auto& p=*e.appearance->player;
    if (!p.actor && !p.artwork) return {};
    const auto& channels=p.actor ? p.actor->channels() : p.artwork->channels();
    std::string out;
    if (p.actor) out=room::facingName(p.actor->facing());
    for (std::size_t i=0;i<channels.size();++i) {
        const auto& c=channels.channel(i);
        if (!c.animation.empty()) out+=(channels.front()==i ? "  *" : "  ")+c.name+" = "+c.animation+" ("+animation::playbackStatusName(c.player.status())+")";
    }
    return out;
}
std::string resolvedDirection(const Element& e,const std::string& animation,const std::string& facing)
{
    auto f=room::parseFacing(facing);
    if (!f || !e.appearance || !e.appearance->player || !e.appearance->player->resource) return "Unavailable";
    auto& resource=*e.appearance->player->resource;
    auto resolved=resource.resolve(animation,*f);
    if (!resolved) return "Unresolved";
    auto& a=resource.animations.at(animation);
    auto origin=a.directions[room::facingIndex(*f)] ? "Explicit" : a.any ? "Any" : "Fallback";
    return std::string(origin)+(resolved->flipX ? " (mirrored)" : "");
}
} // namespace schuimm::editor::visual
