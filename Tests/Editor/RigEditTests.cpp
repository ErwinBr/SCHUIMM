// Rig editing in the editor core: the projection of unfinished and broken rigs, its agreement with the
// runtime, and every RigEdit operation.
#include "Editor/Rigs.h"
#include "Animation/AnimationPlayer.h"
#include "Animation/AnimationRecords.h"
#include "Animation/KeyframeClipBinary.h"
#include "Animation/KeyframeClipLoader.h"
#include "Editor/Build.h"
#include "Core/Image/Image.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Resource/Image/ImageEncoder.h"
#include "TestFramework.h"

#include <chrono>
#include <random>
#include <thread>

using namespace schuimm;
using namespace schuimm::editor;
using namespace schuimm::editor::visual;
using animation::NodeProperty;
using json::Json;

namespace {
const std::string rigPath="Actors/Puppet/puppet.rig.json";
const std::string sheetPath="Actors/Puppet/puppet.sprites.json";
// The arm comes before its parent. 0 root, 1 arm, 2 torso, 3 head, 4 hat, 5 leg
const std::string typical=R"({
  "version": 1,
  "spritesheets": { "p": "Actors/Puppet/puppet.sprites.json" },
  "nodes": [
    { "name": "root" },
    { "name": "arm", "parent": "torso", "position": [-8, -23], "rotation": 8, "draw_order": -1, "sprite": { "sheet": "p", "sprite": "arm" } },
    { "name": "torso", "parent": "root", "position": [0, -14.50], "scale": [2, -1], "sprite": { "sheet": "p", "sprite": "torso" } },
    { "name": "head", "parent": "torso", "position": [0, -25], "rotation": 450, "opacity": 0.5, "tint": "#ff8000", "sprite": { "image": "Art/prop.png", "pivot": [4, 2] } },
    { "name": "hat", "parent": "head", "flip_x": true, "visible": false, "sprite": { "image": "Art/prop.png", "source": [1, 2, 10, 8] } },
    { "name": "leg", "scale": [0, 1], "sprite": { "sheet": "p", "sprite": "turn" } }
  ]
})";
struct Puppet {
    std::string base=path::join(EDITOR_TEST_ROOT,"rig-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::optional<Project> project;
    std::optional<Session> session;
    std::shared_ptr<Document> doc;
    std::shared_ptr<SheetStore> store=std::make_shared<SheetStore>();

    explicit Puppet(const std::string& text=typical)
    {
        REQUIRE(fs::createDirectory(base,true));
        project=*createProject({base,"Adventure","game"});
        for (const auto& [file,size] : std::map<std::string,Extent2D>{{"Art/body.png",{64,32}},{"Art/extra.png",{40,40}},{"Art/prop.png",{30,20}},{"Art/small.png",{6,6}}}) {
            const auto bytes=encodePng(*Image::create(size));
            REQUIRE(bytes.has_value());
            put(file,*bytes);
        }
        // Two texture pages, and a cell with a pivot of its own.
        put(sheetPath,R"({"version":1,"pages":{"a":"Art/body.png","b":"Art/extra.png"},
            "grids":[{"page":"a","origin":[0,0],"cell_size":[16,16],"columns":2,"rows":1,"pivot":[8,16],"names":["arm","torso"],"pivots":{"arm":[-3.5,15]}}],
            "sprites":{"turn":{"page":"b","source":[4,4,30,36],"pivot":[15,40]}}})");
        put("Actors/Puppet/other.sprites.json",R"({"version":1,"pages":{"a":"Art/body.png"},"sprites":{"arm":{"page":"a","source":[0,0,8,8]},"wing":{"page":"a","source":[8,0,8,8]}}})");
        put(rigPath,text);
        session.emplace(*project,path::join(base,"Recovery"));
        REQUIRE(session->refresh());
        doc=*session->open(rigPath);
    }
    void put(const std::string& file,std::span<const std::byte> bytes)
    {
        const auto disk=path::join(project->assetRoot(),file);
        REQUIRE(fs::createDirectories(std::string(path::parent(disk))));
        REQUIRE(fs::writeFileAtomically(disk,bytes));
    }
    void put(const std::string& file,std::string_view text) { put(file,std::as_bytes(std::span(text))); }
    Session& s() { return *session; }
    RigView view() { return readRig(*session,rigPath,*store); }
    RigEdit edit() { return {*session,doc,store}; }
    Json json() { return roomSource(doc->text); }
    Json node(int i) { return json()["nodes"][std::size_t(i)]; }
    Result<animation::Rig> runtime() { return decodeRigSource(*session,rigPath,doc->text); }
    void set(const std::string& text) { REQUIRE(session->edit(rigPath,text)); }
    // One change, committed. Returns the message of the first failure.
    std::string apply(const std::function<Status(RigEdit&)>& change)
    {
        auto next=edit();
        if (auto done=change(next); !done) return done.error().message;
        const auto done=next.commit(*session);
        return done ? "" : done.error().message;
    }
    // Accepts a change, and takes it back.
    std::string tried(const std::function<Status(RigEdit&)>& change)
    {
        const auto before=doc->text;
        const auto failure=apply(change);
        if (failure.empty() && doc->text!=before) REQUIRE(session->undo());
        REQUIRE(doc->text==before);
        return failure;
    }
    std::vector<std::string> drawn() // By the runtime.
    {
        const auto rig=runtime();
        REQUIRE(rig.has_value());
        animation::Pose pose;
        pose.evaluate(*rig,{});
        std::vector<std::string> out;
        for (const auto i : pose.drawOrder()) out.push_back(rig->nodes[i].name);
        return out;
    }
};
template<class T> Status done(const Result<T>& result) { return result ? Status{} : Status(std::unexpected(result.error())); }
using List=std::vector<std::string>;
List names(const RigView& view)
{
    List out;
    for (const auto& node : view.nodes) out.push_back(node.name+(node.above ? "<"+view.nodes[std::size_t(*node.above)].name : ""));
    return out;
}
std::string chain(int nodes)
{
    Json root={{"version",1},{"nodes",Json::array()}};
    for (int i=0;i<nodes;++i) {
        root["nodes"].push_back({{"name","n"+std::to_string(i)}});
        if (i) root["nodes"].back()["parent"]="n"+std::to_string(i-1);
    }
    return root.dump();
}
} // namespace

SCHUIMM_TEST(Rigs_FromNothingToAFinishedRig)
{
    Puppet t(initialSource(Kind::Rig,""));
    auto view=t.view();
    CHECK(view.readable && view.nodes.empty() && view.issues.empty() && view.incomplete.contains("node"));
    CHECK(!t.apply([](auto& e){return done(e.add({},"1st"));}).empty());
    CHECK_EQ(t.apply([](auto& e){return done(e.add({},"root"));}),std::string{});
    CHECK(!t.apply([](auto& e){return done(e.add({},"root"));}).empty());
    CHECK(t.runtime().has_value()); // No artwork is needed.
    CHECK(t.node(0)==(Json{{"name","root"}}));
    // The name comes from the artwork, and the spritesheet gets one too.
    CHECK_EQ(t.apply([](auto& e){return done(e.add(0,"",Artwork2D{sheetPath,"arm",{},{},{}}));}),std::string{});
    CHECK_EQ(t.apply([](auto& e){return done(e.add(1,"",Artwork2D{sheetPath,"arm",{},{},{}}));}),std::string{});
    CHECK_EQ(t.apply([](auto& e){return done(e.add({},"",Artwork2D{{},{},"Art/prop.png",RectI{1,1,4,4},{2,2}}));}),std::string{});
    CHECK(names(t.view())==(List{"root","arm<root","arm_2<arm","prop"}));
    CHECK(t.json()["spritesheets"]==(Json{{"puppet",sheetPath}}));
    CHECK(t.node(3)["sprite"]==(Json{{"image","Art/prop.png"},{"source",{1,1,4,4}},{"pivot",{2,2}}}));
    REQUIRE(t.runtime().has_value());
    // A missing list is an empty one.
    t.set(R"({"version":1})");
    CHECK(t.view().issues.empty() && !t.view().incomplete.empty());
    CHECK_EQ(t.apply([](auto& e){return done(e.add({}));}),std::string{});
    CHECK(names(t.view())==List{"node"});
}

SCHUIMM_TEST(Rigs_ShowWhatTheGameShows)
{
    // Every kind of value, many shapes of hierarchy, in any order of declaration.
    std::mt19937 random(11);
    auto below=[&](int n) { return int(random()%std::uint32_t(n)); };
    const std::vector<double> angles{0,90,-90,180,270,450,-720,33.5,12345.25},scales{1,-1,0,2,0.5,-3.25,1000,0.001};
    Puppet t;
    auto agree=[&] {
        const auto view=t.view();
        const auto rig=t.runtime();
        REQUIRE(rig.has_value());
        REQUIRE(view.issues.empty() && view.incomplete.empty());
        const auto preview=previewRig(view);
        CHECK(preview.rig.nodes==rig->nodes && preview.rig.evaluationOrder==rig->evaluationOrder);
        animation::Pose mine,game;
        mine.evaluate(preview.rig,{});
        game.evaluate(*rig,{});
        CHECK(std::ranges::equal(mine.drawOrder(),game.drawOrder()) && mine.bounds()==game.bounds());
        const RigScene scene(view);
        REQUIRE(scene.parts().size()==game.drawOrder().size());
        for (std::size_t k=0;k<scene.parts().size();++k) {
            const auto& part=scene.parts()[k];
            const auto i=game.drawOrder()[k];
            CHECK(part.node==int(i) && *part.sprite==*rig->nodes[i].restSprite && part.transform==game.spriteTransform(i) &&
                  part.opacity==game.nodes()[i].opacity && part.tint==game.nodes()[i].tint);
        }
        for (std::size_t i=0;i<rig->nodes.size();++i) CHECK(preview.nodes[i]==int(i) && mine.nodes()[i].world==game.nodes()[i].world && mine.nodes()[i].valid==game.nodes()[i].valid);
    };
    agree();
    CHECK(t.view().nodes[1].drawing->pivot==(Vec2{-3.5f,15}) && t.view().nodes[5].drawing->image.string()=="Art/extra.png");
    for (int round=0;round<60;++round) {
        const int n=1+below(40);
        std::vector<int> place(static_cast<std::size_t>(n));
        for (int i=0;i<n;++i) place[std::size_t(i)]=i;
        std::ranges::shuffle(place,random);
        auto nodes=Json::array();
        for (int i=0;i<n;++i) nodes.push_back(Json::object());
        for (int i=0;i<n;++i) {
            auto& node=nodes[std::size_t(place[std::size_t(i)])];
            node["name"]="n"+std::to_string(i);
            if (i && below(5)) node["parent"]="n"+std::to_string(below(i));
            if (below(2)) node["position"]={below(400)-200,below(99)/4.0};
            if (below(2)) node["rotation"]=angles[std::size_t(below(int(angles.size())))];
            if (below(3)==0) node["scale"]={scales[std::size_t(below(int(scales.size())))],scales[std::size_t(below(int(scales.size())))]};
            if (below(3)==0) node["opacity"]=below(5)/4.0;
            if (below(3)==0) node["tint"]="#40A0ff";
            if (below(5)==0) node["visible"]=false;
            if (below(3)==0) node["flip_x"]=true;
            if (below(3)==0) node["flip_y"]=true;
            if (below(2)) node["draw_order"]=below(5)-2;
            if (below(4)) node["sprite"]=below(2) ? Json{{"sheet","p"},{"sprite",below(2) ? "arm" : "turn"}} : Json{{"image","Art/prop.png"},{"pivot",{below(30),-2.5}}};
        }
        t.set(Json{{"version",1},{"spritesheets",{{"p",sheetPath}}},{"nodes",nodes}}.dump());
        agree();
    }
}

