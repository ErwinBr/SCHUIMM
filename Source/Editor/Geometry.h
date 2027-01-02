#pragma once
#include "Editor/Preview.h"
#include "Graphics/Common/Camera2D.h"
#include "Navigation/NavigationMap.h"
#include "Room/EntityProjection.h"
#include "Room/Perspective.h"

namespace schuimm::editor::visual {
enum class ShapeKind { Walk, Region, Hit, Depth, Approach, Speech };
struct Shape {
    ShapeKind kind = ShapeKind::Walk;
    bool rectangle = false, inherited = false;
    std::vector<Vec2> points; // Opposite corners for a rectangle, otherwise authored order.
    std::string direction;
    bool malformed=false; // No usable coordinates. Preserve the source until explicitly repaired.
    bool closed() const;
    std::string defect(Vec2 roomSize) const;
    std::vector<Vec2> outline() const;
    void move(Vec2 delta);
    void resize(int handle, Vec2 point);
    json::Json encode() const;
};
struct Features {
    Shape hit{ShapeKind::Hit,false,false,{},{}}, depth{ShapeKind::Depth,false,false,{},{}};
    Shape approach{ShapeKind::Approach,false,false,{},{}}, speech{ShapeKind::Speech,false,false,{},{}};
    bool perspective = false, lit = false;
    Vec2 parallax{1,1};
    float zoomFactor = 1;
};
Result<std::string> editedSource(const Document&,const json::Json& next);
void readFeatures(Element&,const json::Json&);
Transform2D shapeTransform(const Element&, ShapeKind);
Vec2 speechAnchor(const Element&);
struct Environment {
    Extent2D screen{};
    bool snap = false;
    room::RoomCamera initial;
    std::optional<room::ScaleMap> scale;
    std::map<std::string,std::string> lights;
    std::string light;
    Camera2D camera(Vec2 size) const;
};
Environment environment(const Session&, const json::Json&);
void evaluate(Scene&,const room::Perspective&,const room::EnvironmentMap*,const Camera2D*);
using Map = std::shared_ptr<const navigation::NavigationMap>;
Result<Map> navigationMap(const json::Json& snapshot);
struct Route {
    Vec2 destination;
    navigation::NavigationPath path;
};
Result<Route> route(const Map&,Vec2 start,Vec2 target,navigation::DestinationPolicy);
inline constexpr auto walks = "/navigation/walkable_areas";
inline constexpr auto regions = "/regions";
json::Json roomSource(std::string_view text);
Shape shapeOf(const json::Json&, ShapeKind);
std::string memberName(ShapeKind);
// Explorer keys are editor-only. Point rows are materialised on expansion.
enum class NodeKind { Environment, Camera, Perspective, Lighting, Linear, Texture, Light,
                      Collection, Element, Geometry, Point, ScalePoint,
                      SheetPage, SheetGrid, SheetCell, SheetSprite,
                      AnimationClip, AnimationAlias, RigNode, RigAlias };
inline constexpr auto sheetPages="/pages";
inline constexpr auto sheetGrids="/grids";
inline constexpr auto sheetSprites="/sprites";
inline constexpr auto cameraNode="/environment/camera";
inline constexpr auto perspectiveNode="/environment/perspective";
inline constexpr auto lightingNode="/environment/lighting";
inline constexpr auto mapNode="/environment/perspective/map";
struct RoomNode {
    NodeKind kind;
    std::string key, parent, owner, label;
    std::optional<ShapeKind> shape{};
    int index=-1;
    bool malformed=false;
    std::string note{}; // Shown behind the label, and no part of the name.
    bool deletable() const;
    bool renameable() const;
};
struct RoomTree {
    std::vector<RoomNode> rows;
    std::map<std::string,std::size_t> lookup;
    std::map<std::string,std::vector<Vec2>> points;
    std::optional<RoomNode> find(const std::string& key) const;
    std::string afterDelete(const RoomNode&) const;
    std::string reconcile(const RoomNode&,const RoomTree& next,const std::string& owner) const;
};
RoomTree roomTree(const json::Json&,bool ui=false);
std::string pointKey(const std::string& parent,std::size_t index);
// An immutable decode tied to a specific project input. Workers own no UI or document.
struct MapImage {
    std::string file;
    std::uint64_t revision;
    std::shared_ptr<const room::EnvironmentMap> data;
};
Result<MapImage> loadMap(const Project&,const std::string&,std::uint64_t,bool grey);
class RoomEdit {
public:
    RoomEdit(const std::shared_ptr<Document>&,const Selection&);
    const auto& source() const { return root; }
    // A named area is appended at the collection pointer, updated at its item pointer.
    Result<Keys> renameArea(Session&,const std::string& key,const std::string& id) const;
    Result<Keys> area(Session&, const std::string&, const Shape&, const std::string& id) const;
    Result<Keys> erase(Session&) const;
    Status geometry(Session&, const std::string&, ShapeKind, const Shape*) const;
    Status interfaceSpeech(Session&,const std::string& key,const std::string& field,const json::Json&) const;
    Status interfaceProperty(Session&,const std::string&,const json::Json&) const;
    Status setting(Session&, const std::string&, const json::Json&, const MapImage* verified = nullptr) const;
    Status light(Session&,const std::string& oldName,const std::string& name,const std::string& file,bool clearInitial) const;
private:
    Status commit(Session&,const json::Json&) const;
    std::weak_ptr<Document> document;
    std::string path;
    std::uint64_t revision;
    Selection selection;
    json::Json root;
};
} // namespace schuimm::editor::visual
