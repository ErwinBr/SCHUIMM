#include "Editor/Geometry.h"
#include "Room/EntityDepth.h"
#include "Editor/Inventory.h"
#include "Core/Text/ColorCode.h"
#include "Room/AppearanceLoader.h"
#include "Room/EntityAppearance.h"
#include "Room/RoomResource.h"
#include "Room/RoomDrawList.h"
#include "Navigation/NavigationMap.h"
#include <algorithm>
#include <numbers>

namespace schuimm::editor::visual {
using json::Json;
std::optional<float> movedDepth(std::optional<float> depth,bool line,float fromY,float toY)
{
    if (!depth || !line || fromY==toY) return {};
    return room::EntityDepth::authored(depth,true,fromY).reference(true,toY);
}
void Element::previewPlacement(const Placement& next)
{
    if (auto moved=movedDepth(depth,features && !features->depth.points.empty(),placement.position.y,next.position.y))
        depth=*moved;
    placement=next;
}
Transform2D Viewport::view() const
{
    return Transform2D::translation(extent * .5f) * Transform2D::scaling(zoom, zoom) *
           Transform2D::translation(-center);
}
Vec2 Viewport::document(Vec2 client) const { return center + (client - extent * .5f) / zoom; }
void Viewport::magnify(float factor, Vec2 client)
{
    const auto anchor = document(client);
    zoom = std::clamp(zoom * factor, minimum, maximum);
    center += anchor - document(client);
}
void Viewport::fit(Vec2 size, float margin)
{
    if (size.x <= 0 || size.y <= 0) return;
    center = size * .5f;
    zoom = std::clamp(std::min((extent.x - margin*2)/size.x, (extent.y - margin*2)/size.y), minimum, maximum);
}
void Viewport::pan(Vec2 delta) { center = center - delta / zoom; }
Vec2 Viewport::snap(Vec2 p, int spacing)
{
    if (spacing < 1) return p;
    const auto step = static_cast<float>(spacing);
    return {std::round(p.x / step) * step, std::round(p.y / step) * step};
}
float Viewport::gridStep(int spacing, float pixels) const
{
    auto step = static_cast<float>(std::max(1, spacing));
    while (step * zoom < pixels) step *= 2;
    return step;
}

Transform2D Placement::transform() const
{
    return Transform2D::translation(position) *
           Transform2D::rotation(std::fmod(rotation, 360.f) * (std::numbers::pi_v<float> / 180.f)) *
           Transform2D::scaling(flipX ? -scale.x : scale.x, flipY ? -scale.y : scale.y) *
           Transform2D::translation(-pivot);
}
bool Element::contains(Vec2 point) const
{
    const auto inv = artworkTransform().inverse();
    if (!inv) return false;
    const auto p = inv->applyChecked(point);
    return p && p->x >= offset.x && p->y >= offset.y && p->x <= offset.x+size.x && p->y <= offset.y+size.y;
}
std::array<Vec2,4> Element::corners() const
{
    const auto t = artworkTransform();
    return {t.apply(offset), t.apply(offset+Vec2{size.x,0}), t.apply(offset+size), t.apply(offset+Vec2{0,size.y})};
}
bool Element::intersects(Vec2 a, Vec2 b) const { return quadIntersects(corners(),a,b); }
bool quadIntersects(const std::array<Vec2,4>& quad, Vec2 a, Vec2 b)
{
    const std::array<Vec2,4> box{a, {a.x,b.y}, b, {b.x,a.y}};
    // Separating axes: the normals of the sides. A sheared side is not the normal of the other one.
    auto normal = [](Vec2 side) { return Vec2{-side.y,side.x}; };
    for (auto axis : {Vec2{1,0}, Vec2{0,1}, normal(quad[1]-quad[0]), normal(quad[3]-quad[0])}) {
        auto project = [axis](Vec2 p) { return dot(axis,p); };
        auto q = std::ranges::minmax(quad, {}, project);
        auto r = std::ranges::minmax(box, {}, project);
        if (project(q.max) < project(r.min) || project(r.max) < project(q.min)) return false;
    }
    return true;
}

std::span<const Collection> roomCollections()
{
    static constexpr Collection groups[] = {
        {"/layers","Layers",room::maxSceneryLayers}, {"/objects","Objects",room::maxSceneObjects},
        {"/actors","Actors",room::maxPlacements}, {"/navigation/walkable_areas","Walkable Areas",navigation::maxNavigationPolygons},
        {"/regions","Regions",room::maxRegions}};
    return groups;
}

namespace {
Result<Members> placementChanges(const Placement& from, const Placement& p)
{
    auto point = [](Vec2 v) { return Json::array({v.x,v.y}).dump(); };
    auto valid = [](Vec2 v) { return std::abs(v.x) <= static_cast<float>(json::maxCoordinate) && std::abs(v.y) <= static_cast<float>(json::maxCoordinate); };
    if (!valid(p.position) || !valid(p.pivot) || !room::checkScale(p.scale) || !room::normalizeRotation(p.rotation))
        return makeError(ErrorCode::InvalidArgument,"Transform outside the supported range.");
    Members fields;
    if (p.position != from.position) fields["position"] = point(p.position);
    if (p.scale != from.scale) fields["scale"] = point(p.scale);
    if (p.pivot != from.pivot) fields["pivot"] = point(p.pivot);
    if (p.rotation != from.rotation) fields["rotation"] = Json(p.rotation).dump();
    if (p.flipX != from.flipX) fields["flip_x"] = p.flipX ? "true" : "false";
    if (p.flipY != from.flipY) fields["flip_y"] = p.flipY ? "true" : "false";
    return fields;
}

void readArtwork(Element& e, const Json& value, const Index& index)
{
    const json::Decoder d(e.pointer);
    const auto field = [&](const char* key) { return d.optional(value,key); };
    const bool animated = field("animation_resources") || field("animations") || field("default_animation");
    if (e.collection == "/actors") e.form = Form::Actor;
    else if (animated) e.form = Form::Animated;
    else if (field("sprite")) e.form = Form::Sprite;
    else if (field("text")) e.form = Form::Text;
    else if (e.collection == "/objects") e.form = Form::Marker;
    if (e.form == Form::None || (animated && field("sprite")) || (!animated && field("channels")) ||
        (field("text") && (animated || field("sprite") || e.collection != "/objects")) ||
        ((animated || e.form == Form::Text || e.form == Form::Actor) && field("pivot"))) {
        e.note = "Repair conflicting or missing artwork in Properties or JSON.";
        return;
    }
    auto& p = e.placement;
    auto fail = [&](const char* key) { e.note = std::string("Repair ") + key + " in Properties or JSON."; };
    if (!field("position") || !d.readPoint(*field("position"),"position",p.position)) return fail("position");
    if (auto v = field("pivot"); v && !d.readPoint(*v,"pivot",p.pivot)) return fail("pivot");
    if (auto v = field("scale"); v && !room::readManualScale(d,*v,"scale",p.scale)) return fail("scale");
    if (auto v = field("rotation"); v && !d.readCoordinate(*v,"rotation",p.rotation)) return fail("rotation");
    if (auto v = field("flip_x"); v && !d.readBool(*v,"flip_x",p.flipX)) return fail("flip_x");
    if (auto v = field("flip_y"); v && !d.readBool(*v,"flip_y",p.flipY)) return fail("flip_y");
    if (auto v = field("visible"); v && !d.readBool(*v,"visible",e.visible)) return fail("visible");
    if (auto v = field("opacity"); v && !d.readFloatInRange(*v,"opacity",0,1,e.opacity)) return fail("opacity");
    if (auto v = field("tint")) {
        if (!v->is_string()) return fail("tint");
        const auto color = parseColorCode(v->get<std::string>());
        if (!color || !room::checkTint(*color)) return fail("tint");
        e.tint = *color;
    }
    if (auto v = field("depth"); v && !d.readCoordinate(*v,"depth",e.depth.emplace())) return fail("depth");
    const bool sprite = e.form == Form::Sprite;
    const bool visual = e.form != Form::Marker;
    e.capabilities = {.move=true, .scale=visual, .rotate=visual, .flip=sprite || e.form == Form::Animated, .pivot=sprite};
    e.write = placementChanges;
    if (!sprite) return;
    std::optional<AssetPath> asset;
    if (d.readAssetPath(*field("sprite"),"sprite",asset) && asset) e.artwork = asset->string();
    auto it = index.find(e.artwork);
    if (it == index.end() || it->second.kind != Kind::Image || it->second.dimensions.isEmpty() || !it->second.issue.empty()) {
        e.placeholder = true;
        e.note = "Missing or unreadable sprite. Repair the sprite path.";
    } else {
        const auto dims = it->second.dimensions;
        e.size = {static_cast<float>(dims.width), static_cast<float>(dims.height)};

    }
}
}

bool visualDocument(Kind kind) { return kind==Kind::Room || kind==Kind::Interface; }

Scene readRoom(const Session& session,const std::string& path) { return readScene(session,path); }

Scene readScene(const Session& session, const std::string& path)
{
    Scene result;
    const auto& source = session.source(path);
    result.revision = sourceRevision(source);
    if (!session.model(path).supported) return result;
    const json::Decoder decoder(path);
    auto root = decoder.parse(std::as_bytes(std::span(source)));
    if (!root || !root->is_object()) return result;
    const auto size = root->find("size");
    if (size != root->end() && size->is_object() && size->contains("width") && size->contains("height")) {
        int w = 0, h = 0;
        if (decoder.readInteger(size->at("width"),"width",1,room::maxRoomSize,w) &&
            decoder.readInteger(size->at("height"),"height",1,room::maxRoomSize,h))
            result.size = {static_cast<float>(w),static_cast<float>(h)};
    }
    const bool ui=classify(path)==Kind::Interface;
    if (ui) {
        const auto env=environment(session,Json::object());
        result.size={float(env.screen.width),float(env.screen.height)};
        result.pixelPerfect=env.snap;
        auto& plane=result.planes.emplace_back();
        plane.path=path;
        if (root->contains("position")) {
            Vec2 p{};
            if (decoder.readPoint(root->at("position"),"position",p)) plane.origin=p;
        }
        if (root->contains("order")) {
            const auto& order=root->at("order");
            if (order.is_number_integer() && (!order.is_number_unsigned() ||
                order.get<std::uint64_t>()<=std::uint64_t(INT64_MAX))) plane.order=order.get<std::int64_t>();
        }
        plane.modal=root->contains("modal") && root->at("modal")==true;
    }
    PreviewResources resources(session,ui);
    for (const auto& group : ui ? roomCollections().first(2) : roomCollections()) {
        const Json::json_pointer key(group.pointer);
        if (!root->contains(key)) continue;
        const auto& list = root->at(key);
        if (!list.is_array()) continue;
        for (std::size_t i = 0; i < std::min(group.limit,list.size()); ++i) {
            auto& e = result.elements.emplace_back();
            e.collection = group.pointer;
            e.pointer = e.collection + "/" + std::to_string(i);
            auto value = list[i];
            if (!value.is_object()) { e.note = "Expected an object. Repair in JSON."; continue; }
            if (value.contains("id") && value.at("id").is_string()) e.id = value.at("id").get<std::string>();
            value.erase("id");
            e.signature = sourceRevision(value.dump());
            if (e.collection == "/layers" || e.collection == "/objects" || e.collection == "/actors") {
                if (ui) {
                    for (auto k : {"depth","depth_line","interaction","parallax","zoom_factor","light_map_enabled","perspective_scale"})
                        value.erase(k);
                    e.interactive=!value.contains("interactive") || value.at("interactive")!=false;
                    e.blocks=value.contains("blocks_picking") && value.at("blocks_picking")==true;
                }
                readFeatures(e,value);
                readArtwork(e,value,session.index());
                if (ui && e.write && e.form==Form::Marker) {
                    e.capabilities.scale=e.capabilities.rotate=e.capabilities.flip=true;
                }
                for (auto k : {"interaction","speech","depth_line","parallax","zoom_factor","perspective_scale"})
                    value.erase(k);
                value.erase("hit_area");
                value.erase("light_map_enabled");
                value["id"] = e.id;
                if (e.write && e.form != Form::Sprite && e.form != Form::Marker) {
                    if (auto status = resources.resolve(e,value); !status) {
                        e.placeholder = true;
                        e.note = status.error().message;
                    } else if (e.form==Form::Actor && e.features) {
                        if (list[i].contains("hit_area")) e.features->hit=shapeOf(list[i].at("hit_area"),ShapeKind::Hit);
                        if (list[i].contains("light_map_enabled") && list[i].at("light_map_enabled").is_boolean())
                            e.features->lit=list[i].at("light_map_enabled").get<bool>();
                    }
                }
            }
            else readFeatures(e,value);
        }
    }
    if (ui) result.projectInterfaces();
    return result;
}
const Element* Scene::find(std::string_view key) const
{
    auto it = std::ranges::find(elements,key,&Element::pointer);
    return it == elements.end() ? nullptr : &*it;
}
void Selection::reconcile(const Scene& before, const Scene& after)
{
    if (before.revision == after.revision || (selected.empty() && hidden.empty() && locked.empty())) return;
    // Match unique IDs within a collection, then unique unchanged bodies for
    // renames. Never reuse an old index in an ambiguous collection.
    using Table = std::map<std::pair<std::string,std::string>,const Element*>;
    Table oldIds, ids, oldBodies, bodies;
    auto populate = [](const Scene& scene, Table& names, Table& shapes) {
        for (const auto& e : scene.elements) {
            if (e.contextual()) continue;
            if (!e.id.empty() && !names.emplace(std::pair{e.collection,e.id},&e).second)
                names[{e.collection,e.id}] = nullptr;
            auto shape = std::pair{e.collection,std::to_string(e.signature)};
            if (!shapes.emplace(shape,&e).second) shapes[shape] = nullptr;
        }
    };
    populate(before,oldIds,oldBodies);
    populate(after,ids,bodies);
    auto remap = [&](Keys& keys) {
        Keys fresh;
        for (const auto& e : before.elements) if (keys.contains(e.pointer)) {
            const auto name = std::pair{e.collection,e.id};
            const auto shape = std::pair{e.collection,std::to_string(e.signature)};
            auto* next = oldIds[name] ? ids[name] : nullptr;
            auto* renamed = oldBodies[shape] ? bodies[shape] : nullptr;
            if (next && renamed && next != renamed) continue;
            if (!next && renamed && (!oldIds[{e.collection,renamed->id}] || e.id == renamed->id)) next = renamed;
            if (next) fresh.insert(next->pointer);
        }
        keys.swap(fresh);
    };
    remap(selected); remap(hidden); remap(locked);
}

bool Capabilities::permits(const Placement& a, const Placement& b) const
{
    return (move || a.position == b.position) && (scale || a.scale == b.scale) &&
           (rotate || a.rotation == b.rotation) && (pivot || a.pivot == b.pivot) &&
           (flip || (a.flipX == b.flipX && a.flipY == b.flipY));
}

Capabilities Selection::common(const Scene& scene) const
{
    Capabilities result{true,true,true,true,true};
    std::size_t count = 0;
    for (const auto& e : scene.elements) if (selected.contains(e.pointer)) {
        if (e.contextual() || !e.write || locked.contains(e.pointer)) return {};
        result.move &= e.capabilities.move;
        result.scale &= e.capabilities.scale;
        result.rotate &= e.capabilities.rotate;
        result.flip &= e.capabilities.flip;
        result.pivot &= e.capabilities.pivot;
        ++count;
    }
    return count && count == selected.size() ? result : Capabilities{};
}

void Selection::pick(const Scene& scene, Vec2 point, bool toggle, bool cycle)
{
    auto order = scene.order(nullptr,hidden);
    std::vector<std::string> hits;
    for (auto i = order.rbegin(); i != order.rend(); ++i)
        if (!(*i)->contextual() && !hidden.contains((*i)->pointer) && !locked.contains((*i)->pointer) && (*i)->contains(point))
            hits.push_back((*i)->pointer);
    std::size_t n = 0;
    if (cycle) for (std::size_t i = 0; i < hits.size(); ++i)
        if (selected.contains(hits[i])) { n = (i+1) % hits.size(); break; }
    if (!toggle) selected.clear();
    if (!hits.empty() && !selected.erase(hits[n])) selected.insert(hits[n]);
}
void Selection::marquee(const Scene& scene, Vec2 start, Vec2 end, bool additive)
{
    if (!additive) selected.clear();
    for (auto* e : scene.order())
        if (!e->contextual() && !hidden.contains(e->pointer) && !locked.contains(e->pointer) && e->intersects(start,end))
            selected.insert(e->pointer);
}

bool Gesture::begin(const std::shared_ptr<Document>& doc, const Scene& scene, const Selection& selection)
{
    cancel();
    if (!doc || doc->conflict || doc->missing || !doc->model.supported || scene.revision != sourceRevision(doc->text))
        return false;
    gridOrigin=scene.origin();
    allowed = selection.common(scene);
    if (!allowed.any()) return false;
    for (const auto& e : scene.elements) if (selection.selected.contains(e.pointer)) {
        writers.emplace(e.pointer,e.write);
        original.emplace(e.pointer,e.placement);
    }
    if (original.empty() || original.size() != selection.selected.size()) { cancel(); return false; }
    owner = doc;
    revision = scene.revision;
    path = doc->path;
    preview = original;
    return true;
}
void Gesture::move(Vec2 delta, int spacing)
{
    if (!allowed.move || original.empty()) return;
    if (spacing > 0) {
        const auto anchor = gridOrigin+original.begin()->second.position;
        delta = Viewport::snap(anchor + delta,spacing) - anchor;
    }
    for (const auto& [key,p] : original) preview.at(key).position = p.position + delta;
}

Status Gesture::commit(Session& session)
{
    const auto doc = owner.lock();
    if (!doc || !session.documents().contains(path) || session.documents().at(path) != doc ||
        doc->path != path || doc->conflict || doc->missing || revision != sourceRevision(doc->text))
        return makeError(ErrorCode::InvalidState,"Document changed. Start the edit again.");
    // Collect non-overlapping scalar or vector replacements against one source
    // snapshot. Insert omitted properties together, without rewriting the object.
    if (preview.size() != original.size())
        return makeError(ErrorCode::InvalidArgument,"Incomplete selection.");
    std::map<std::string,Members> changes;
    for (const auto& [key,p] : preview) {
        const auto start = original.find(key);
        if (start == original.end() || !allowed.permits(start->second,p))
            return makeError(ErrorCode::InvalidArgument,"Unsupported transform for this selection.");
        if (start->second == p) continue;
        auto members = writers.at(key)(start->second,p);
        if (!members) return std::unexpected(members.error());
        if (!members->empty()) changes.emplace(key,std::move(*members));
    }
    if (changes.empty()) { cancel(); return {}; }
    // A caller can supply a custom adapter. For visual scenes, check both its
    // requested placement and encoded members against the actual source.
    if (visualDocument(classify(path))) {
        const auto room = readScene(session,path);
        std::size_t verified = 0;
        for (const auto& e : room.elements) {
            auto change = changes.find(e.pointer);
            if (change == changes.end()) continue;
            const auto& next = preview.at(e.pointer);
            if (!e.write || e.placement != original.at(e.pointer) || !e.capabilities.permits(e.placement,next))
                return makeError(ErrorCode::InvalidState,"Placement changed or unsupported. Retry the edit.");
            auto expected = e.write(e.placement,next);
            if (!expected || expected->size() != change->second.size())
                return makeError(ErrorCode::InvalidArgument,"Unsupported room placement edit.");
            const json::Decoder decoder(e.pointer);
            for (const auto& [key,value] : change->second) {
                if (!expected->contains(key)) return makeError(ErrorCode::InvalidArgument,"Unsupported placement property.");
                if (expected->at(key) == value) continue;
                auto supplied = decoder.parse(std::as_bytes(std::span(value)));
                auto standard = decoder.parse(std::as_bytes(std::span(expected->at(key))));
                if (!supplied || !standard || *supplied != *standard)
                    return makeError(ErrorCode::InvalidArgument,"Invalid placement encoding.");
            }
            if (auto depth=movedDepth(e.depth,e.features && !e.features->depth.points.empty(),
                                      e.placement.position.y,next.position.y)) {
                if (std::abs(*depth) > room::maxEntityDepth)
                    return makeError(ErrorCode::InvalidArgument,"Move would exceed the depth limit.");
                change->second["depth"] = Json(*depth).dump();
            }
            ++verified;
        }
        if (verified != changes.size()) return makeError(ErrorCode::InvalidState,"Invalid placement selection.");
    }
    struct Patch { std::size_t end; std::string replacement; };
    std::map<std::size_t,Patch> edits;
    std::map<std::string,std::size_t> ends;
    const auto& fields = doc->model.fields;
    for (const auto& f : fields) {
        if (f.type == Value::Object && changes.contains(f.pointer)) ends[f.pointer] = f.end-1;
        auto it = changes.find(fields[f.parent].pointer);
        if (it == changes.end()) continue;
        auto member = it->second.find(f.name);
        if (member == it->second.end()) continue;
        edits.emplace(f.begin,Patch{f.end,member->second});
        it->second.erase(member);
    }
    if (ends.size() != changes.size()) return makeError(ErrorCode::InvalidState,"Missing element.");
    for (const auto& [key,added] : changes) if (!added.empty()) {
        std::string insert;
        for (const auto& [name,value] : added) insert += ", " + quote(name) + ": " + value;
        const auto offset = ends.at(key);
        edits.emplace(offset,Patch{offset,std::move(insert)});
    }
    std::string output;
    std::size_t cursor = 0;
    for (const auto& [begin,patch] : edits) {
        if (cursor > begin) return makeError(ErrorCode::InvalidArgument,"Overlapping visual edits.");
        output.append(doc->text,cursor,begin-cursor);
        output += patch.replacement;
        cursor = patch.end;
    }
    output.append(doc->text,cursor);
    if (output.size() > textLimit || !analyse(path,output).supported)
        return makeError(ErrorCode::InvalidArgument,"Edit exceeds document limits.");
    auto result = session.edit(path,std::move(output));
    cancel();
    return result;
}
} // namespace schuimm::editor::visual