SCHUIMM_TEST(Rigs_Canvas)
{
    // 0 root, 1 arm, 2 torso, 3 head, 4 hat, 5 leg
    Puppet t(R"({"version":1,"spritesheets":{"p":"Actors/Puppet/puppet.sprites.json"},"nodes":[
        {"name":"root"},
        {"name":"arm","parent":"torso","position":[4,-8],"rotation":90,"draw_order":-1,"sprite":{"image":"Art/small.png","pivot":[0,0]}},
        {"name":"torso","parent":"root","scale":[2,1],"opacity":0.5,"tint":"#FF8000","sprite":{"image":"Art/small.png","pivot":[3,6]}},
        {"name":"head","parent":"torso","position":[0,-20],"rotation":45,"opacity":0.5,"sprite":{"image":"Art/small.png","pivot":[3,3]}},
        {"name":"hat","parent":"head","visible":false,"sprite":{"image":"Art/small.png"}},
        {"name":"leg","position":[40,0],"scale":[0,1],"sprite":{"image":"Art/small.png"}}]})");
    using Order=std::vector<int>;
    RigScene scene(t.view());
    auto parts=[&] { Order out; for (const auto& part : scene.parts()) out.push_back(part.node); return out; };
    CHECK(parts()==(Order{1,2,3,5}));
    CHECK(scene.parts()[2].opacity==.25f && scene.parts()[2].tint==scene.parts()[1].tint && scene.parts()[1].tint[2]==0);
    CHECK(scene.origin(1)==(Vec2{8,-8}) && scene.origin(0)==Vec2{} && !scene.origin(6) && !scene.origin(-1));
    // A quarter turn is exact, and the parent is twice as wide.
    CHECK(scene.outline(1)==(std::array<Vec2,4>{Vec2{8,-8},Vec2{8,-2},Vec2{-4,-2},Vec2{-4,-8}}));
    CHECK(scene.outline(4) && !scene.outline(0));
    CHECK(scene.absence(1).empty() && scene.absence(0).empty() && scene.absence(4)=="Not visible in the game." && scene.absence(5).contains("scale of 0"));
    const auto all=scene.bounds();
    CHECK(all.x<-8 && all.y<-22 && all.x+all.width==40 && all.y+all.height==6);

    RigScene::Filter filter;
    filter.origins=false;
    // Front to back, through the real transforms: the corner of a sheared head is not part of it.
    CHECK(scene.pick({1,-3},filter)==(Order{2,1}) && scene.pick({0,-20},filter)==(Order{3}) && scene.pick({5.5f,-23.5f},filter).empty());
    CHECK(scene.pick({40,3},filter).empty() && scene.pick({500,500},filter).empty());
    filter.skipped={2};
    CHECK(scene.pick({1,-3},filter)==(Order{1}));
    filter.skipped.clear();
    std::vector<Vec2> asked;
    filter.solid=[&](const auto& sprite,Vec2 p) { asked.push_back(p); return sprite.pivot.y!=6; };
    CHECK(scene.pick({1,-3},filter)==(Order{1}) && asked.front()==(Vec2{3.5f,3}));
    filter.solid={};
    // Nodes: the nearest one, and first what has no artwork when they are in one place.
    filter.origins=true;
    filter.reach=2;
    CHECK(scene.pick({0,1},filter)==(Order{0,2}) && scene.pick({39,0},filter)==(Order{5}));
    CHECK(scene.pick({0,-20.5f},filter)==(Order{4,3})); // The hat is not visible, but its node can be reached.
    filter.skipped={0,4};
    CHECK(scene.pick({0,1},filter)==(Order{2}));
    filter.skipped.clear();
    CHECK(scene.within({30,-5},{50,5},filter)==Indices{5} && scene.within({50,5},{30,-5},filter)==Indices{5});
    CHECK(scene.within({-100,-100},{100,100},filter)==(Indices{0,1,2,3,4,5}));
    filter.origins=false;
    CHECK(scene.within({5,-24},{9,-23},filter).empty() && scene.within({-100,-100},{100,100},filter)==(Indices{1,2,3}));

    // What stands in the way of one node does not hide the others.
    auto next=t.json();
    next["nodes"][3]["parent"]="neck";
    next["nodes"][2]["visible"]=false;
    next["nodes"][5]["scale"]=Json::array({1000,1000});
    next["nodes"][5]["position"]=Json::array({1048576,0});
    t.set(next.dump());
    scene=RigScene(t.view()); // Parts still point into its own rig.
    CHECK(parts().empty() && !scene.origin(3) && !scene.origin(4) && scene.origin(2) && scene.origin(5));
    CHECK(scene.absence(3).contains("repaired") && scene.absence(4).contains("repaired") && scene.absence(5).contains("far away"));
    CHECK(scene.absence(1)=="Not visible in the game, because of torso.");
    next["nodes"][2].erase("visible");
    t.set(next.dump());
    scene=RigScene(t.view());
    CHECK(parts()==(Order{1,2}) && scene.parts()[0].sprite->image.string()=="Art/small.png");
    CHECK(RigScene{}.parts().empty() && RigScene{}.bounds()==RectF{} && !RigScene{}.outline(0));

    Indices marked;
    toggleMark(marked,{1,2});
    CHECK(markOf(marked,{1,2})==1 && markOf(marked,{1,2,3})==2 && markOf(marked,{3})==0 && markOf(marked,{})==0);
    toggleMark(marked,{1,2,3});
    CHECK(marked==(Indices{1,2,3}));
    toggleMark(marked,{1,2,3});
    CHECK(marked.empty());
}

namespace {
bool close(Vec2 a,Vec2 b,double by) { return length(a-b)<=by; }
Vec2 originOf(Puppet& t,int node) { return RigScene(t.view()).origin(node).value(); }
std::string refusal(const Result<RigGesture>& made) { return made ? std::string{} : made.error().message; }
// Drags and writes, and tells whether the preview showed what the file became.
bool dragged(Puppet& t,RigGesture gesture,Vec2 to,int spacing=0,bool steady=false)
{
    gesture.drag(to,spacing,steady);
    RigScene shown(t.view());
    shown.place(gesture.values());
    auto next=t.edit();
    if (!gesture.write(next) || !next.commit(t.s()) || !t.runtime()) return false;
    const auto view=t.view();
    RigScene after(view);
    for (const auto& node : view.nodes) {
        const auto a=shown.origin(node.index),b=after.origin(node.index);
        if (a.has_value()!=b.has_value() || (a && !close(*a,*b,.01))) return false;
    }
    return true;
}
} // namespace
// 0 root, 1 turned, 2 flat (not uniform, mirrored), 3 deep, 4 leaf, 5 gone (scale 0), 6 child
SCHUIMM_TEST(Rigs_MoveOnTheCanvas)
{
    const std::string nested=R"({"version":1,"nodes":[
        {"name":"root","position":[10,5]},
        {"name":"turned","parent":"root","position":[20,0],"rotation":30},
        {"name":"flat","parent":"turned","position":[5,-5],"scale":[3,-0.5]},
        {"name":"deep","parent":"flat","position":[1,2],"rotation":200,"flip_x":true,"scale":[-1.5,0.7]},
        {"name":"leaf","parent":"deep","position":[4,-3],"rotation":720.5,"draw_order":3,"sprite":{"image":"Art/small.png","pivot":[3,3]}},
        {"name":"gone","position":[-40,0],"scale":[0,1]},
        {"name":"child","parent":"gone","position":[1,1]}]})";
    Puppet t(nested);
    auto start=[&](const Indices& nodes,RigGesture::Kind kind=RigGesture::Kind::Move,Vec2 from={}) {
        const auto view=t.view();
        return RigGesture::start(view,RigScene(view),nodes,kind,from);
    };
    // The node goes along with the pointer, whatever the nodes above it do. Its other values stay as written.
    for (int i : {0,1,2,3,4,5}) {
        const auto before=originOf(t,i);
        auto entry=t.node(i);
        CHECK(dragged(t,*start({i}),{7.25f,-11.5f}));
        CHECK(close(originOf(t,i),before+Vec2{7.25f,-11.5f},.05));
        auto now=t.node(i);
        entry.erase("position");
        now.erase("position");
        CHECK(now==entry);
        REQUIRE(t.s().undo());
        CHECK(t.doc->text==nested); // One step.
    }
    // A node comes along with the one that it is attached to, and is not moved twice.
    {
        auto both=start({1,4});
        both->drag({6,0});
        CHECK(both->values().size()==1 && both->values().contains(1));
        const auto leaf=originOf(t,4);
        CHECK(dragged(t,*both,{6,0}) && close(originOf(t,4),leaf+Vec2{6,0},.05));
        REQUIRE(t.s().undo());
    }
    {
        // Snapping is for the first node, in the rig. The others keep their distance.
        const auto flat=originOf(t,2),gone=originOf(t,5);
        CHECK(dragged(t,*start({2,5}),{3,3},16));
        const auto now=originOf(t,2);
        CHECK(close(now,Viewport::snap(now,16),.05) && close(originOf(t,5)-gone,now-flat,.05));
        REQUIRE(t.s().undo());
    }
    {
        // Back at the start is no change, and writes nothing.
        auto still=start({4});
        still->drag({50,50},16);
        CHECK(still->changed());
        still->drag({},16);
        CHECK(!still->changed() && still->values()==still->original());
        auto next=t.edit();
        CHECK(still->write(next) && next.commit(t.s()) && t.doc->text==nested);
    }
    {
        // A preview can be taken back exactly.
        const auto view=t.view();
        RigScene scene(view);
        const auto shown=*scene.outline(4);
        auto gesture=*start({2});
        gesture.drag({30,30});
        scene.place(gesture.values());
        CHECK(*scene.outline(4)!=shown && scene.parts().size()==1);
        scene.place(gesture.original());
        CHECK(*scene.outline(4)==shown);
    }
    // No inverse: refused, for every kind. The node with the scale itself can be moved, and repaired by typing.
    for (auto kind : {RigGesture::Kind::Move,RigGesture::Kind::Rotate,RigGesture::Kind::Scale})
        CHECK(refusal(start({6},kind)).contains("child cannot be dragged, because the scale above it is 0"));
    CHECK(refusal(start({0,6})).contains("child"));
    CHECK(scaleHandles(t.view(),RigScene(t.view()),6,40).empty() && !scaleHandles(t.view(),RigScene(t.view()),5,40).empty());
    CHECK(refusal(start({})).contains("Select nodes") && refusal(start({9})).contains("Select nodes"));
    CHECK(refusal(start({1,2},RigGesture::Kind::Rotate)).contains("Select one node"));
    auto entry=t.json();
    entry["nodes"][5]["scale"]=Json::array({0.000001,1});
    t.set(entry.dump());
    CHECK(refusal(start({6})).contains("almost 0"));
    entry["nodes"][5]["scale"]=Json::array({0.01,1});
    t.set(entry.dump());
    CHECK(start({6}).has_value());
    entry["nodes"][1]["parent"]="missing";
    t.set(entry.dump());
    CHECK(refusal(start({4})).contains("no usable place"));
}
SCHUIMM_TEST(Rigs_RotateAndScaleOnTheCanvas)
{
    // 0 base (not uniform, mirrored), 1 art, 2 bare
    const std::string written=R"({"version":1,"nodes":[
        {"name":"base","rotation":20,"scale":[2,-0.5]},
        {"name":"art","parent":"base","position":[10,0],"rotation":370,"flip_y":true,"scale":[-1.5,2],"sprite":{"image":"Art/prop.png","pivot":[10,20]}},
        {"name":"bare","parent":"art","position":[3,3],"scale":[1,1]}]})";
    Puppet t(written);
    using Kind=RigGesture::Kind;
    auto start=[&](int node,Kind kind,Vec2 from,const RigHandle& handle={}) {
        const auto view=t.view();
        return *RigGesture::start(view,RigScene(view),{node},kind,from,handle);
    };
    auto parentAt=[&](int node,Vec2 local) { const auto view=t.view(); return RigScene(view).world(*view.nodes[std::size_t(node)].above)->apply(local); };
    auto turn=[&](int node,double from,double to,bool steady=false) {
        const auto centre=t.view().nodes[std::size_t(node)].rest.position;
        auto on=[&](double degrees) { const auto a=float(degrees*3.14159265358979/180); return parentAt(node,centre+Vec2{std::cos(a),std::sin(a)}*25); };
        auto gesture=start(node,Kind::Rotate,on(from));
        for (double a=from;std::abs(a-to)>30;a+=a<to ? 30 : -30) gesture.drag(on(a));
        gesture.drag(on(to),0,steady);
        auto next=t.edit();
        REQUIRE(gesture.write(next));
        REQUIRE(next.commit(t.s()));
        const auto entry=t.node(node);
        if (gesture.changed()) REQUIRE(t.s().undo());
        CHECK(t.doc->text==written);
        CHECK(entry["position"]==t.node(node)["position"] && entry["scale"]==t.node(node)["scale"]);
        return entry.contains("rotation") ? entry["rotation"].get<double>() : 0;
    };
    // In the space of the parent, from the written rotation. Whole turns are kept and can be added.
    CHECK(turn(1,10,55)==415 && turn(1,170,200)==400 && turn(1,0,-400)==-30 && turn(2,0,750)==750);
    CHECK(turn(1,0,40,true)==405 && turn(1,0,.01)==370);
    {
        auto gesture=start(1,Kind::Rotate,parentAt(1,{20,0}));
        gesture.drag(parentAt(1,{10,0})); // On the origin there is no direction.
        CHECK(!gesture.changed());
    }

    // The handle that is dragged stays under the pointer, and the origin where it is.
    auto handles=[&](int node) { const auto view=t.view(); return scaleHandles(view,RigScene(view),node,40); };
    const auto find=[&](int node,bool x,bool y,std::size_t nth=0) {
        for (const auto& h : handles(node)) if (h.x==x && h.y==y && nth--==0) return h;
        REQUIRE(false);
        return RigHandle{};
    };
    // The pivot is on the bottom edge, so that side cannot be dragged, but its corners can.
    CHECK(handles(1).size()==7 && handles(2).size()==3);
    {
        const auto quad=*RigScene(t.view()).outline(1);
        for (const auto& h : handles(1)) if (h.x && h.y) CHECK(std::ranges::any_of(quad,[&](Vec2 corner) { return close(corner,h.point,.001); }));
        for (const auto& h : handles(2)) if (h.x!=h.y) CHECK(std::abs(length(h.point-originOf(t,2))-40)<.01);
    }
    for (const int node : {1,2}) for (const bool x : {true,false}) {
        const auto h=find(node,x,!x);
        const auto origin=originOf(t,node);
        // Along its own axis, half as far again. Then through the origin: mirrored.
        for (const float times : {1.5f,-1.f}) {
            const auto before=t.node(node);
            CHECK(dragged(t,start(node,Kind::Scale,h.point,h),origin+(h.point-origin)*times));
            const auto now=t.node(node);
            CHECK(std::abs(now["scale"][x ? 0 : 1].get<double>()-before["scale"][x ? 0 : 1].get<double>()*double(times))<.002);
            CHECK(now["scale"][x ? 1 : 0]==before["scale"][x ? 1 : 0] && now["position"]==before["position"]);
            CHECK(close(originOf(t,node),origin,.001));
            REQUIRE(t.s().undo());
        }
    }
    for (const bool corner : {true,false}) {
        // A corner keeps the proportions, and a side does with Shift.
        const auto h=find(1,true,corner);
        const auto origin=originOf(t,1);
        CHECK(dragged(t,start(1,Kind::Scale,h.point,h),origin+(h.point-origin)*2,0,!corner));
        CHECK(t.node(1)["scale"]==(Json::array({-3,4})));
        REQUIRE(t.s().undo());
    }
    {
        // Within what the game accepts, however far it goes.
        const auto h=find(1,true,false);
        CHECK(dragged(t,start(1,Kind::Scale,h.point,h),originOf(t,1)+(h.point-originOf(t,1))*1e6f));
        CHECK(std::abs(t.node(1)["scale"][0].get<double>())==animation::maxNodeScale);
        REQUIRE(t.s().undo());
    }
    // A scale of 0 can be dragged open again, also by a corner.
    auto entry=t.json();
    entry["nodes"][1]["scale"]=Json::array({0,0});
    t.set(entry.dump());
    for (const bool corner : {true,false}) {
        const auto h=find(1,true,corner);
        CHECK(close(h.point,originOf(t,1),.001));
        auto gesture=start(1,Kind::Scale,h.point,h);
        gesture.drag(h.point+Vec2{9,4});
        const auto scale=gesture.values().at(1).scale;
        CHECK(scale.x!=0 && (scale.y!=0)==corner);
    }
    CHECK(scaleHandles(t.view(),RigScene(t.view()),9,40).empty() && scaleHandles(t.view(),RigScene(t.view()),2,40).empty());
}

