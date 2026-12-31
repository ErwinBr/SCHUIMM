#include "Editor/InterfacePreview.h"
#include "Adventure/ItemResource.h"
#include "Room/RoomInstance.h"
#include <algorithm>
#include <cmath>
#include <numeric>

namespace schuimm::editor::visual {
using json::Json;
void Scene::projectInterfaces()
{
    if (planes.empty()) return;
    for (auto& e : elements) {
        if (e.plane<0) continue;
        auto delta=planes.at(std::size_t(e.plane)).origin;
        if (e.imageSample()) {
            auto hotspot=Vec2{};
            if (e.form==Form::Sprite && e.authoredSize.x>0 && e.authoredSize.y>0)
                hotspot={e.placement.pivot.x*e.sampleSize.x/e.authoredSize.x,e.placement.pivot.y*e.sampleSize.y/e.authoredSize.y};
            if (e.form==Form::Animated && e.appearance && !e.appearance->parts.empty()) {
                const auto& frame=e.appearance->parts.front().destination;
                if (frame.width>0 && frame.height>0)
                    hotspot={-frame.x*e.sampleSize.x/frame.width,-frame.y*e.sampleSize.y/frame.height};
            }
            e.offset=e.placement.pivot-hotspot;
            e.size=e.sampleSize;
        }
        if (pixelPerfect) {
            const auto& p=e.placement;
            const auto offset=e.offset-p.pivot;
            auto corner=delta+p.position;
            // The runtime aligns and snaps the unscaled text block first.
            // An empty label's selection marker depends on editor zoom only.
            if (e.form==Form::Text && !e.imageSample()) {
                if (e.appearance && e.appearance->block && e.appearance->text) {
                    const auto& text=*e.appearance->text;
                    corner=alignBlock(corner,e.appearance->block->size,text.horizontal,text.vertical);
                }
            } else if (e.form!=Form::Marker || e.imageSample()) {
                corner.x+=(p.flipX ? -offset.x-e.size.x : offset.x)*p.scale.x;
                corner.y+=(p.flipY ? -offset.y-e.size.y : offset.y)*p.scale.y;
            }
            delta+=Vec2{std::round(corner.x),std::round(corner.y)}-corner;
        }
        e.projection=Transform2D::translation(delta);
    }
}
namespace {
auto stack(const Scene& scene)
{
    std::vector<std::size_t> indices(scene.planes.size());
    std::iota(indices.begin(),indices.end(),std::size_t{0});
    std::stable_sort(indices.begin(),indices.end(),[&](auto a,auto b){
        return scene.planes[a].order<scene.planes[b].order;
    });
    return indices;
}
std::optional<bool> covers(const Element& e,Vec2 point,const MaskLookup& alpha)
{
    if (e.opacity<=0 && (e.form!=Form::Marker || e.imageSample())) return false;
    if (e.features && !e.features->hit.points.empty()) {
        const auto inv=shapeTransform(e,ShapeKind::Hit).inverse();
        const auto& hit=e.features->hit;
        if (!inv || hit.malformed) return false;
        const auto p=inv->apply(point);
        if (!hit.rectangle) return room::sceneAreaCovers(hit.points,p,{},{1,1});
        const auto a=hit.points.front(),size=hit.points.back()-a;
        return room::sceneAreaCovers(RectF{a.x,a.y,size.x,size.y},p,{},{1,1});
    }
    if (e.form==Form::Marker && !e.imageSample()) return false;
    const auto& placement=e.placement;
    const auto anchor=e.projection.apply(placement.position);
    if (placement.rotation!=0) {
        const auto inverse=room::rotationAbout(anchor,placement.rotation).inverse();
        if (!inverse) return false;
        point=inverse->apply(point);
    }
    // Mirror the destination and source indices as the player does. Mirroring
    // the pointer instead would swap the inclusive and exclusive edges.
    auto rect=e.artworkRect();
    rect.x+=anchor.x-placement.pivot.x;
    rect.y+=anchor.y-placement.pivot.y;
    room::RoomSprite sprite;
    if (!e.imageSample() && e.appearance && !e.appearance->parts.empty())
        sprite=e.appearance->parts.front();
    sprite.destination=room::scaledAbout(rect,anchor,placement.scale);
    if (e.form==Form::Text && !e.imageSample()) {
        if (!e.appearance || !e.appearance->block) return std::nullopt;
        return e.appearance->block->size.x>0 && room::textCovers(sprite.destination,point);
    }
    sprite=room::flippedSprite(std::move(sprite),anchor,placement.flipX,placement.flipY);
    const auto* mask=alpha(sprite.image ? sprite.image->string() : e.artwork);
    if (!mask) {
        if (e.placeholder || room::textCovers(sprite.destination,point)) return std::nullopt;
        return false;
    }
    if (!sprite.image) sprite.source={0,0,mask->size().width,mask->size().height};
    return room::sceneSpriteCovers(sprite,point,*mask);
}
}
std::vector<const Element*> Scene::interfaceOrder(const Keys& hidden) const
{
    std::vector<std::vector<room::ScenePlacement>> groups(planes.size());
    for (std::size_t i=0;i<elements.size();++i) {
        const auto& e=elements[i];
        if (e.plane<0 || !e.visible || hidden.contains(e.pointer)) continue;
        auto kind=e.sampleItem ? room::RoomDrawKind::Item : e.collection=="/layers" ?
            room::RoomDrawKind::Layer : room::RoomDrawKind::Object;
        groups.at(std::size_t(e.plane)).push_back({kind,e.placement.position.y,i,i});
    }
    std::vector<const Element*> result;
    for (auto plane : stack(*this)) {
        auto& group=groups[plane];
        room::sortScenePlacements(group);
        for (const auto& row : group) result.push_back(&elements[row.index]);
    }
    return result;
}
std::string pickInterface(const Scene& scene,Vec2 point,const Keys& hidden,const MaskLookup& alpha)
{
    const auto order=scene.interfaceOrder(hidden);
    auto planes=stack(scene);
    auto cursor=order.rbegin();
    for (auto it=planes.rbegin();it!=planes.rend();++it) {
        const auto& plane=scene.planes[*it];
        while (cursor!=order.rend() && (*cursor)->plane==int(*it)) {
            const auto& e=**cursor++;
            const bool layer=e.collection=="/layers";
            if (!(layer ? e.blocks : e.interactive)) continue;
            const auto covered=covers(e,point,alpha);
            if (!covered) return "Picking unavailable for "+plane.path+" / "+e.id+". Check preview artwork or retry after loading.";
            if (*covered)
                return plane.path+" / "+e.id+(layer ? " (blocked)" : "");
        }
        if (plane.modal) return plane.path+" (modal)";
    }
    return "No interface hit";
}
void InterfacePreview::clearSamples()
{
    text.clear();
    images.clear();
    items.clear();
}
void InterfacePreview::inputs(const Session& owner,Inputs& result) const
{
    auto include=[&](const std::string& path) {
        if (!path.empty()) result.merge(previewInputs(owner,path));
    };
    include(background);
    if (!isolated) for (const auto& path : scenes) include(path);
    for (const auto& [id,image] : images) include(image.file);
    for (const auto& item : items) include(item.file);
}
void InterfacePreview::compose(const Session& owner,Scene& scene) const
{
    if (scene.planes.empty()) return;
    auto sprite=[&](Element& e,const SampleImage& image) {
        auto it=owner.index().find(image.file);
        if (it==owner.index().end() || it->second.kind!=Kind::Image || !it->second.issue.empty() || it->second.dimensions.isEmpty()) {
            scene.previewWarnings.push_back("Missing or unreadable sample image: "+image.file);
            if (e.sampleItem) e.placeholder=true;
            return;
        }
        const auto size=it->second.dimensions;
        if (!e.sampleItem) {
            e.sample=true;
            e.samplePixels={float(size.width),float(size.height)};
            e.sampleSize=image.size.x>0 && image.size.y>0 ? image.size : e.samplePixels;
            e.authoredSize=e.size;
            e.placeholder=false;
            e.artwork=image.file;
            return;
        }
        e.form=Form::Sprite;
        e.artwork=image.file;
        e.size=image.size.x>0 && image.size.y>0 ? image.size : Vec2{float(size.width),float(size.height)};
        e.offset={};
        e.placeholder=false;
        e.appearance.reset();
        e.sample=true;
    };
    for (auto& e : scene.elements) {
        if (e.collection!="/objects") continue;
        if (e.appearance && e.appearance->text && text.contains(e.id)) {
            e.appearance->text->value=text.at(e.id);
            e.appearance->block.reset();
            e.sample=true;
        }
        if (images.contains(e.id)) sprite(e,images.at(e.id));
    }
    std::optional<PreviewResources> resources;
    for (const auto& item : items) {
        auto& e=scene.elements.emplace_back();
        e.sampleItem=e.sample=true;
        e.pointer="@item/"+item.file;
        e.collection="/objects";
        e.placement.position=item.position;
        if (!owner.index().contains(item.file)) {
            e.placeholder=true;
            e.note="Sample item is missing.";
            continue;
        }
        const auto source=owner.source(item.file);
        auto def=adventure::decodeItemDefinition(std::as_bytes(std::span(source)),item.file);
        if (!def) { e.placeholder=true; e.note=def.error().message; continue; }
        e.id=def->id;
        e.placement.scale=def->scale;
        if (def->sprite) {
            sprite(e,{def->sprite->string(),{}});
            e.placement.pivot=def->hotspot.value_or(e.size*.5f);
        } else {
            e.form=Form::Animated;
            auto root=roomSource(source);
            Json value={{"id",e.id},{"position",{0,0}}};
            for (auto key : {"animations","animation_resources","default_animation","channels"})
                if (root.contains(key)) value[key]=root.at(key);
            if (!resources) resources.emplace(owner,true);
            auto status=resources->resolve(e,value);
            if (status && !item.animation.empty()) status=restart(e,item.animation);
            if (!status) { e.placeholder=true; e.note=status.error().message; }
        }
    }
    auto include=[&](const std::string& file,bool room) {
        if (file.empty() || file==scene.planes.front().path) return;
        const std::string role=room ? "Background room" : "Included interface";
        if (!owner.index().contains(file) || classify(file)!=(room ? Kind::Room : Kind::Interface)) {
            scene.previewWarnings.push_back(role+" is unavailable: "+file);
            return;
        }
        auto other=readScene(owner,file);
        if (room ? other.size==Vec2{} : other.planes.empty()) {
            scene.previewWarnings.push_back(role+" cannot be previewed: "+file);
            return;
        }
        int plane=-1;
        if (room) scene.backgroundSize=other.size;
        else {
            plane=int(scene.planes.size());
            scene.planes.push_back(other.planes.front());
        }
        for (auto& e : other.elements) {
            if (e.collection==walks || e.collection==regions) continue;
            e.plane=plane;
            e.pointer="@"+file+e.pointer;
            scene.elements.push_back(std::move(e));
        }
    };
    include(background,true);
    if (!isolated) for (const auto& file : scenes) include(file,false);
    scene.projectInterfaces();
}
} // namespace schuimm::editor::visual
