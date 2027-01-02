#pragma once

#include "Editor/Resources.h"
#include "Core/Common/Transform2D.h"
#include <array>
#include <set>
#include <span>

namespace schuimm::editor::visual {
// View coordinates are render-target pixels. The host maps logical client
// positions through framebuffer size and the presentation rectangle first.
struct Viewport {
    Vec2 center{}, extent{};
    float zoom = 1, minimum = 0.001f, maximum = 64;
    Transform2D view() const;
    Vec2 document(Vec2 client) const;
    void magnify(float factor, Vec2 client);
    void fit(Vec2 size, float margin);
    void pan(Vec2 delta);
    static Vec2 snap(Vec2 point, int spacing);
    float gridStep(int spacing, float minimumPixels) const;
};

// Only an explicit reference attached to a depth line needs rewriting on a vertical move.
std::optional<float> movedDepth(std::optional<float> depth,bool line,float fromY,float toY);
struct Placement {
    Vec2 position{}, scale{1,1}, pivot{};
    float rotation = 0;
    bool flipX = false, flipY = false;
    Transform2D transform() const;
    friend bool operator==(const Placement&, const Placement&) = default;
};

struct Capabilities {
    bool move = false, scale = false, rotate = false, flip = false, pivot = false;
    bool numeric() const { return move || scale || rotate || pivot; }
    bool any() const { return numeric() || flip; }
    bool permits(const Placement& before, const Placement& after) const;
};

// Adapters encode only changed members. The shared transaction owns all
// source offsets, validation of allowed changes and atomic publication.
using Members = std::map<std::string,std::string>;
using Writer = Result<Members> (*)(const Placement&, const Placement&);

struct Features;
struct Appearance;
enum class Form { None, Sprite, Animated, Actor, Text, Marker };
struct Element {
    int plane=0; // 0 is the edited scene, positive indices are other interfaces, -1 is the room backdrop.
    bool sampleItem=false, sample=false, interactive=true, blocks=false;
    Vec2 sampleSize{},samplePixels{},authoredSize{};
    bool imageSample() const { return sampleSize.x>0; }
    bool contextual() const { return plane!=0 || sampleItem; }
    Form form = Form::None;
    std::shared_ptr<Appearance> appearance;
    Vec2 offset{};
    std::string pointer, collection, id, artwork, note;
    std::uint64_t signature = 0; // Canonical element without its identifier.
    Placement placement;
    void previewPlacement(const Placement& next);
    Vec2 size{32,32};
    std::optional<float> depth;
    float opacity = 1;
    std::uint32_t tint = 0xffffffff;
    Capabilities capabilities;
    Writer write = nullptr;
    bool visible = true, placeholder = false;
    std::shared_ptr<Features> features;
    Transform2D projection{};
    float perspective = 1;
    std::array<float,3> light{1,1,1};
    RectF artworkRect() const { return {offset.x,offset.y,size.x,size.y}; }
    Transform2D artworkTransform() const;
    bool contains(Vec2 point) const;
    std::array<Vec2,4> corners() const;
    bool intersects(Vec2 a, Vec2 b) const;
};

// Whether a parallelogram, such as transformed artwork, touches the rectangle between two corners.
bool quadIntersects(const std::array<Vec2,4>& quad, Vec2 a, Vec2 b);

struct Collection { const char* pointer; const char* title; std::size_t limit; };
std::span<const Collection> roomCollections();
using Keys = std::set<std::string>;
struct InterfacePlane {
    std::string path;
    Vec2 origin{};
    std::int64_t order=0;
    bool modal=false;
};
struct Scene {
    Vec2 size{};
    std::uint64_t revision = 0;
    std::vector<Element> elements;
    std::vector<InterfacePlane> planes{};
    bool pixelPerfect=false;
    Vec2 backgroundSize{};
    std::vector<std::string> previewWarnings{};
    Vec2 origin() const { return planes.empty() ? Vec2{} : planes.front().origin; }
    void projectInterfaces();
    std::vector<const Element*> interfaceOrder(const Keys& hidden) const;
    const Element* find(std::string_view pointer) const;
    std::vector<const Element*> order(std::string* conflict = nullptr, const Keys& hidden = {}, std::string* boundary = nullptr) const;
};
bool visualDocument(Kind kind);
Scene readScene(const Session&,const std::string&);
Scene readRoom(const Session& session, const std::string& path);

// Keys are only valid within one snapshot. Reconcile before using them in
// another revision, including after reload, undo and structural JSON edits.
struct Selection {
    Keys selected, hidden, locked;
    void reconcile(const Scene& before, const Scene& after);
    Capabilities common(const Scene& scene) const;
    void pick(const Scene& scene, Vec2 point, bool toggle, bool cycle);
    void marquee(const Scene& scene, Vec2 start, Vec2 end, bool additive);
};

// An interaction is disposable. Only commit touches the session.
struct Gesture {
    std::map<std::string, Placement> preview;
    const auto& initial() const { return original; }
    const auto& capabilities() const { return allowed; }
    const auto& documentPath() const { return path; }
private:
    Capabilities allowed;
    std::map<std::string, Writer> writers;
    std::weak_ptr<Document> owner;
    std::string path;
    std::uint64_t revision = 0;
    Vec2 gridOrigin{};
    std::map<std::string, Placement> original;
public:
    bool begin(const std::shared_ptr<Document>& document, const Scene& scene, const Selection& selection);
    void move(Vec2 delta, int snapSpacing = 0);
    Status commit(Session& session);
    void cancel() { *this = {}; }
};
} // namespace schuimm::editor::visual