// The rig of the demo, which has many clips, in the DevKit and in the game.
SCHUIMM_TEST(Rigs_TheDemo)
{
    auto demo=loadProject(path::join(ACTOR_ROOT,"ActorDemo.schuimm-project.json"));
    REQUIRE(demo);
    Session s(*demo);
    REQUIRE(s.refresh());
    const auto doc=*s.open(rigPath);
    SheetStore sheets;
    const auto view=readRig(s,rigPath,sheets);
    const auto rig=decodeRigSource(s,rigPath,doc->text);
    REQUIRE(rig.has_value());
    CHECK(view.issues.empty() && view.incomplete.empty() && view.nodes.size()>5);
    const auto preview=previewRig(view);
    CHECK(preview.rig.nodes==rig->nodes && preview.rig.evaluationOrder==rig->evaluationOrder);
}

SCHUIMM_TEST(Rigs_NamesAndParents)
{
    Puppet t;
    CHECK(names(t.view())==(List{"root","arm<torso","torso<root","head<torso","hat<head","leg"}));
    CHECK(t.view().children({})==(std::vector<int>{0,5}) && t.view().children(2)==(std::vector<int>{1,3}));
    CHECK(branchOf(t.view(),{2})==(Indices{1,2,3,4}));
    // The children follow a rename, and nothing else changes.
    auto edit=t.edit();
    REQUIRE(edit.rename(2,"body"));
    CHECK(edit.renamed()==(std::map<std::string,std::string>{{"torso","body"}}) && edit.removed().empty());
    REQUIRE(edit.commit(t.s()));
    CHECK(names(t.view())==(List{"root","arm<body","body<root","head<body","hat<head","leg"}));
    CHECK(t.doc->text.contains("[0, -14.50]"));
    REQUIRE(t.runtime().has_value());
    REQUIRE(t.s().undo());
    CHECK(t.doc->text==typical);
    for (const auto* name : {"head","","2nd","a b"}) CHECK(!t.tried([&](auto& e){return e.rename(2,name);}).empty());

    // Only the parent changes, whatever it does to the place of the node.
    const auto head=t.node(3);
    CHECK_EQ(t.apply([](auto& e){return e.reparent({3},5);}),std::string{});
    auto moved=head;
    moved["parent"]="leg";
    CHECK(t.node(3)==moved && names(t.view())==(List{"root","arm<torso","torso<root","head<leg","hat<head","leg"}));
    CHECK_EQ(t.apply([](auto& e){return e.reparent({3},{});}),std::string{});
    moved.erase("parent");
    CHECK(t.node(3)==moved);
    REQUIRE(t.s().undo());
    REQUIRE(t.s().undo());
    CHECK(t.doc->text==typical);
    CHECK_EQ(t.apply([](auto& e){return e.reparent({2},0);}),std::string{}); // Where it is.
    CHECK(t.doc->text==typical);
    // No cycles.
    CHECK(t.tried([](auto& e){return e.reparent({2},2);}).contains("itself"));
    CHECK(t.tried([](auto& e){return e.reparent({0},4);}).contains("below"));
    CHECK(t.tried([](auto& e){return e.reparent({1,0},3);}).contains("below"));
    CHECK(!t.tried([](auto& e){return e.reparent({9},3);}).empty());
    // A node stays on a parent that moves along.
    CHECK_EQ(t.apply([](auto& e){return e.reparent({2,3,4},5);}),std::string{});
    CHECK(names(t.view())==(List{"root","arm<torso","torso<leg","head<torso","hat<head","leg"}));
}

SCHUIMM_TEST(Rigs_ExplorerRows)
{
    Puppet t;
    auto rows=[](const RoomTree& tree) {
        List out;
        for (const auto& row : tree.rows) out.push_back(row.key+" "+row.label+(row.parent.empty() ? "" : "<"+row.parent)+(row.malformed ? "!" : ""));
        return out;
    };
    const auto tree=rigTree(t.view());
    CHECK(rows(tree)==(List{"/spritesheets Spritesheets","/spritesheets/p p</spritesheets","/nodes Nodes","/nodes/0 root</nodes","/nodes/2 torso</nodes/0",
        "/nodes/1 arm</nodes/2","/nodes/3 head</nodes/2","/nodes/4 hat</nodes/3","/nodes/5 leg</nodes"}));
    const auto node=tree.find("/nodes/4"),alias=tree.find("/spritesheets/p");
    CHECK(node->kind==NodeKind::RigNode && node->renameable() && node->deletable() && alias->kind==NodeKind::RigAlias && alias->renameable() && alias->deletable());
    CHECK(hasChildren(Kind::Rig) && freeAlias(t.view().aliases,"Art/p.sprites.json")=="p_2");

    // After an edit every row is where its name is.
    auto after=[&](const std::function<void(Json&)>& change) {
        auto root=t.json();
        change(root);
        t.set(root.dump());
        const auto out=followRig(tree,rigTree(t.view()));
        REQUIRE(t.s().undo());
        return out;
    };
    auto at=[](const std::map<std::string,std::string>& places,const std::string& key) { const auto it=places.find(key); return it==places.end() ? std::string("gone") : it->second; };
    const auto same=after([](Json& root) { root["nodes"][2]["rotation"]=5; });
    CHECK(same.size()==tree.rows.size() && std::ranges::all_of(same,[](const auto& place) { return place.first==place.second; }));
    const auto renamed=after([](Json& root) { root["nodes"][3]["name"]="skull"; root["nodes"][4]["parent"]="skull"; root["spritesheets"]={{"q",sheetPath}}; });
    CHECK(at(renamed,"/nodes/3")=="/nodes/3" && at(renamed,"/nodes/4")=="/nodes/4" && at(renamed,"/spritesheets/p")=="/spritesheets/q");
    const auto fewer=after([](Json& root) { root["nodes"].erase(1); });
    CHECK(at(fewer,"/nodes/1")=="gone" && at(fewer,"/nodes/2")=="/nodes/1" && at(fewer,"/nodes/5")=="/nodes/4");
    const auto moved=after([](Json& root) { std::swap(root["nodes"][1],root["nodes"][4]); });
    CHECK(at(moved,"/nodes/1")=="/nodes/4" && at(moved,"/nodes/4")=="/nodes/1" && at(moved,"/nodes/0")=="/nodes/0");
    // A name that is there twice, or that nobody gave, tells nothing.
    const auto twice=after([](Json& root) { root["nodes"].erase(0); root["nodes"][4]["name"]="head"; });
    CHECK(at(twice,"/nodes/3")=="gone" && at(twice,"/nodes/2")=="/nodes/1");
    auto root=t.json();
    for (int i : {1,5}) root["nodes"][std::size_t(i)].erase("name");
    t.set(root.dump());
    const auto unnamed=rigTree(t.view());
    root["nodes"].erase(0);
    t.set(root.dump());
    const auto later=followRig(unnamed,rigTree(t.view()));
    CHECK(at(later,"/nodes/1")=="gone" && at(later,"/nodes/5")=="gone" && at(later,"/nodes/3")=="/nodes/2");
    // Nodes in a cycle or with an unknown parent are rows too, each of them once.
    t.set(R"({"version":1,"nodes":[{"name":"a","parent":"c"},{"name":"b","parent":"a"},{"name":"c","parent":"b"},{"name":"d","parent":"c"},
        {"name":"e","parent":"lost"},{"name":"f","parent":"e"},7]})");
    CHECK(rows(rigTree(t.view()))==(List{"/nodes Nodes","/nodes/0 a</nodes!","/nodes/1 b</nodes!","/nodes/2 c</nodes!","/nodes/3 d</nodes/2",
        "/nodes/4 e</nodes!","/nodes/5 f</nodes/4","/nodes/6 Node 7</nodes!"}));
    // Any depth.
    Json deep=Json::array();
    for (int i=0;i<3000;++i) deep.push_back(i ? Json{{"name","n"+std::to_string(i)},{"parent","n"+std::to_string(i-1)}} : Json{{"name","n0"}});
    t.set(Json{{"version",1},{"nodes",deep}}.dump());
    const auto long_=rigTree(t.view());
    CHECK(long_.rows.size()==3001 && long_.rows.back().key=="/nodes/2999");
}

