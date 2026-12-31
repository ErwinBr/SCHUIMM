#include "Editor/Geometry.h"
#include "Room/RoomResourceLoader.h"
#include "Room/SceneComposition.h"
#include "Room/EntityDepth.h"
#include <algorithm>
#include <cmath>

namespace schuimm::editor::visual {
using json::Json;
void readFeatures(Element& e,const Json& value)
{
    auto& f=*(e.features=std::make_shared<Features>());
    if (e.collection==walks || e.collection==regions) {
        f.hit=shapeOf(value,e.collection==walks ? ShapeKind::Walk : ShapeKind::Region);
        return;
    }
    for (auto* shape : {&f.hit,&f.depth,&f.approach,&f.speech}) {
        auto key=memberName(shape->kind);
        if (value.contains(key)) *shape=shapeOf(value.at(key),shape->kind);
    }
    f.lit=value.contains("light_map_enabled") && value.at("light_map_enabled")==true;
    f.perspective=value.contains("perspective_scale") && value.at("perspective_scale")==true;
    json::Decoder d(e.pointer);
    Vec2 p{};
    if (value.contains("parallax") && d.readPoint(value.at("parallax"),"parallax",p) &&
        room::checkParallax(p)) f.parallax=p;
    float zoom=1;
    if (value.contains("zoom_factor") && d.readFloatInRange(value.at("zoom_factor"),"zoom_factor",0,double(room::maxZoomFactor),zoom))
        f.zoomFactor=zoom;
}
Environment environment(const Session& owner,const Json& root)
{
    Environment env;
    env.screen={640,360};
    auto game=roomSource(owner.source(owner.project().game));
    env.snap=game.contains("pixel_perfect") && game.at("pixel_perfect")==true;
    if (game.contains("resolution")) {
        const auto& size=game.at("resolution");
        Extent2D screen{};
        const json::Decoder d("resolution");
        if (size.contains("width") && size.contains("height") &&
            d.readInteger(size.at("width"),"width",16,8192,screen.width) &&
            d.readInteger(size.at("height"),"height",16,8192,screen.height)) env.screen=screen;
    }
    for (auto name : {"camera","scale_map"}) if (root.contains(name) && root.contains("size")) {
        const Json probe={{"version",1},{"id","preview"},{"size",root.at("size")},{name,root.at(name)}};
        auto bytes=probe.dump();
        auto data=room::decodeRoomResource(std::as_bytes(std::span(bytes)),"Preview.room.json");
        if (!data) continue;
        if (data->scaleMap) env.scale=std::move(data->scaleMap);
        else env.initial=data->camera;
    }
    if (root.contains("light_maps") && root.at("light_maps").is_object())
        for (const auto& [id,file] : root.at("light_maps").items()) if (file.is_string()) env.lights[id]=file.get<std::string>();
    if (root.contains("light_map") && root.at("light_map").is_string()) env.light=root.at("light_map").get<std::string>();
    return env;
}
Camera2D Environment::camera(Vec2 size) const
{
    Camera2D result(screen);
    result.setPixelSnap(snap);
    result.setBounds(RectF{0,0,size.x,size.y});
    result.setDeadZone(initial.deadZone);
    result.restore(initial.position,initial.zoom);
    return result;
}
void evaluate(Scene& scene,const room::Perspective& perspective,const room::EnvironmentMap* light,const Camera2D* camera)
{
    const auto extent=scene.planes.empty() ? scene.size : scene.backgroundSize;
    const Extent2D size{int(extent.x),int(extent.y)};
    for (auto& e : scene.elements) if (e.features && (scene.planes.empty() || e.plane<0)) {
        const auto& f=*e.features;
        e.perspective=f.perspective ? perspective.scale(e.placement.position) : 1;
        e.light=f.lit && light && !size.isEmpty() ? light->sample(size,e.placement.position) : room::neutralLight;
        e.projection=camera ? room::sceneProjection({camera->viewport(),camera->position(),camera->zoom(),camera->pixelSnap()},
                                                     f.parallax,f.zoomFactor) : Transform2D{};
    }
}
Transform2D Element::artworkTransform() const
{
    auto p=placement;
    p.scale=p.scale*perspective;
    return projection*p.transform();
}
Transform2D shapeTransform(const Element& e,ShapeKind kind)
{
    auto p=e.placement;
    p.scale=p.scale*e.perspective;
    p.pivot={};
    if (kind==ShapeKind::Depth)
        return e.projection*Transform2D::translation({p.position.x,e.depth.value_or(p.position.y)});
    if (kind==ShapeKind::Speech || kind==ShapeKind::Approach) {
        p.rotation=0;
        if (kind==ShapeKind::Approach && e.form!=Form::Actor) p.scale={1,1};
    }
    if (kind!=ShapeKind::Hit || e.form==Form::Actor) p.flipX=p.flipY=false;
    if (kind==ShapeKind::Walk || kind==ShapeKind::Region) return {};
    return e.projection*room::rotationAbout(p.position,p.rotation)*Transform2D::translation(p.position)*
           Transform2D::scaling(p.flipX ? -p.scale.x : p.scale.x,p.flipY ? -p.scale.y : p.scale.y);
}
namespace {
void include(std::optional<RectF>& bounds,Vec2 p)
{
    if (!bounds) { bounds=RectF{p.x,p.y,0,0}; return; }
    auto& b=*bounds;
    auto x=std::min(b.x,p.x),y=std::min(b.y,p.y);
    b={x,y,std::max(b.x+b.width,p.x)-x,std::max(b.y+b.height,p.y)-y};
}
std::optional<RectF> artwork(const Element& e)
{
    if (e.form==Form::Marker) return {};
    std::optional<RectF> box;
    if (e.appearance && !e.appearance->parts.empty()) {
        for (const auto& part : e.appearance->parts) {
            const auto t=e.artworkTransform()*part.transform.value_or(Transform2D{});
            const auto b=room::transformedBounds(t,part.destination);
            include(box,{b.x,b.y});
            include(box,{b.x+b.width,b.y+b.height});
        }
    } else for (auto p : e.corners()) include(box,p);
    return box;
}
}
Vec2 speechAnchor(const Element& e)
{
    if (e.features && !e.features->speech.points.empty())
        return shapeTransform(e,ShapeKind::Speech).apply(e.features->speech.points.front());
    if (const auto b=artwork(e)) return {b->x+b->width*.5f,b->y-6};
    return e.projection.apply(e.placement.position);
}
std::vector<const Element*> Scene::order(std::string* conflict,const Keys& hidden,std::string* boundary) const
{
    std::vector<const Element*> items,result;
    std::vector<room::SceneEntry> entries;
    for (const auto& e : elements) {
        if (!planes.empty() && e.plane>=0) continue;
        if ((!e.write && !e.placeholder && e.artwork.empty()) || !e.visible || hidden.contains(e.pointer)) continue;
        auto& entry=entries.emplace_back();
        entry.sequence=items.size();
        items.push_back(&e);
        if (e.features) {
            const auto& points=e.features->depth.points;
            if (points.size()>=2 && points.size()<=room::maxDepthLinePoints &&
                std::ranges::adjacent_find(points,[](Vec2 a,Vec2 b){return a.x>=b.x;})==points.end())
                entry.line=points;
        }
        const auto p=e.placement.position;
        const auto line=!entry.line.empty();
        entry.depth=room::EntityDepth::authored(e.depth,line,p.y).reference(line,p.y);
        entry.lineOriginX=p.x;
        entry.screenScale=e.projection.a;
        entry.screenOffset=e.projection.tx;
        entry.sampleX=e.projection.apply(p).x;
        if (e.opacity<=0 && e.form!=Form::Marker) continue;
        entry.bounds=artwork(e);
        if (e.features) for (auto v : e.features->hit.outline())
            include(entry.bounds,shapeTransform(e,ShapeKind::Hit).apply(v));
    }
    const auto sorted=room::composeScene(entries);
    for (auto i : sorted.order) result.push_back(items[i]);
    if (!planes.empty()) {
        auto front=interfaceOrder(hidden);
        result.insert(result.end(),front.begin(),front.end());
    }
    if (conflict) {
        conflict->clear();
        if (boundary) boundary->clear();
        for (const auto& cycle : sorted.cycles) {
            *conflict+="Contradictory depth lines. Check";
            for (auto i : cycle) {
                *conflict+=" "+items[i]->id;
                if (boundary && boundary->empty() && !entries[i].line.empty()) *boundary=items[i]->pointer+"/depth_line";
            }
            *conflict+=". Using fallback order. ";
        }
    }
    return result;
}
} // namespace schuimm::editor::visual