SCHUIMM_TEST(Rigs_Duplicates)
{
    Puppet t;
    auto edit=t.edit();
    REQUIRE(edit.duplicate({2},true)==(Indices{6,7,8,9}));
    CHECK(edit.renamed().empty() && edit.removed().empty());
    REQUIRE(edit.commit(t.s()));
    CHECK(names(t.view())==(List{"root","arm<torso","torso<root","head<torso","hat<head","leg","arm_2<torso_2","torso_2<root","head_2<torso_2","hat_2<head_2"}));
    for (int i=0;i<4;++i) {
        auto copy=t.node(6+i),original=t.node(1+i);
        for (auto* node : {&copy,&original}) { node->erase("name"); node->erase("parent"); }
        CHECK(copy==original);
    }
    REQUIRE(t.runtime().has_value());
    CHECK_EQ(t.apply([](auto& e){return done(e.duplicate({8},false));}),std::string{}); // head_3, without its hat.
    CHECK(names(t.view()).back()=="head_3<torso_2" && t.view().nodes.size()==11);
    CHECK_EQ(t.apply([](auto& e){return done(e.duplicate({2,3},false));}),std::string{});
    CHECK(names(t.view())[12]=="head_4<torso_3");
    REQUIRE(t.s().undo()); REQUIRE(t.s().undo()); REQUIRE(t.s().undo());
    CHECK(t.doc->text==typical);
    // A new name never belongs to somebody's missing parent.
    auto root=t.json();
    root["nodes"][5]["parent"]="arm_2";
    t.set(root.dump());
    CHECK_EQ(t.apply([](auto& e){return done(e.duplicate({1},false));}),std::string{});
    CHECK(names(t.view()).back()=="arm_3<torso");
}

SCHUIMM_TEST(Rigs_RemovedNodesAndTheirChildren)
{
    Puppet t;
    CHECK(t.tried([](auto& e){return e.remove({2},Children::Refuse);}).contains("torso"));
    auto edit=t.edit();
    REQUIRE(edit.remove({2},Children::Delete));
    CHECK(edit.removed()==(List{"arm","hat","head","torso"}) && edit.renamed().empty());
    REQUIRE(edit.commit(t.s()));
    CHECK(names(t.view())==(List{"root","leg"}));
    REQUIRE(t.s().undo());
    CHECK_EQ(t.apply([](auto& e){return e.remove({2,3},Children::Attach);}),std::string{});
    CHECK(names(t.view())==(List{"root","arm<root","hat<root","leg"}));
    REQUIRE(t.s().undo());
    CHECK_EQ(t.apply([](auto& e){return e.remove({0},Children::Attach);}),std::string{});
    CHECK(names(t.view())==(List{"arm<torso","torso","head<torso","hat<head","leg"}));
    REQUIRE(t.runtime().has_value());
    REQUIRE(t.s().undo());
    CHECK_EQ(t.apply([](auto& e){return e.remove({1,4},Children::Refuse);}),std::string{}); // No children.
    CHECK(t.doc->text.contains("[0, -14.50]")); // The others stay as they were written.
    // Without nodes it is unfinished again.
    CHECK_EQ(t.apply([](auto& e){return e.remove({0},Children::Delete);}),std::string{});
    CHECK_EQ(t.apply([](auto& e){return e.remove({0},Children::Refuse);}),std::string{});
    CHECK(t.view().nodes.empty() && !t.view().incomplete.empty());
    // A new node under an old name is another one.
    auto again=Puppet();
    auto next=again.edit();
    REQUIRE(next.remove({5},Children::Refuse) && next.add({},"leg") && next.rename(1,"wing"));
    CHECK(next.removed()==List{"leg"} && next.renamed()==(std::map<std::string,std::string>{{"arm","wing"}}));
}

SCHUIMM_TEST(Rigs_RestValues)
{
    Puppet t;
    // A default is not written when it is not there.
    CHECK_EQ(t.apply([](auto& e)->Status {
        for (const auto& [p,v] : std::vector<std::pair<NodeProperty,Json>>{{NodeProperty::Position,{0,0}},{NodeProperty::Scale,{1,1}},{NodeProperty::Rotation,0},
            {NodeProperty::Opacity,1},{NodeProperty::Tint,"#FFFFFF"},{NodeProperty::Visible,true},{NodeProperty::FlipX,false},{NodeProperty::FlipY,false},{NodeProperty::DrawOrder,0}})
            if (auto good=e.set({0},p,v); !good) return good;
        return e.set({0},NodeProperty::Position,0,1);
    }),std::string{});
    CHECK(t.doc->text==typical);
    CHECK_EQ(t.apply([](auto& e){return e.set({0,1},NodeProperty::Position,2.5,0);}),std::string{});
    CHECK(t.node(0)["position"]==(Json{2.5,0}) && t.node(1)["position"]==(Json{2.5,-23}));
    CHECK_EQ(t.apply([](auto& e){return e.set({2},NodeProperty::Scale,-3,0);}),std::string{});
    CHECK_EQ(t.apply([](auto& e){return e.set({2},NodeProperty::Rotation,-1080.5);}),std::string{}); // Turns stay turns.
    CHECK_EQ(t.apply([](auto& e){return e.set({2},NodeProperty::FlipY,true);}),std::string{});
    CHECK(t.node(2)["scale"]==(Json{-3,-1}) && t.node(2)["rotation"]==-1080.5 && t.node(2)["flip_y"]==true);
    CHECK_EQ(t.apply([](auto& e){return e.reset({1,2},NodeProperty::Rotation);}),std::string{});
    CHECK(!t.node(1).contains("rotation") && !t.node(2).contains("rotation"));
    CHECK_EQ(t.apply([](auto& e){return e.set({3},NodeProperty::Opacity,1);}),std::string{});
    CHECK(t.node(3)["opacity"]==1); // It was there, so it stays there.
    REQUIRE(t.runtime().has_value());
    for (const auto& [p,v] : std::vector<std::pair<NodeProperty,Json>>{{NodeProperty::Position,{1,2e6}},{NodeProperty::Position,3},{NodeProperty::Scale,{1001,1}},
        {NodeProperty::Scale,{1,2,3}},{NodeProperty::Rotation,1000001},{NodeProperty::Rotation,"9"},{NodeProperty::Opacity,1.01},{NodeProperty::Opacity,-1},
        {NodeProperty::Opacity,std::nan("")},{NodeProperty::Position,{0,HUGE_VAL}},{NodeProperty::Tint,"#FFFFFF80"},{NodeProperty::Tint,"red"},{NodeProperty::Visible,1},
        {NodeProperty::DrawOrder,1.5},{NodeProperty::DrawOrder,1000001},{NodeProperty::Sprite,Json::object()}})
        CHECK(!t.tried([&](auto& e){return e.set({2},p,v);}).empty());
    CHECK(!t.tried([](auto& e){return e.set({2},NodeProperty::Scale,1001,1);}).empty());
    CHECK(!t.tried([](auto& e){return e.set({2},NodeProperty::Rotation,1,0);}).empty());
    CHECK(!t.tried([](auto& e){return e.set({},NodeProperty::Rotation,1);}).empty());
}

SCHUIMM_TEST(Rigs_ResetComponents)
{
    Puppet t;
    using Property=NodeProperty;
    // One component goes back to its default, the property with the last one.
    CHECK_EQ(t.apply([](auto& e){return e.reset({1,2},Property::Position,0);}),std::string{});
    CHECK(t.node(1)["position"]==Json::array({0,-23}) && t.node(2)["position"]==Json::array({0,-14.5}));
    CHECK_EQ(t.apply([](auto& e){return e.reset({1},Property::Position,1);}),std::string{});
    CHECK(!t.node(1).contains("position"));
    CHECK_EQ(t.apply([](auto& e){return e.reset({0,2},Property::Scale,1);}),std::string{});
    CHECK(!t.node(0).contains("scale") && t.node(2)["scale"]==Json::array({2,1}));
    CHECK_EQ(t.apply([](auto& e){return e.reset({2},Property::Scale);}),std::string{});
    CHECK(!t.node(2).contains("scale"));
    CHECK(!t.tried([](auto& e){return e.reset({2},Property::Rotation,0);}).empty() && !t.tried([](auto& e){return e.reset({2},Property::Scale,2);}).empty());
}

SCHUIMM_TEST(Rigs_Artwork)
{
    Puppet t;
    // Everything else about the node stays.
    auto head=t.node(3);
    CHECK_EQ(t.apply([](auto& e){return e.setArtwork({3},{sheetPath,"turn",{},{},{}});}),std::string{});
    head["sprite"]={{"sheet","p"},{"sprite","turn"}};
    CHECK(t.node(3)==head && t.json()["spritesheets"].size()==1);
    CHECK_EQ(t.apply([](auto& e){return e.setArtwork({0,3},{{},{},"Art/prop.png",{},{}});}),std::string{});
    CHECK(t.node(0)["sprite"]==(Json{{"image","Art/prop.png"}}));
    CHECK_EQ(t.apply([](auto& e){return e.clearArtwork({0,3});}),std::string{});
    head.erase("sprite");
    CHECK(t.node(3)==head);
    CHECK(!t.tried([](auto& e){return e.setArtwork({3},{sheetPath,"nose",{},{},{}});}).empty());
    CHECK(!t.tried([](auto& e){return e.setArtwork({3},{{},{},"Art/gone.png",{},{}});}).empty());

    // The pivot of a sprite belongs to its spritesheet.
    for (const auto& change : std::vector<std::function<Status(RigEdit&)>>{[](auto& e){return e.setPivot({1},1.f,1.f);},[](auto& e){return e.setSource(1,RectI{0,0,1,1});},
        [](auto& e){return e.presetPivot({1},{0,0});},[](auto& e){return e.setImage({1},"Art/prop.png");},[](auto& e){return e.setComponent(1,0,0);}})
        CHECK(t.tried(change).contains("spritesheet"));
    CHECK_EQ(t.apply([](auto& e){return e.presetPivot({4},{.5f,1});}),std::string{});
    CHECK_EQ(t.apply([](auto& e){return e.setPivot({4},{},7.25f);}),std::string{});
    CHECK(t.node(4)["sprite"]["pivot"]==(Json{5,7.25}));
    CHECK(t.tried([](auto& e){return e.setComponent(4,2,30);}).contains("outside"));
    CHECK_EQ(t.apply([](auto& e){return e.setImage({4},"Art/small.png");}),std::string{}); // To be repaired.
    CHECK(t.view().issues.size()==2 && !t.view().nodes[4].drawing);
    CHECK_EQ(t.apply([](auto& e){return e.setSource(4,{});}),std::string{});
    CHECK(t.view().issues.empty() && t.runtime().has_value());

    // Names of spritesheets, as in animations.
    CHECK_EQ(t.apply([](auto& e){return e.renameAlias("p","parts");}),std::string{});
    CHECK(t.node(1)["sprite"]["sheet"]=="parts" && t.node(5)["sprite"]["sheet"]=="parts");
    CHECK(t.tried([](auto& e){return e.removeAlias("parts");}).contains("3 nodes"));
    CHECK(t.tried([](auto& e){return e.setAlias("parts","Actors/Puppet/other.sprites.json");}).contains("torso"));
    auto root=t.json();
    root["nodes"][0]["sprite"]=Json::array({{{"sheet","parts"}}});
    t.set(root.dump());
    for (const auto& change : std::vector<std::function<Status(RigEdit&)>>{[](auto& e){return e.renameAlias("parts","q");},[](auto& e){return e.removeAlias("parts");},
        [](auto& e){return e.setAlias("parts","Actors/Puppet/other.sprites.json");}})
        CHECK(t.tried(change).contains("/nodes/0"));
}

// Draw order is independent of the hierarchy, and equal values follow the declaration.
SCHUIMM_TEST(Rigs_DrawOrder)
{
    Puppet t(R"({"version":1,"nodes":[
        {"name":"a","sprite":{"image":"Art/prop.png"}},{"name":"b","parent":"a","sprite":{"image":"Art/prop.png"}},
        {"name":"none"},{"name":"c","sprite":{"image":"Art/prop.png"}},{"name":"d","draw_order":4,"sprite":{"image":"Art/prop.png"}}]})");
    REQUIRE(t.drawn()==(List{"a","b","c","d"}));
    CHECK_EQ(t.apply([](auto& e){return done(e.sendBackward(1));}),std::string{}); // A child behind its parent.
    CHECK(t.drawn()==(List{"b","a","c","d"}) && t.node(1)["draw_order"]==-1 && t.node(1)["parent"]=="a" && !t.node(0).contains("draw_order"));
    REQUIRE(t.s().undo());
    CHECK(t.edit().bringForward(4)==0 && t.edit().sendBackward(0)==0 && !t.edit().bringForward(2));

    // The next one in the drawing order, for the commands.
    {
        const auto view=t.view();
        CHECK(drawnNext(view,0,true)==1 && drawnNext(view,1,true)==3 && drawnNext(view,3,false)==1 && drawnNext(view,4,false)==3);
        CHECK(!drawnNext(view,0,false) && !drawnNext(view,4,true) && !drawnNext(view,2,true) && !drawnNext(view,9,true));
        const auto tree=rigTree(view);
        CHECK(tree.find("/nodes/4")->note=="(4)" && tree.find("/nodes/4")->label=="d" && tree.find("/nodes/0")->note.empty());
    }
    // A locked node keeps its draw order. Another way is taken when there is one.
    const auto before=t.json();
    CHECK_EQ(t.apply([](auto& e){return done(e.sendBackward(1,{0}));}),std::string{});
    CHECK(t.drawn()==(List{"b","a","c","d"}) && t.node(0)==before["nodes"][0]);
    REQUIRE(t.s().undo());
    CHECK_EQ(t.apply([](auto& e){return done(e.sendBackward(1,{1}));}),std::string{});
    CHECK(t.drawn()==(List{"b","a","c","d"}) && t.node(1)==before["nodes"][1]);
    REQUIRE(t.s().undo());
    CHECK(t.tried([](auto& e){return done(e.sendBackward(1,{0,1,3,4}));}).contains("is locked"));
    CHECK(t.json()==before);

    std::mt19937 random(3);
    for (int round=0;round<300;++round) {
        auto nodes=Json::array();
        const int n=2+int(random()%9);
        for (int i=0;i<n;++i) nodes.push_back({{"name","n"+std::to_string(i)},{"draw_order",int(random()%4)},{"sprite",{{"image","Art/prop.png"}}}});
        t.set(Json{{"version",1},{"nodes",nodes}}.dump());
        auto wanted=t.drawn();
        const int node=int(random()%std::uint32_t(n));
        const bool forward=random()%2;
        const auto at=std::ranges::find(wanted,"n"+std::to_string(node))-wanted.begin();
        const auto to=forward ? at+1 : at-1;
        const bool moves=to>=0 && to<n;
        if (moves) std::swap(wanted[std::size_t(at)],wanted[std::size_t(to)]);
        int changed=0;
        CHECK_EQ(t.apply([&](auto& e)->Status { auto r=forward ? e.bringForward(node) : e.sendBackward(node); if (r) changed=*r; return done(r); }),std::string{});
        CHECK(t.drawn()==wanted);
        int differ=0;
        for (int i=0;i<n;++i) {
            differ+=t.node(i)!=nodes[std::size_t(i)];
            CHECK(t.node(i)["name"]==nodes[std::size_t(i)]["name"]); // Nobody moves in the file.
        }
        CHECK(differ==changed && moves==(changed>0));
    }
}

// Another parent changes one thing in the file, and a dropped node is where the pointer was.
SCHUIMM_TEST(Rigs_AttachAndPlace)
{
    Puppet t;
    const auto before=t.json();
    const auto view=t.view();
    CHECK(parentsFor(view,{2})==(Indices{0,5}) && parentsFor(view,{4,5})==(Indices{0,1,2,3}) && parentsFor(view,{0})==Indices{5});
    CHECK_EQ(t.apply([](auto& e){return e.reparent({3},0);}),std::string{});
    auto expected=before;
    expected["nodes"][3]["parent"]="root";
    CHECK(t.json()==expected);
    CHECK_EQ(t.apply([](auto& e){return e.reparent({3},std::nullopt);}),std::string{});
    expected["nodes"][3].erase("parent");
    CHECK(t.json()==expected && t.runtime());
    REQUIRE(t.s().undo());
    REQUIRE(t.s().undo());
    CHECK(t.json()==before);

    // Below turned, mirrored and stretched parents.
    const RigScene scene(view);
    for (const auto parent : std::vector<std::optional<int>>{std::nullopt,0,1,2,3,4}) {
        const Vec2 wanted{12.25f,-31};
        const auto at=positionUnder(view,scene,parent,wanted);
        REQUIRE(at.has_value());
        int made=-1;
        CHECK_EQ(t.apply([&](auto& e)->Status {
            const auto node=e.add(parent,{},wholeImage(t.s(),"Art/small.png",{.5f,.5f}));
            if (!node) return std::unexpected(node.error());
            made=*node;
            return e.set({made},NodeProperty::Position,Json::array({double(at->x),double(at->y)}));
        }),std::string{});
        CHECK(close(originOf(t,made),wanted,.05) && t.node(made)["name"]=="small");
        REQUIRE(t.s().undo());
    }
    CHECK(!positionUnder(view,scene,5,{1,1}) && !positionUnder(view,scene,99,{1,1})); // The leg has no width.
}

SCHUIMM_TEST(Rigs_Limits)
{
    Puppet t(chain(64));
    REQUIRE(t.runtime().has_value());
    CHECK(t.view().nodes.back().depth==64);
    CHECK(t.tried([](auto& e){return done(e.add(63));}).contains("64"));
    CHECK_EQ(t.apply([](auto& e){return done(e.add({},"top"));}),std::string{});
    CHECK(t.tried([](auto& e){return e.reparent({0},64);}).contains("65 levels"));
    CHECK_EQ(t.apply([](auto& e){return e.reparent({1},64);}),std::string{}); // 64 again.
    // Too deep: it may become less deep, never deeper.
    t.set(chain(70));
    CHECK(!t.runtime() && t.view().issues.size()==6);
    CHECK_EQ(t.tried([](auto& e){return e.reparent({60},50);}),std::string{});
    CHECK(!t.tried([](auto& e){return done(e.add(69));}).empty());
    CHECK_EQ(t.tried([](auto& e){return e.set({69},NodeProperty::Rotation,4);}),std::string{});

    Json root={{"version",1},{"nodes",Json::array()}};
    for (int i=0;i<1024;++i) root["nodes"].push_back({{"name","n"+std::to_string(i)}});
    t.set(root.dump());
    REQUIRE(t.runtime().has_value());
    CHECK(t.tried([](auto& e){return done(e.add({}));}).contains("1024"));
    CHECK(t.tried([](auto& e){return done(e.duplicate({5},false));}).contains("1024"));
    CHECK_EQ(t.tried([](auto& e){return e.remove({5},Children::Refuse);}),std::string{});
}

SCHUIMM_TEST(Rigs_BrokenHierarchiesStayEditable)
{
    // a and b lead to each other, c hangs below them, d is its own parent, e and f share a name.
    const std::string broken=R"({"version":1,"nodes":[{"name":"a","parent":"b"},{"name":"b","parent":"a"},{"name":"c","parent":"b"},{"name":"d","parent":"d"},
        {"name":"e"},{"name":"e"},{"name":"g","parent":"e"},{"name":"h","parent":"gone"},{"name":"i","parent":"h"},{"parent":"e"},7]})";
    Puppet t(broken);
    const auto view=t.view();
    CHECK(names(view)==(List{"a","b","c<b","d","e","e","g<e","h","i<h","<e",""}));
    CHECK(*view.nodes[6].above==4); // The first one.
    for (int i : {0,1,2,3,7,8}) CHECK(!view.nodes[std::size_t(i)].rooted);
    List wrong;
    for (const auto& issue : view.issues) wrong.push_back(issue.key);
    CHECK(wrong==(List{"/nodes/0","/nodes/1","/nodes/3","/nodes/5","/nodes/7","/nodes/9","/nodes/10"}));
    CHECK(previewRig(view).nodes==(std::vector<int>{4,5,6,9}));
    CHECK(branchOf(view,{1})==(Indices{1,2}));

    using Change=std::function<Status(RigEdit&)>;
    for (const Change& repair : std::vector<Change>{
        [](auto& e){return e.reparent({0},{});},[](auto& e){return e.reparent({1},4);},[](auto& e){return e.reparent({3},0);},[](auto& e){return e.rename(5,"f");},
        [](auto& e){return e.rename(4,"f");},[](auto& e){return e.rename(7,"gone_2");},[](auto& e){return e.reparent({7},6);},[](auto& e){return e.rename(9,"j");},
        [](auto& e){return e.rename(4,"gone");},[](auto& e){return e.remove({10},Children::Refuse);},[](auto& e){return e.remove({0},Children::Delete);},
        [](auto& e){return e.remove({0},Children::Attach);},[](auto& e){return e.remove({3},Children::Delete);},[](auto& e){return done(e.duplicate({0},true));},
        [](auto& e){return done(e.add(2,"k"));},[](auto& e){return done(e.add({},"gone"));},[](auto& e){return e.set({0,1,2,3},NodeProperty::Rotation,5);}}) {
        const auto failure=t.tried(repair);
        if (!failure.empty()) CHECK_EQ(failure,std::string{});
    }
    // Nothing new may go wrong.
    CHECK(!t.tried([](auto& e){return e.reparent({4},6);}).empty());
    CHECK(!t.tried([](auto& e){return e.reparent({0},5);}).empty()); // That name means another node.
    CHECK(!t.tried([](auto& e){return e.reparent({0},9);}).empty()); // It has no name.
    CHECK(!t.tried([](auto& e){return e.rename(8,"gone");}).empty()); // h would be below i, and i is below h.
    CHECK(t.tried([](auto& e){return e.remove({4},Children::Refuse);}).contains("attached"));
    // All of it, step by step.
    for (const Change& repair : std::vector<Change>{[](auto& e){return e.remove({10},Children::Refuse);},[](auto& e){return e.rename(9,"j");},[](auto& e){return e.rename(5,"f");},
        [](auto& e){return e.reparent({7},{});},[](auto& e){return e.reparent({3},2);},[](auto& e){return e.reparent({0},{});}}) CHECK_EQ(t.apply(repair),std::string{});
    CHECK(t.view().issues.empty() && t.runtime().has_value());
}

// Every value can be repaired while the others are wrong, in any order, and stays as it was written until
// then. The same mistake in another node is a new one.
SCHUIMM_TEST(Rigs_RepairInAnyOrder)
{
    using Change=std::function<Status(RigEdit&)>;
    struct Defect { std::string pointer; Json value; Change repair; };
    const auto set=[](NodeProperty p,const Json& v,std::optional<std::size_t> part={})->Change { return [=](RigEdit& e) { return e.set({4},p,v,part); }; };
    const auto source=[](std::size_t i,int n)->Change { return [=](RigEdit& e) { return e.setComponent(4,i,n); }; };
    const std::vector<Defect> defects{
        {"/spritesheets/p","Actors/Puppet/gone.sprites.json",[](auto& e){return e.setAlias("p",sheetPath);}},
        {"/nodes/2/name","1st",[](auto& e){return e.rename(2,"torso");}},
        {"/nodes/4/name",5,[](auto& e){return e.rename(4,"hat");}},
        {"/nodes/4/parent","nobody",[](auto& e){return e.reparent({4},3);}},
        {"/nodes/4/parent",Json::array(),[](auto& e){return e.reparent({4},3);}},
        {"/nodes/4/position",Json{"left",2},set(NodeProperty::Position,3,0)},
        {"/nodes/4/position",Json{1,nullptr},set(NodeProperty::Position,3,1)},
        {"/nodes/4/scale",Json{2000,1},set(NodeProperty::Scale,2,0)},
        {"/nodes/4/scale","big",set(NodeProperty::Scale,{2,2})},
        {"/nodes/4/rotation","much",set(NodeProperty::Rotation,2)},
        {"/nodes/4/opacity",7,set(NodeProperty::Opacity,1)},
        {"/nodes/4/tint","#12",set(NodeProperty::Tint,"#123456")},
        {"/nodes/4/visible","no",set(NodeProperty::Visible,false)},
        {"/nodes/4/flip_y",2,set(NodeProperty::FlipY,false)},
        {"/nodes/4/draw_order",0.5,set(NodeProperty::DrawOrder,1)},
        {"/nodes/4/sprite/source/0",900,source(0,1)},
        {"/nodes/4/sprite/source/2",nullptr,source(2,10)},
        {"/nodes/4/sprite/pivot",Json{"a",1},[](auto& e){return e.setPivot({4},1.f,{});}},
        {"/nodes/4/sprite/image","Art/gone.png",[](auto& e){return e.setImage({4},"Art/prop.png");}},
        {"/nodes/1/sprite/sprite","nose",[](auto& e){return e.setArtwork({1},{sheetPath,"arm",{},{},{}});}},
        {"/nodes/1/sprite",12,[](auto& e){return e.clearArtwork({1});}}};
    Puppet t;
    for (const auto& first : defects) for (const auto& second : defects) {
        if (first.pointer.starts_with(second.pointer) || second.pointer.starts_with(first.pointer)) continue;
        auto root=roomSource(typical);
        root[Json::json_pointer(first.pointer)]=first.value;
        root[Json::json_pointer(second.pointer)]=second.value;
        t.set(root.dump(1));
        CHECK(!t.view().issues.empty());
        const auto pair=first.pointer+" then "+second.pointer+": ";
        for (const auto* defect : {&first,&second}) {
            if (const auto failure=t.apply(defect->repair); !failure.empty()) CHECK_EQ(pair+failure,std::string{});
            if (defect==&first && second.pointer!="/nodes/2/name") CHECK(t.json()[Json::json_pointer(second.pointer)]==second.value);
        }
        // The children of a node with a bad name are only found again when they are below it.
        if (!t.view().issues.empty()) CHECK_EQ(pair+t.view().issues.front().message,std::string{});
        CHECK(t.runtime().has_value());
    }
    // The problem of one node is no excuse for another one.
    auto root=roomSource(typical);
    root["nodes"][3]["sprite"]["source"]={0,0,40,20};
    root["nodes"][4]["sprite"]["source"]={0,0,30,20};
    t.set(root.dump());
    REQUIRE(t.view().issues.size()==1);
    CHECK(t.tried([](auto& e){return e.setComponent(4,2,40);}).contains("outside"));
    CHECK(t.tried([](auto& e)->Status { if (auto gone=e.remove({2},Children::Attach); !gone) return gone; return e.setComponent(3,2,40); }).contains("outside"));
    CHECK_EQ(t.tried([](auto& e){return done(e.duplicate({3},false));}),std::string{});
    CHECK_EQ(t.tried([](auto& e){return e.setComponent(3,2,35);}),std::string{}); // Better, not good yet.
}

SCHUIMM_TEST(Rigs_StaleEditsAreRefused)
{
    Puppet t;
    auto old=t.edit();
    REQUIRE(old.set({0},NodeProperty::Rotation,5));
    REQUIRE(t.apply([](auto& e){return e.set({0},NodeProperty::Rotation,6);}).empty());
    CHECK(!old.commit(t.s()));
    CHECK(t.node(0)["rotation"]==6);
    t.put(rigPath,initialSource(Kind::Rig,""));
    REQUIRE(t.s().refresh());
    REQUIRE(t.doc->conflict);
    CHECK(!t.apply([](auto& e){return e.set({0},NodeProperty::Rotation,7);}).empty());
}

// --- Keyframe clips -------------------------------------------------------------------------
namespace {
const std::string nod="Actors/Puppet/Nod.clip.json",turn="Actors/Puppet/Turn.clip.json",loose="Actors/Puppet/Loose.clip.json";
const std::string actorA="Actors/A/a.actor.json",actorA2="Actors/A/a2.actor.json",actorB="Actors/B/b.actor.json",rigB="Actors/B/b.rig.json";
std::string clipOf(const std::vector<std::pair<std::string,std::string>>& tracks)
{
    std::string out="{\n  \"version\": 1, \"fps\": 12, \"length\": 8, \"loop\": true,\n  \"tracks\": [";
    for (const auto& [node,property] : tracks) out+=std::string(out.ends_with('[') ? "" : ",")+"\n    { \"node\": \""+node+"\", \"property\": \""+property+
        "\", \"keyframes\": [ { \"frame\": 0, \"value\": "+(property=="position" ? "[1.50, 2]" : "1")+" } ] }";
    return out+"\n  ],\n  \"events\": [ { \"frame\": 2, \"event\": \"head\" } ]\n}\n";
}
std::string actorOf(const std::string& id,const std::string& rig,const std::string& animations)
{
    return "{ \"version\": 1, \"id\": \""+id+"\", \"rig\": \""+rig+"\",\n  \"animations\": "+animations+",\n  \"default_animation\": \"idle\", \"default_facing\": \"east\" }\n";
}
std::string played(const std::string& clip) { return "{ \"clip\": \""+clip+"\" }"; }
// Nod is shared by A, with the edited rig, and B, with another rig that also has a head. Turn is A's own
// and A2's, which has the same rig. Nobody plays Loose.
struct Cast : Puppet {
    Cast()
    {
        put(nod,clipOf({{"head","rotation"},{"torso","position"},{"head","opacity"}}));
        put(turn,clipOf({{"head","rotation"},{"arm","rotation"}}));
        put(loose,clipOf({{"head","rotation"}}));
        put(rigB,R"({"version":1,"nodes":[{"name":"torso"},{"name":"head"},{"name":"face"}]})");
        // Three directions and another animation, one of them with an unusual spelling of the path.
        put(actorA,actorOf("a",rigPath,"{ \"idle\": { \"east\": "+played(nod)+", \"west\": { \"clip\": \"./Actors//Puppet/Nod.clip.json\", \"flip_x\": true }, \"fallback\": \"east\" },"
            " \"turn\": { \"any\": "+played(turn)+" }, \"nod\": { \"any\": "+played(nod)+" } }"));
        put(actorA2,actorOf("a2","./"+rigPath,"{ \"idle\": { \"any\": "+played(turn)+" } }"));
        put(actorB,actorOf("b",rigB,"{ \"idle\": { \"any\": "+played(nod)+" } }"));
        REQUIRE(s().refresh());
        REQUIRE(wrong().empty());
    }
    Status write(const std::string& path,const std::string& next)
    {
        if (auto open=s().open(path); !open) return std::unexpected(open.error());
        return s().edit(path,next);
    }
    std::string text(const std::string& path) { return s().source(path); }
    Json at(const std::string& path) { return roomSource(text(path)); }
    // Everything that the game refuses among these resources.
    List wrong()
    {
        List out;
        s().validate();
        for (const auto& problem : s().problems()) if (problem.origin==editor::Origin::Resource && problem.severity==Severity::Error && problem.path.starts_with("Actors/"))
            out.push_back(problem.path+": "+problem.message);
        return out;
    }
    std::map<std::string,std::string> all()
    {
        std::map<std::string,std::string> out;
        for (const auto& [path,entry] : s().index()) if (entry.kind<=Kind::Clip) out[path]=text(path);
        return out;
    }
    std::string commit(const RigEdit& edit,const ClipResolution& how={})
    {
        const auto done=edit.commit(s(),how);
        return done ? "" : done.error().message;
    }
    // Refuses, and leaves everything as it was.
    std::string refused(const RigEdit& edit,const ClipResolution& how={})
    {
        const auto before=all();
        const auto message=commit(edit,how);
        REQUIRE(!message.empty() && all()==before);
        return message;
    }
    List nodesOf(const std::string& path)
    {
        List out;
        const auto clip=at(path);
        for (const auto& track : clip["tracks"]) out.push_back(track["node"].get<std::string>());
        return out;
    }
};
} // namespace

SCHUIMM_TEST(RigClips_WhoMeansTheNode)
{
    Cast t;
    auto edit=t.edit();
    REQUIRE(edit.rename(3,"face"));
    const auto report=edit.affected(t.s());
    REQUIRE(report.clips.size()==3 && report.unreadable.empty() && report.conflicts.empty());
    const auto *shared=report.find(nod),*own=report.find(turn),*unbound=report.find(loose);
    REQUIRE(shared && own && unbound);
    CHECK(shared->standing==AffectedClip::Shared && shared->tracks.size()==2 && shared->tracks[1].index==2 && shared->tracks[1].property=="opacity");
    REQUIRE(shared->users.size()==1 && shared->others.size()==1);
    CHECK(shared->users[0].actor==actorA && shared->users[0].mappings.size()==3 && shared->others[0].actor==actorB && shared->others[0].rig==rigB);
    CHECK(own->standing==AffectedClip::Own && own->users.size()==2 && own->others.empty());
    CHECK(unbound->standing==AffectedClip::Unbound && unbound->users.empty() && unbound->others.empty());
    // A rig that no actor has: what others play is theirs.
    CHECK(affectedClips(t.s(),"Actors/Puppet/new.rig.json",{"arm"}).clips.empty());
    CHECK(affectedClips(t.s(),"Actors/Puppet/new.rig.json",{"head"}).clips.size()==1);
    // Unsaved documents count.
    REQUIRE(t.write(actorB,actorOf("b",rigB,"{ \"idle\": { \"any\": "+played(loose)+" } }")));
    const auto later=edit.affected(t.s());
    CHECK(later.find(nod)->standing==AffectedClip::Own && !later.find(loose));
    // An edit that leaves the names alone has nothing to do with clips.
    auto turned=t.edit();
    REQUIRE(turned.set({3},NodeProperty::Rotation,5));
    CHECK(turned.affected(t.s()).clips.empty() && t.commit(turned).empty());
}

SCHUIMM_TEST(RigClips_ASharedClipIsCopiedForTheEditedRig)
{
    Cast t;
    const auto before=t.all();
    auto edit=t.edit();
    REQUIRE(edit.rename(3,"face"));
    CHECK(edit.check(t.s())); // Only the clips are still open.
    CHECK(t.refused(edit).contains("Loose"));
    CHECK(t.refused(edit,{.unbound={{loose,false}}}).contains(actorB));
    // The other rig has a node `face`, which makes no difference.
    const auto copy=copyOfClip(t.s(),nod,rigPath);
    CHECK_EQ(copy,std::string("Actors/Puppet/Nod_puppet.clip.json"));
    CHECK_EQ(t.commit(edit,{.copies={{nod,copy}},.unbound={{loose,false}}}),std::string{});
    CHECK(t.text(nod)==before.at(nod) && t.text(actorB)==before.at(actorB) && t.text(loose)==before.at(loose) && t.text(rigB)==before.at(rigB) && t.text(actorA2)==before.at(actorA2));
    CHECK(t.nodesOf(copy)==(List{"face","torso","face"}) && t.nodesOf(turn)==(List{"face","arm"}));
    // Nothing else in the clips changes: not the event with that name, nor how the numbers are written.
    auto expected=before.at(nod);
    for (auto at=expected.find("\"node\": \"head\"");at!=expected.npos;at=expected.find("\"node\": \"head\"")) expected.replace(at,14,"\"node\": \"face\"");
    CHECK_EQ(t.text(copy),expected);
    const auto animations=t.at(actorA)["animations"];
    CHECK(animations["idle"]["east"]["clip"]==copy && animations["idle"]["west"]["clip"]==copy && animations["idle"]["west"]["flip_x"]==true &&
          animations["nod"]["any"]["clip"]==copy && animations["turn"]["any"]["clip"]==turn);
    CHECK(t.wrong().empty());
    CHECK(t.view().named("face") && t.view().nodes[4].parent=="face");
    // One step back and forth, with the new file.
    const auto after=t.all();
    REQUIRE(t.s().undo());
    CHECK(t.all()==before && !fs::linkInfo(path::join(t.project->assetRoot(),copy)) && t.wrong().empty());
    REQUIRE(t.s().redo());
    CHECK(t.all()==after && fs::linkInfo(path::join(t.project->assetRoot(),copy)) && t.wrong().empty());
    REQUIRE(t.s().saveAll());
    REQUIRE(t.s().refresh());
    CHECK(t.all()==after && t.wrong().empty());
    // The next copy needs another name.
    CHECK_EQ(copyOfClip(t.s(),nod,rigPath),std::string("Actors/Puppet/Nod_puppet_2.clip.json"));
}

SCHUIMM_TEST(RigClips_DecisionsAreCheckedAgain)
{
    Cast t;
    auto edit=t.edit();
    REQUIRE(edit.rename(3,"face"));
    const ClipResolution good{.copies={{nod,"Actors/Puppet/New.clip.json"}},.unbound={{loose,true}}};
    for (const auto* name : {"Actors/Puppet/Turn.clip.json","Actors/Puppet/turn.CLIP.json","Actors/Puppet/New.rig.json","Actors/None/New.clip.json","../New.clip.json",nod.c_str()})
        CHECK(!t.refused(edit,{.copies={{nod,name}},.unbound={{loose,true}}}).contains("changed"));
    // For a clip that is not shared, or that somebody plays.
    CHECK(t.refused(edit,{.copies={{nod,"Actors/Puppet/New.clip.json"},{turn,"Actors/Puppet/T.clip.json"}},.unbound={{loose,true}}}).contains("Turn"));
    CHECK(t.refused(edit,{.copies=good.copies,.unbound={{loose,true},{turn,false}}}).contains("Turn"));
    const auto again=[&] { auto next=t.edit(); REQUIRE(next.rename(3,"face")); return next; };
    // The project changes while the question is open: the clip gets another user, or loses it.
    REQUIRE(t.write(actorB,actorOf("b",rigB,"{ \"idle\": { \"any\": "+played(loose)+" } }")));
    CHECK(t.refused(again(),good).contains("changed"));
    REQUIRE(t.s().undo());
    REQUIRE(t.write(actorB,actorOf("b",rigB,"{ \"idle\": { \"any\": "+played(nod)+" }, \"turn\": { \"any\": "+played(turn)+" } }")));
    CHECK(t.refused(again(),good).contains(actorB));
    REQUIRE(t.s().undo());
    // Nothing is left behind when the files cannot be published.
    t.s().failStep=[](std::size_t) { return true; };
    (void)t.refused(again(),good);
    t.s().failStep={};
    CHECK(!fs::linkInfo(path::join(t.project->assetRoot(),"Actors/Puppet/New.clip.json")));
    edit=again();
    CHECK_EQ(t.commit(edit,good),std::string{});
    CHECK(t.nodesOf(loose)==List{"face"} && t.wrong().empty());
    // It was made for a rig that has changed since.
    CHECK(!edit.check(t.s()) && !t.commit(edit,good).empty());
}

SCHUIMM_TEST(RigClips_ATakenNameIsRefused)
{
    Cast t;
    // A track that fits nothing yet would meet the renamed one.
    REQUIRE(t.write(turn,clipOf({{"head","rotation"},{"face","rotation"}})));
    auto edit=t.edit();
    REQUIRE(edit.rename(3,"face"));
    const ClipResolution how{.copies={{nod,"Actors/Puppet/New.clip.json"}},.unbound={{loose,false}}};
    const auto why=t.refused(edit,how);
    CHECK(why.contains("Turn.clip.json") && why.contains("rotation") && why.contains("face"));
    REQUIRE(t.write(turn,clipOf({{"head","rotation"},{"face","position"}})));
    auto later=t.edit();
    REQUIRE(later.rename(3,"face"));
    CHECK_EQ(t.commit(later,how),std::string{});
    // Two nodes that change names keep their own tracks.
    Cast u;
    auto swap=u.edit();
    REQUIRE(swap.rename(3,"x") && swap.rename(1,"head") && swap.rename(3,"arm"));
    CHECK_EQ(u.commit(swap,how),std::string{});
    CHECK(u.nodesOf(turn)==(List{"arm","head"}) && u.wrong().empty());
}

SCHUIMM_TEST(RigClips_DeletedNodes)
{
    Cast t;
    const auto before=t.all();
    const ClipResolution base{.copies={{nod,"Actors/Puppet/New.clip.json"}},.unbound={{loose,false}}};
    auto edit=t.edit();
    REQUIRE(edit.remove({3},Children::Delete));
    CHECK(edit.removed()==(List{"hat","head"}));
    CHECK(t.refused(edit,base).contains("'head'"));
    // Another node takes over, if it has no such track and stays in the rig.
    auto how=base;
    how.replace={{"head","hat"}};
    CHECK(t.refused(edit,how).contains("stays"));
    how.replace={{"head","arm"}};
    CHECK(t.refused(edit,how).contains("rotation"));
    how.replace={{"head","leg"}};
    how.discard={"head"};
    CHECK(!t.refused(edit,how).empty());
    how.discard.clear();
    CHECK_EQ(t.commit(edit,how),std::string{});
    CHECK(t.nodesOf(turn)==(List{"leg","arm"}) && t.nodesOf("Actors/Puppet/New.clip.json")==(List{"leg","torso","leg"}) && t.text(nod)==before.at(nod) && t.wrong().empty());
    REQUIRE(t.s().undo());
    CHECK(t.all()==before);
    // Or the tracks go too, which has to be said.
    edit=t.edit();
    REQUIRE(edit.remove({3},Children::Delete));
    how.replace.clear();
    how.discard={"head"};
    CHECK_EQ(t.commit(edit,how),std::string{});
    CHECK(t.nodesOf(turn)==List{"arm"} && t.nodesOf("Actors/Puppet/New.clip.json")==List{"torso"} && t.wrong().empty());
    REQUIRE(t.s().undo());
    CHECK(t.all()==before);
    edit=t.edit();
    REQUIRE(edit.remove({3},Children::Delete));
    how.unbound={{loose,true}};
    CHECK(t.refused(edit,how).contains("no tracks left"));
    // All of these clips are named at once.
    REQUIRE(t.write(turn,clipOf({{"head","rotation"}})));
    edit=t.edit();
    REQUIRE(edit.remove({3},Children::Delete));
    const auto empty=t.refused(edit,how);
    CHECK(empty.contains("Loose.clip.json") && empty.contains("Turn.clip.json") && !empty.contains("Nod.clip.json"));
    REQUIRE(t.s().undo());
    // Nodes without tracks need no decision.
    auto hat=t.edit();
    REQUIRE(hat.remove({4},Children::Refuse));
    CHECK(hat.affected(t.s()).clips.empty());
    CHECK_EQ(t.commit(hat),std::string{});
    // A new node with the old name is another one.
    auto again=t.edit();
    REQUIRE(again.remove({3},Children::Refuse) && again.add({},"head"));
    CHECK(t.refused(again,base).contains("'head'"));
    how=base;
    how.replace={{"head","head"}};
    CHECK_EQ(t.commit(again,how),std::string{});
    CHECK(t.nodesOf(turn)==(List{"head","arm"}) && t.wrong().empty());
}

SCHUIMM_TEST(RigClips_WhatCannotBeReadIsNotIgnored)
{
    const ClipResolution base{.copies={{nod,"Actors/Puppet/New.clip.json"}},.unbound={{loose,false}}};
    // Resource, its content, and what may still be said about it.
    struct Case { std::string path, text; bool matters; };
    const auto track=clipOf({{"head","rotation"}});
    for (const auto& c : std::vector<Case>{
        {loose,"{ \"tracks\": [ { \"node\": \"head\" ",true},
        {loose,"{ \"tracks\": [ { \"node\": \"tail\" ",false},
        {loose,R"({"version":1,"tracks":{"node":"head"}})",true},
        {loose,R"({"version":1,"tracks":[{"node":["head"]}]})",true},
        {loose,R"({"version":1,"tracks":["head"]})",true},
        {loose,R"({"version":1,"tracks":[{"node":3},null],"events":[{"frame":0,"event":"head"}]})",false},
        {actorB,"{ \"rig\": \"x\", \"a\": \"Nod.clip.json",true},
        {actorB,"{ \"rig\": ",false},
        {actorB,actorOf("b",rigB,"[ { \"any\": "+played(nod)+" } ]"),true},
        {actorB,R"({"version":1,"rig":["r"],"animations":{"idle":{"any":{"clip":"Actors/Puppet/Nod.clip.json"}}}})",true}}) {
        Cast t;
        t.put(c.path,c.text);
        REQUIRE(t.s().refresh());
        auto edit=t.edit();
        REQUIRE(edit.rename(3,"face"));
        const auto report=edit.affected(t.s());
        if (c.matters!=!report.unreadable.empty()) CHECK_EQ(c.text,std::string{});
        auto how=base;
        if (!report.find(loose)) how.unbound.clear();
        if (report.find(nod)->standing!=AffectedClip::Shared) how.copies.clear();
        if (c.matters) CHECK(t.refused(edit,how).contains(c.path));
        how.ignoreUnreadable=c.matters;
        const auto failure=t.commit(edit,how);
        if (!failure.empty()) CHECK_EQ(c.text+failure,std::string{});
        CHECK(t.text(c.path)==c.text);
    }
    // An actor without a rig is a user that keeps its clip.
    Cast u;
    REQUIRE(u.write(actorB,R"({"version":1,"animations":{"idle":{"any":{"clip":"Actors/Puppet/Nod.clip.json"}}}})"));
    auto edit=u.edit();
    REQUIRE(edit.rename(3,"face"));
    CHECK(edit.affected(u.s()).find(nod)->standing==AffectedClip::Shared);
    // Changes on disk are resolved first, whatever else is accepted.
    for (const auto& path : {turn,actorA}) {
        Cast t;
        REQUIRE(t.write(path,t.text(path)+"\n"));
        t.put(path,t.text(path)+"\n\n");
        REQUIRE(t.s().refresh());
        auto next=t.edit();
        REQUIRE(next.rename(3,"face"));
        auto how=base;
        how.ignoreUnreadable=true;
        CHECK(t.refused(next,how).contains(path));
    }
}

// Renames and deletions while the rig itself is not finished.
SCHUIMM_TEST(RigClips_WithABrokenRig)
{
    Cast t;
    auto root=t.json();
    root["nodes"][5]["rotation"]="much";
    t.set(root.dump(1));
    auto edit=t.edit();
    REQUIRE(edit.rename(3,"face"));
    const ClipResolution how{.copies={{nod,"Actors/Puppet/New.clip.json"}},.unbound={{loose,false}}};
    CHECK_EQ(t.commit(edit,how),std::string{});
    CHECK_EQ(t.apply([](auto& e){return e.set({5},NodeProperty::Rotation,2);}),std::string{});
    CHECK(t.wrong().empty());
}

SCHUIMM_TEST(RigClips_TheDemo)
{
    auto demo=loadProject(path::join(ACTOR_ROOT,"ActorDemo.schuimm-project.json"));
    REQUIRE(demo);
    Session s(*demo); // Nothing is saved.
    REQUIRE(s.refresh());
    const auto doc=*s.open(rigPath);
    const auto before=s.problems().size();
    std::map<std::string,std::string> texts;
    for (const auto& [path,entry] : s.index()) if (entry.kind<=Kind::Clip) texts[path]=s.source(path);
    SheetStore sheets;
    const auto view=readRig(s,rigPath,sheets);
    std::size_t clips=0;
    for (const auto& node : view.nodes) {
        RigEdit edit(s,doc);
        REQUIRE(edit.rename(node.index,"renamed_"+node.name));
        const auto report=edit.affected(s);
        clips+=report.clips.size();
        for (const auto& clip : report.clips) CHECK(clip.standing==AffectedClip::Own);
        const auto done=edit.commit(s);
        if (!done) CHECK_EQ(done.error().message,std::string{});
        CHECK(s.problems().size()==before);
        REQUIRE(s.undo());
        for (const auto& [path,text] : texts) CHECK(s.source(path)==text);
    }
    CHECK(clips>10);
}

// Images and spritesheets belong to other editors and programs. What they change shows here too.
SCHUIMM_TEST(Rigs_ArtworkThatChangesElsewhere)
{
    Puppet t;
    const auto before=t.doc->text;
    REQUIRE(t.view().issues.empty());
    const auto pivot=[&] { return t.view().nodes[1].drawing->pivot; };
    CHECK(pivot()==(Vec2{-3.5f,15}));
    // An unsaved spritesheet counts at once, and so does undoing it.
    REQUIRE(t.s().open(sheetPath));
    auto sheet=roomSource(t.s().source(sheetPath));
    sheet["grids"][0]["pivots"]["arm"]=Json::array({2,3});
    REQUIRE(t.s().edit(sheetPath,sheet.dump(1)));
    CHECK(pivot()==(Vec2{2,3}) && t.runtime()->nodes[1].restSprite->pivot==(Vec2{2,3}));
    sheet["grids"][0]["names"]=Json::array({"sleeve","torso"});
    sheet["grids"][0].erase("pivots");
    REQUIRE(t.s().edit(sheetPath,sheet.dump(1)));
    CHECK(!t.view().nodes[1].drawing && t.view().issues.size()==1 && t.view().issues[0].key=="/nodes/1" && !t.runtime());
    REQUIRE(t.s().undo());
    REQUIRE(t.s().undo());
    CHECK(pivot()==(Vec2{-3.5f,15}) && t.view().issues.empty());
    // An image that is too small now, and one that is gone. The hat reads a part of it, the head all.
    const auto disk=path::join(t.project->assetRoot(),"Art/prop.png");
    t.put("Art/prop.png",*encodePng(*Image::create({8,8})));
    REQUIRE(t.s().refresh());
    auto view=t.view();
    CHECK(view.nodes[3].drawing && view.nodes[3].drawing->source==(RectI{0,0,8,8}) && !view.nodes[4].drawing && view.issues.size()==2 &&
          std::ranges::all_of(view.issues,[](const auto& issue) { return issue.key=="/nodes/4"; }));
    REQUIRE(fs::remove(disk));
    REQUIRE(t.s().refresh());
    view=t.view();
    CHECK(!view.nodes[3].drawing && !view.nodes[4].drawing && view.issues.size()==2);
    // The rest of the rig can be edited meanwhile, and nothing was written for it.
    CHECK(t.doc->text==before);
    CHECK_EQ(t.tried([](auto& e){return e.set({3},NodeProperty::Rotation,5);}),std::string{});
    t.put("Art/prop.png",*encodePng(*Image::create({30,20})));
    REQUIRE(t.s().refresh());
    CHECK(t.view().issues.empty() && t.runtime().has_value());
}

#ifdef TEST_COMPILER
// The acceptance workflow of the rig editor, from an empty rig to the files of the built game.
SCHUIMM_TEST(Rigs_BuildPlaysWhatTheEditorShows)
{
    Puppet t(initialSource(Kind::Rig,""));
    const auto start=t.doc->text;
    // A root without artwork, and a body from two texture pages and an image of its own.
    const auto sprite=[](const char* name) { return Artwork2D{sheetPath,name,{},{},{}}; };
    CHECK_EQ(t.apply([](auto& e){return done(e.add({},"root"));}),std::string{});
    CHECK_EQ(t.apply([&](auto& e){return done(e.add(0,"",sprite("torso")));}),std::string{});
    CHECK_EQ(t.apply([&](auto& e){return done(e.add(1,"",sprite("arm")));}),std::string{});
    CHECK_EQ(t.apply([&](auto& e){return done(e.add(1,"head",wholeImage(t.s(),"Art/prop.png",{.5f,1})));}),std::string{});
    CHECK_EQ(t.apply([&](auto& e){return done(e.add(0,"cloak",sprite("turn")));}),std::string{});
    CHECK_EQ(t.apply([](auto& e){return e.setSource(3,RectI{1,2,20,16});}),std::string{});
    CHECK_EQ(t.apply([](auto& e){return e.setPivot({3},9.5f,14.f);}),std::string{});
    REQUIRE(t.view().issues.empty() && t.view().incomplete.empty());

    // Placed, turned and scaled on the canvas, and a few values in Properties.
    const auto gesture=[&](int node,RigGesture::Kind kind,Vec2 from,const RigHandle& handle={}) {
        const auto view=t.view();
        auto made=RigGesture::start(view,RigScene(view),{node},kind,from,handle);
        REQUIRE(made.has_value());
        return std::move(*made);
    };
    using Kind2=RigGesture::Kind;
    CHECK(dragged(t,gesture(1,Kind2::Move,{0,0}),{0,-20}));
    CHECK(dragged(t,gesture(3,Kind2::Move,{0,0}),{1,-17}));
    CHECK(dragged(t,gesture(2,Kind2::Move,{0,0}),{-7,-12}));
    const auto shoulder=originOf(t,2);
    CHECK(dragged(t,gesture(2,Kind2::Rotate,shoulder+Vec2{10,0}),shoulder+Vec2{8,6}));
    {
        const auto view=t.view();
        const auto handles=scaleHandles(view,RigScene(view),4,20);
        const auto wide=std::ranges::find_if(handles,[](const RigHandle& h) { return h.x && !h.y; });
        REQUIRE(wide!=handles.end());
        const auto origin=originOf(t,4);
        CHECK(dragged(t,gesture(4,Kind2::Scale,wide->point,*wide),origin+(wide->point-origin)*1.5f));
    }
    CHECK(t.view().nodes[2].rest.rotation>30 && t.view().nodes[4].rest.scale.x>1.4f && t.view().nodes[4].rest.scale.y==1);
    CHECK_EQ(t.apply([](auto& e){return e.set({4},NodeProperty::Tint,"#8040C0");}),std::string{});
    CHECK_EQ(t.apply([](auto& e){return e.set({1},NodeProperty::Opacity,.75);}),std::string{});
    CHECK_EQ(t.apply([](auto& e){return e.set({1},NodeProperty::Scale,-1,0);}),std::string{});

    // In front and behind, whatever they are attached to.
    CHECK(t.drawn()==(List{"torso","arm","head","cloak"}));
    for (int i=0;i<3;++i) CHECK_EQ(t.apply([](auto& e){return done(e.sendBackward(4));}),std::string{});
    CHECK_EQ(t.apply([](auto& e){return done(e.sendBackward(2));}),std::string{});
    CHECK(t.drawn()==(List{"cloak","arm","torso","head"}) && t.view().nodes[2].parent=="torso");
    // Another parent, with the same values and place in the order. Then a second arm.
    const auto held=t.node(4);
    CHECK_EQ(t.apply([](auto& e){return e.reparent({4},1);}),std::string{});
    auto moved=held;
    moved["parent"]="torso";
    CHECK(t.node(4)==moved && t.drawn()==(List{"cloak","arm","torso","head"}));
    CHECK_EQ(t.apply([](auto& e){return done(e.duplicate({1},true));}),std::string{});
    CHECK(t.view().nodes.size()==9 && t.view().children(5).size()==3);
    CHECK_EQ(t.apply([](auto& e){return e.remove({5},Children::Delete);}),std::string{});
    CHECK_EQ(t.apply([](auto& e){return done(e.duplicate({2},true));}),std::string{});
    CHECK_EQ(t.apply([](auto& e){return e.set({5},NodeProperty::Position,6,0);}),std::string{});
    CHECK(t.view().nodes.back().name=="arm_2" && t.view().nodes.back().parent=="torso");

    // An actor in the room gets the rig and a clip, which an actor with another rig plays too.
    const auto animation="{ \"idle\": { \"any\": "+played(nod)+" } }";
    t.put(nod,R"({"version":1,"fps":12,"length":8,"loop":true,"tracks":[
        {"node":"head","property":"rotation","keyframes":[{"frame":0,"value":0},{"frame":4,"value":25}]},
        {"node":"torso","property":"position","keyframes":[{"frame":0,"value":[0,-20]},{"frame":6,"value":[3,-18]}]},
        {"node":"cloak","property":"visible","keyframes":[{"frame":0,"value":true},{"frame":5,"value":false}]}]})");
    t.put(rigB,R"({"version":1,"nodes":[{"name":"torso"},{"name":"head"},{"name":"cloak"}]})");
    t.put(actorA,actorOf("a",rigPath,animation));
    t.put(actorB,actorOf("b",rigB,animation));
    REQUIRE(t.s().refresh());
    std::string room;
    for (const auto& [file,entry] : t.s().index()) if (entry.kind==Kind::Room) room=file;
    REQUIRE(t.s().open(room));
    auto scene=roomSource(t.s().source(room));
    for (const auto& [id,file] : {std::pair{"a",actorA},std::pair{"b",actorB}}) scene["actors"].push_back({{"id",id},{"actor",file},{"position",{20,20}}});
    REQUIRE(t.s().edit(room,scene.dump(2)));
    const auto shared=t.s().source(nod);
    auto rename=t.edit();
    REQUIRE(rename.rename(3,"face"));
    CHECK(rename.affected(t.s()).find(nod)->standing==AffectedClip::Shared);
    const auto copy=copyOfClip(t.s(),nod,rigPath);
    REQUIRE(rename.commit(t.s(),{.copies={{nod,copy}}}));
    CHECK(t.s().source(nod)==shared && roomSource(t.s().source(actorA))["animations"]["idle"]["any"]["clip"]==copy);

    // All the way back and forth again.
    const auto finished=t.doc->text;
    int steps=0;
    while (t.doc->text!=start && steps<100) { REQUIRE(t.s().undo()); ++steps; }
    CHECK(steps>20 && t.view().nodes.empty() && !t.s().index().contains(copy));
    for (;steps;--steps) REQUIRE(t.s().redo());
    CHECK(t.doc->text==finished && t.s().index().contains(copy));

    // Saved, and opened by somebody else.
    REQUIRE(t.s().saveAll());
    t.doc.reset();
    t.store=std::make_shared<SheetStore>();
    t.session.emplace(*t.project,path::join(t.base,"Recovery2"));
    REQUIRE(t.s().refresh());
    t.doc=*t.s().open(rigPath);
    REQUIRE(t.doc->text==finished);
    const auto shown=t.view();
    REQUIRE(shown.issues.empty() && shown.incomplete.empty());

    Build job(t.s(),{TEST_COMPILER,""},path::join(t.base,"Data"));
    REQUIRE(t.s().startScan(true));
    REQUIRE(job.start(Operation::Build));
    const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(60);
    while (job.active() && std::chrono::steady_clock::now()<until) {
        job.tick();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    REQUIRE(job.state()==State::Succeeded);
    const auto output=[&](const char* file) {
        auto bytes=fs::readFile(path::join(path::parent(job.archive()),std::string("CompiledAssets/Output/Actors/Puppet/")+file));
        REQUIRE(bytes);
        return *bytes;
    };
    const auto rig=animation::decodeRigRecord(output("puppet.rigb"),"puppet");
    auto clip=animation::decodeKeyframeClipBinary(output("Nod_puppet.clipb"),"nod");
    REQUIRE(rig && clip);
    // The canvas shows exactly what the game draws in the rest pose.
    animation::Pose game;
    game.evaluate(*rig,{});
    const RigScene canvas(shown);
    REQUIRE(canvas.parts().size()==game.drawOrder().size() && game.drawOrder().size()==5);
    std::set<std::string> images;
    for (std::size_t k=0;k<canvas.parts().size();++k) {
        const auto& part=canvas.parts()[k];
        const auto i=game.drawOrder()[k];
        const auto& entry=rig->nodes[i];
        CHECK(shown.nodes[std::size_t(part.node)].name==entry.name && *part.sprite==*entry.restSprite && part.transform==game.spriteTransform(i) &&
              part.opacity==game.nodes()[i].opacity && part.tint==game.nodes()[i].tint);
        images.insert(part.sprite->image.string());
    }
    CHECK(images==(std::set<std::string>{"Art/body.png","Art/extra.png","Art/prop.png"}));
    CHECK(rig->nodes[3].restSprite->source==(RectI{1,2,20,16}) && rig->nodes[3].restSprite->pivot==(Vec2{9.5f,14}));
    // And the copied clip moves the renamed node.
    const auto bound=animation::bindClip(*rig,std::make_shared<animation::KeyframeClip>(std::move(*clip)),"puppet","nod");
    REQUIRE(bound);
    const auto rest=game.nodes()[3].world;
    const animation::PoseContribution now{&*bound,3*animation::timelineUnitsPerFrame};
    game.evaluate(*rig,std::span(&now,1));
    CHECK(game.nodes()[3].world!=rest && game.nodes()[3].local.rotation>10 && game.drawOrder().size()==5);
}
#endif
