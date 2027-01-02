// Sprite animation editing in the editor core: the projection of unfinished and broken resources,
// every AnimationEdit operation, and references from actors, rooms, interfaces, items and cursors.
#include "Editor/Animations.h"
#include "Animation/AnimationRecords.h"
#include "Editor/Build.h"
#include "Editor/Thumbnail.h"
#include "Editor/Playback.h"
#include "Editor/Timeline.h"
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
using json::Json;

namespace {
const std::string animPath="Actors/Hero/hero.anim.json";
const std::string bodySheet="Actors/Hero/body.sprites.json";
const std::string faceSheet="Actors/Hero/face.sprites.json";
const std::string typical=R"({
  "version": 1,
  "spritesheets": { "body": "Actors/Hero/body.sprites.json", "face": "Actors/Hero/face.sprites.json" },
  "clips": {
    "idle": { "fps": 12, "loop": false, "frames": [
      { "image": "Art/prop.png", "source": [0, 0, 20, 16], "pivot": [10, 16] },
      { "image": "Art/prop.png" } ] },
    "walk": { "fps": 24, "loop": true, "frames": [
      { "sheet": "body", "sprite": "walk_1", "hold": 2 },
      { "sheet": "body", "sprite": "walk_2", "hold": 3 },
      { "sheet": "face", "sprite": "smile" },
      { "sheet": "body", "sprite": "walk_1", "hold": 2 } ],
      "events": [ { "frame": 7, "event": "step" }, { "frame": 0, "event": "step" }, { "frame": 0, "event": "dust" } ] }
  }
})";

struct Hero {
    std::string base=path::join(EDITOR_TEST_ROOT,"anim-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::optional<Project> project;
    std::optional<Session> session;
    std::shared_ptr<Document> doc;
    std::shared_ptr<SheetStore> store=std::make_shared<SheetStore>();

    explicit Hero(const std::string& text=typical,const std::map<std::string,std::string>& files={})
    {
        REQUIRE(fs::createDirectory(base,true));
        project=*createProject({base,"Adventure","game"});
        image("Art/body.png",{64,32});
        image("Art/extra.png",{40,40});
        image("Art/face.png",{16,16});
        image("Art/prop.png",{30,20});
        // Two texture pages, and a cell with a pivot of its own.
        put(bodySheet,R"({"version":1,"pages":{"a":"Art/body.png","b":"Art/extra.png"},
            "grids":[{"page":"a","origin":[0,0],"cell_size":[16,16],"columns":2,"rows":1,"pivot":[8,16],
                      "names":["walk_1","walk_2"],"pivots":{"walk_2":[-3.5,15]}}],
            "sprites":{"turn":{"page":"b","source":[4,4,30,36],"pivot":[15,40]}}})");
        put(faceSheet,R"({"version":1,"pages":{"p":"Art/face.png"},
            "sprites":{"smile":{"page":"p","source":[0,0,8,8]},"walk_1":{"page":"p","source":[8,8,8,8]}}})");
        put(animPath,text);
        for (const auto& [file,value] : files) put(file,value);
        session.emplace(*project,path::join(base,"Recovery"));
        REQUIRE(session->refresh());
        doc=*session->open(animPath);
    }
    std::string disk(const std::string& file) const { return path::join(project->assetRoot(),file); }
    void put(const std::string& file,std::string_view text)
    {
        REQUIRE(fs::createDirectories(std::string(path::parent(disk(file)))));
        REQUIRE(fs::writeFileAtomically(disk(file),std::as_bytes(std::span(text))));
    }
    void image(const std::string& file,Extent2D size)
    {
        REQUIRE(fs::createDirectories(std::string(path::parent(disk(file)))));
        auto bytes=encodePng(*Image::create(size));
        REQUIRE(bytes && fs::writeFileAtomically(disk(file),*bytes));
    }
    Session& s() { return *session; }
    Animation view() { return readAnimation(*session,animPath,*store); }
    AnimationEdit edit() { return {*session,doc,store}; }
    Json json() { return roomSource(doc->text); }
    std::uint64_t length(const char* clip) { return view().clip(clip)->length; }
    int shown(const char* clip,std::uint64_t frame) { return view().clip(clip)->at(frame)->index; }
    Json frames(const char* clip="walk") { return json()["clips"][clip]["frames"]; }
    Result<animation::AnimationResource> runtime() { return decodeAnimation(*session,animPath,doc->text); }
    void set(const std::string& text) { REQUIRE(session->edit(animPath,text)); }
    // One change, committed. Returns the message of the first failure.
    std::string apply(const std::function<Status(AnimationEdit&)>& change,const NameResolution& how={})
    {
        auto next=edit();
        if (auto done=change(next); !done) return done.error().message;
        const auto done=next.commit(*session,how);
        return done ? "" : done.error().message;
    }
};
template<class T> Status done(const Result<T>& result) { return result ? Status{} : Status(std::unexpected(result.error())); }
std::vector<std::string> sprites(const ClipView& clip)
{
    std::vector<std::string> out;
    for (const auto& e : clip.exposures) out.push_back(e.title()+":"+std::to_string(e.hold));
    return out;
}
using Names_=std::vector<std::string>;
} // namespace

SCHUIMM_TEST(Animations_FromNothingToAFinishedClip)
{
    Hero t(initialSource(Kind::Animation,""));
    auto view=t.view();
    CHECK(view.readable && view.clips.empty() && view.issues.empty() && view.incomplete.contains("clip"));
    CHECK(!t.apply([](auto& e){return e.addClip("1st",24,true);}).empty());
    CHECK(!t.apply([](auto& e){return e.addClip("walk",241,true);}).empty());
    CHECK(!t.apply([](auto& e){return e.addClip("walk",0,true);}).empty());
    CHECK_EQ(t.apply([](auto& e){return e.addClip("walk",24,true);}),std::string{});
    CHECK(!t.apply([](auto& e){return e.addClip("walk",24,true);}).empty());
    // Unfinished, not broken: it can be saved and opened again, but the game refuses it.
    view=t.view();
    CHECK(view.issues.empty() && view.incomplete.contains("'walk'") && view.clip("walk")->length==0);
    CHECK(!t.runtime().has_value());
    REQUIRE(t.s().save(animPath));
    REQUIRE(t.s().close(animPath));
    t.doc=*t.s().open(animPath);
    CHECK(!t.view().incomplete.empty());

    // Two spritesheets, both texture pages of one of them, and a PNG image.
    CHECK_EQ(t.apply([](auto& e){return done(e.insert("walk",0,{{bodySheet,"walk_2",{},{},{}},{bodySheet,"turn",{},{},{}},
        {faceSheet,"smile",{},{},{}},{{},{},"Art/prop.png",RectI{2,2,20,10},{10,-4.5f}}},3));}),std::string{});
    view=t.view();
    CHECK(view.issues.empty() && view.incomplete.empty());
    REQUIRE(view.clip("walk")!=nullptr);
    CHECK_EQ(view.clip("walk")->length,std::uint64_t{12});
    CHECK_EQ(view.aliases.size(),std::size_t{2});
    CHECK(view.aliases[0].name=="body" && view.aliases[0].uses==2 && view.aliases[1].path==faceSheet);
    // The editor draws what the game draws.
    const auto runtime=t.runtime();
    REQUIRE(runtime.has_value());
    const auto& clip=runtime->clips.at(0);
    for (std::size_t i=0;i<4;++i) {
        const auto& e=view.clip("walk")->exposures[i];
        REQUIRE(e.drawing.has_value());
        CHECK(*e.drawing==clip.frames[i].sprite && e.hold==clip.frames[i].hold && e.start==clip.frameStarts[i]);
    }
    CHECK(clip.frames[0].sprite.pivot==(Vec2{-3.5f,15}) && clip.frames[1].sprite.image.view()=="Art/extra.png");
    for (std::uint64_t frame=0;frame<14;++frame) CHECK_EQ(std::size_t(view.clip("walk")->at(frame)->index),clip.frameAt(frame));
}

SCHUIMM_TEST(Animations_ExposureOperations)
{
    Hero t;
    auto walk=[&]{return sprites(*t.view().clip("walk"));};
    CHECK(walk()==(Names_{"walk_1:2","walk_2:3","smile:1","walk_1:2"}));
    Indices where;
    auto keep=[&](Result<Indices> result)->Status { if (!result) return done(result); where=*result; return {}; };

    CHECK_EQ(t.apply([&](auto& e){return keep(e.move("walk",{0,2},4));}),std::string{});
    CHECK(walk()==(Names_{"walk_2:3","walk_1:2","walk_1:2","smile:1"}) && where==(Indices{2,3}));
    CHECK_EQ(t.apply([&](auto& e){return keep(e.move("walk",{2,3},0));}),std::string{});
    CHECK(walk()==(Names_{"walk_1:2","smile:1","walk_2:3","walk_1:2"}) && where==(Indices{0,1}));
    REQUIRE(t.s().undo());
    REQUIRE(t.s().undo());
    CHECK(t.doc->text==typical); // Formatting included.

    CHECK_EQ(t.apply([&](auto& e){return keep(e.duplicate("walk",{0,1}));}),std::string{});
    CHECK(walk()==(Names_{"walk_1:2","walk_2:3","walk_1:2","walk_2:3","smile:1","walk_1:2"}) && where==(Indices{2,3}));
    REQUIRE(t.s().undo());

    // Both halves of a split add up to the authored hold, and none is empty.
    for (std::uint32_t frame : {0u,2u,5u,6u,8u,9u}) CHECK(!t.apply([&](auto& e){return done(e.split("walk",frame));}).empty());
    CHECK_EQ(t.apply([&](auto& e){return keep(e.split("walk",4));}),std::string{});
    CHECK(walk()==(Names_{"walk_1:2","walk_2:2","walk_2:1","smile:1","walk_1:2"}) && where==(Indices{1,2}));
    CHECK_EQ(t.length("walk"),std::uint64_t{8});
    REQUIRE(t.s().undo());

    // New artwork keeps the hold, whatever kind it is.
    CHECK_EQ(t.apply([](auto& e){return e.replaceArtwork("walk",{1},{{},{},"Art/prop.png",{},{}});}),std::string{});
    CHECK(t.frames()[1]==(Json{{"image","Art/prop.png"},{"hold",3}}));
    CHECK_EQ(t.apply([](auto& e){return e.replaceArtwork("walk",{1,2},{bodySheet,"turn",{},{},{}});}),std::string{});
    CHECK(walk()==(Names_{"walk_1:2","turn:3","turn:1","walk_1:2"}));
    CHECK(!t.apply([](auto& e){return e.replaceArtwork("walk",{1},{bodySheet,"smile",{},{},{}});}).empty());
    REQUIRE(t.s().undo());
    REQUIRE(t.s().undo());

    CHECK_EQ(t.apply([](auto& e){return e.setHold("walk",{2,3},4);}),std::string{});
    CHECK_EQ(t.length("walk"),std::uint64_t{13});
    CHECK(!t.apply([](auto& e){return e.setHold("walk",{2},0);}).empty());
    CHECK(!t.apply([](auto& e){return e.setHold("walk",{4},1);}).empty());
    CHECK(!t.apply([](auto& e){return e.remove("walk",{-1});}).empty());
    REQUIRE(t.s().undo());
    REQUIRE(t.runtime().has_value());
}

SCHUIMM_TEST(Animations_FpsAndLoopKeepTheTiming)
{
    Hero t;
    const auto before=t.json()["clips"]["walk"];
    CHECK_EQ(t.apply([](auto& e){return e.setFps("walk",13);}),std::string{});
    CHECK(t.json()["clips"]["walk"]["frames"]==before["frames"] && t.json()["clips"]["walk"]["events"]==before["events"]);
    CHECK(t.view().clip("walk")->fps==13 && t.view().clip("walk")->length==8);
    CHECK_EQ(t.apply([](auto& e){return e.setLoop("walk",false);}),std::string{});
    // The end of a clip that does not loop can have an event. It then cannot become a loop.
    auto root=t.json();
    root["clips"]["walk"]["events"].push_back({{"frame",8},{"event","stop"}});
    t.set(root.dump(2));
    CHECK(t.view().issues.empty());
    CHECK(t.apply([](auto& e){return e.setLoop("walk",true);}).contains("frame 0"));
    // Nor can it become shorter than its events.
    CHECK(t.apply([](auto& e){return e.remove("walk",{2});}).contains("past the end"));
    CHECK(t.json()==root);
    // Another fps never moves them.
    CHECK_EQ(t.apply([](auto& e){return e.setFps("walk",240);}),std::string{});
}

SCHUIMM_TEST(Animations_ClipsAreAddedCopiedAndRemoved)
{
    Hero t;
    CHECK_EQ(t.apply([](auto& e){return e.duplicateClip("walk","run");}),std::string{});
    CHECK(t.json()["clips"]["run"]==t.json()["clips"]["walk"]);
    CHECK(!t.apply([](auto& e){return e.duplicateClip("walk","idle");}).empty());
    CHECK(!t.apply([](auto& e){return e.renameClip("walk","idle");}).empty());
    CHECK(!t.apply([](auto& e){return e.renameClip("walk","wa lk");}).empty());
    CHECK_EQ(t.apply([](auto& e){return e.renameClip("run","sprint");}),std::string{});
    CHECK(t.view().clip("sprint") && !t.view().clip("run"));
    CHECK(t.apply([](auto& e){return e.removeClip("sprint");}).contains("Confirm"));
    CHECK_EQ(t.apply([](auto& e){return e.removeClip("sprint");},{true,{},false}),std::string{});
    for (int i=0;i<3;++i) REQUIRE(t.s().undo());
    CHECK(t.doc->text==typical && !t.doc->modified());
    for (int i=0;i<3;++i) REQUIRE(t.s().redo());
    CHECK_EQ(t.view().clips.size(),std::size_t{2});
    const std::string longest(200,'a');
    CHECK_EQ(t.apply([&](auto& e){return e.renameClip("idle",longest);}),std::string{});
    CHECK(t.view().clip(longest)!=nullptr);
}

SCHUIMM_TEST(Animations_ExplorerRows)
{
    Hero t;
    auto rows=[&] {
        std::vector<std::string> out;
        for (const auto& row : animationTree(t.view()).rows) out.push_back(row.key+(row.malformed ? "!" : ""));
        return out;
    };
    CHECK(rows()==(std::vector<std::string>{"/clips/idle","/clips/walk","/spritesheets","/spritesheets/body","/spritesheets/face"}));
    const auto tree=animationTree(t.view());
    const auto clip=tree.find("/clips/walk"),alias=tree.find("/spritesheets/face");
    CHECK(clip->kind==NodeKind::AnimationClip && clip->renameable() && clip->deletable() && clip->parent.empty());
    CHECK(alias->kind==NodeKind::AnimationAlias && alias->renameable() && alias->deletable() && alias->parent=="/spritesheets");
    CHECK(freeAlias(t.view().aliases,bodySheet)=="body_2" && freeAlias(t.view().aliases,"Art/Big Cat.sprites.json")=="Big_Cat");
    // A problem marks the clip and the spritesheet it belongs to, and nothing else.
    auto root=t.json();
    root["clips"]["walk"]["frames"][0]["hold"]=0;
    root["spritesheets"]["face"]="Art/lost.sprites.json";
    root["clips"]["idle"]["events"]=Json::array({{{"frame",99},{"event","late"}}});
    t.set(root.dump());
    CHECK(rows()==(std::vector<std::string>{"/clips/idle!","/clips/walk!","/spritesheets","/spritesheets/body","/spritesheets/face!"}));
    t.set(R"({"version":1,"clips":{"a/b":{"fps":1,"loop":true,"frames":[]}}})");
    CHECK(rows()==std::vector<std::string>{"/clips/a~1b!"});
    t.set("[]");
    CHECK(rows().empty());
}

SCHUIMM_TEST(Animations_SpritesheetAliases)
{
    Hero t;
    auto reuse=t.edit();
    CHECK(reuse.alias(bodySheet)==std::string("body") && reuse.alias(faceSheet,"body")==std::string("face"));
    CHECK(reuse.commit(t.s()) && t.doc->text==typical); // Nothing to do.

    // A rename follows every clip, also when a second alias stands for the same sheet.
    CHECK_EQ(t.apply([](auto& e){return e.addAlias("again",bodySheet);}),std::string{});
    CHECK_EQ(t.apply([](auto& e){return e.renameAlias("body","torso");}),std::string{});
    CHECK(t.frames()[0]["sheet"]=="torso" && t.frames()[3]["sheet"]=="torso" && t.frames()[2]["sheet"]=="face");
    CHECK(t.json()["spritesheets"].contains("again") && !t.json()["spritesheets"].contains("body"));
    REQUIRE(t.runtime().has_value());
    CHECK(!t.apply([](auto& e){return e.renameAlias("torso","face");}).empty());

    // Another sheet needs the same sprites.
    CHECK(t.apply([](auto& e){return e.setAlias("torso",faceSheet);}).contains("walk_2"));
    CHECK(!t.apply([](auto& e){return e.setAlias("torso","Art/prop.png");}).empty());
    CHECK(t.apply([](auto& e){return e.removeAlias("torso");}).contains("3 exposures"));
    CHECK(t.apply([](auto& e){return e.removeAlias("torso","face");}).contains("walk_2"));
    CHECK_EQ(t.apply([](auto& e){return e.removeAlias("torso","again");}),std::string{});
    CHECK(t.frames()[1]["sheet"]=="again" && t.json()["spritesheets"].size()==2);
    REQUIRE(t.runtime().has_value());

    CHECK_EQ(freeName("a",[](const auto& n){return n=="a" || n=="a_2";}),std::string("a_3"));
}

SCHUIMM_TEST(Animations_PasteFollowsTheSpritesheetNotItsAlias)
{
    // In the other resource, "body" stands for the face.
    const std::string other="Actors/Hero/other.anim.json";
    Hero t(typical,{{other,R"({"version":1,"spritesheets":{"body":"Actors/Hero/face.sprites.json"},"clips":{"c":{"fps":1,"loop":true,"frames":[]}}})"}});
    const auto copied=copyExposures(t.s(),animPath,"walk",{0,2,3});
    REQUIRE(copied.has_value());
    const auto from=t.runtime();
    REQUIRE(from.has_value());
    auto doc=*t.s().open(other);
    AnimationEdit paste(t.s(),doc,t.store);
    REQUIRE(paste.paste("c",0,*copied)==(Indices{0,1,2}));
    REQUIRE(paste.commit(t.s()));
    const auto to=decodeAnimation(t.s(),other,doc->text);
    REQUIRE(to.has_value());
    const std::array<std::size_t,3> source{0,2,3};
    for (std::size_t i=0;i<3;++i) CHECK(to->clips[0].frames[i]==from->clips[1].frames[source[i]]);
    const auto root=roomSource(doc->text);
    CHECK(root["spritesheets"].size()==2 && root["spritesheets"]["body_2"]==bodySheet && root["clips"]["c"]["frames"][1]["sheet"]=="body");

    // Within one resource nothing is added.
    CHECK_EQ(t.apply([&](auto& e){return done(e.paste("walk",4,*copied));}),std::string{});
    CHECK(t.json()["spritesheets"].size()==2 && t.frames()[4]==t.frames()[0]);
    CHECK(!copyExposures(t.s(),animPath,"walk",{9}) && !copyExposures(t.s(),animPath,"walk",{}) && !copyExposures(t.s(),animPath,"nope",{0}));
}

SCHUIMM_TEST(Animations_StandaloneImages)
{
    Hero t;
    CHECK(t.view().clip("idle")->exposures[1].drawing->source==(RectI{0,0,30,20}));
    CHECK_EQ(t.apply([](auto& e){return e.setComponent("idle",1,0,5);}).contains("outside"),true);
    CHECK_EQ(t.apply([](auto& e){return e.setComponent("idle",1,2,12);}),std::string{});
    CHECK(t.frames("idle")[1]["source"]==(Json{0,0,12,20}));
    CHECK_EQ(t.apply([](auto& e){return e.presetPivot("idle",{0,1},{0.5f,1});}),std::string{});
    CHECK(t.frames("idle")[1]["pivot"]==(Json{6,20}) && t.frames("idle")[0]["pivot"]==(Json{10,16}));
    CHECK_EQ(t.apply([](auto& e){return e.setPivot("idle",{0,1},-100.5f,{});}),std::string{});
    CHECK(t.frames("idle")[1]["pivot"]==(Json{-100.5,20}) && t.frames("idle")[0]["pivot"]==(Json{-100.5,16}));
    CHECK(!t.apply([](auto& e){return e.setPivot("idle",{0},2e6f,{});}).empty());
    CHECK_EQ(t.apply([](auto& e){return e.setSource("idle",1,{});}),std::string{});
    CHECK(!t.frames("idle")[1].contains("source"));
    CHECK(!t.apply([](auto& e){return e.setSource("idle",1,RectI{0,0,31,1});}).empty());
    // Shared artwork is never changed here.
    for (const auto& change : std::vector<std::function<Status(AnimationEdit&)>>{
        [](auto& e){return e.setPivot("walk",{0},1.f,1.f);},[](auto& e){return e.setSource("walk",0,RectI{0,0,1,1});},
        [](auto& e){return e.presetPivot("walk",{0},{0,0});},[](auto& e){return e.setImage("walk",{0},"Art/prop.png");}})
        CHECK(t.apply(change).contains("spritesheet"));
    // A smaller image keeps the authored rectangle, which then needs a repair.
    CHECK_EQ(t.apply([](auto& e){return e.setImage("idle",{0},"Art/face.png");}),std::string{});
    auto view=t.view();
    CHECK(view.issues.size()==1 && !view.clip("idle")->exposures[0].drawing && view.clip("idle")->exposures[1].drawing);
    CHECK_EQ(t.apply([](auto& e){return e.setComponent("idle",0,2,18);}),std::string{}); // Better, not good yet.
    CHECK(!t.apply([](auto& e){return e.setComponent("idle",0,2,19);}).empty());
    CHECK_EQ(t.apply([](auto& e){return e.setComponent("idle",0,2,16);}),std::string{});
    CHECK(t.view().issues.empty() && t.runtime().has_value());
}

SCHUIMM_TEST(Animations_ExactLimits)
{
    Hero t(initialSource(Kind::Animation,""));
    REQUIRE(t.apply([](auto& e){return e.addClip("c",240,false);}).empty());
    const Artwork2D prop{{},{},"Art/prop.png",{},{}};
    CHECK_EQ(t.apply([&](auto& e){return done(e.insert("c",0,std::vector(1024,prop),1024));}),std::string{});
    CHECK_EQ(t.length("c"),std::uint64_t{1u<<20});
    const auto runtime=t.runtime();
    REQUIRE(runtime.has_value());
    CHECK_EQ(runtime->clips[0].length,animation::maxClipLength);
    CHECK(t.apply([&](auto& e){return done(e.insert("c",0,{prop}));}).contains("1024"));
    CHECK(t.apply([](auto& e){return e.setHold("c",{1023},1025);}).contains("longer"));
    CHECK(!t.apply([](auto& e){return e.setHold("c",{0},(1<<20)+1);}).empty());
    Indices all;
    for (int i=1;i<1024;++i) all.insert(i);
    CHECK_EQ(t.apply([&](auto& e){return e.remove("c",all);}),std::string{});
    CHECK_EQ(t.apply([](auto& e){return e.setHold("c",{0},1<<20);}),std::string{});
    CHECK_EQ(t.apply([](auto& e){return done(e.split("c",(1u<<20)-1));}),std::string{});
    CHECK_EQ(t.shown("c",(1u<<20)-1),1);
    CHECK_EQ(t.shown("c",(1u<<20)-2),0);
    REQUIRE(t.runtime().has_value());

    // Too many frames can be reduced in steps, but never added to.
    auto root=t.json();
    root["clips"]["c"]["frames"]=Json::array();
    for (int i=0;i<1030;++i) root["clips"]["c"]["frames"].push_back({{"image","Art/prop.png"}});
    t.set(root.dump());
    CHECK_EQ(t.view().issues.size(),std::size_t{1});
    CHECK(!t.apply([](auto& e){return done(e.duplicate("c",{0}));}).empty());
    CHECK_EQ(t.apply([](auto& e){return e.remove("c",{0});}),std::string{});
    CHECK_EQ(t.view().clip("c")->exposures.size(),std::size_t{1029});
}

SCHUIMM_TEST(Animations_RepairInAnyOrder)
{
    const std::string broken=R"({
  "version": 1,
  "spritesheets": { "body": "Actors/Hero/gone.sprites.json", "face": "Actors/Hero/face.sprites.json" },
  "clips": {
    "a": { "fps": 0, "loop": "yes", "note": "keep me", "frames": [
      { "sheet": "body", "sprite": "walk_1", "hold": 0 },
      { "sheet": "body", "sprite": "jump" },
      { "sheet": "face", "sprite": "frown", "extra": [1,  2] },
      { "image": "Art/prop.png", "source": [25, "x", 20], "pivot": ["left", 7.5] },
      { "image": "Art/gone.png", "source": [0, 0, 400, 400] },
      5 ],
      "events": [ { "frame": -1, "event": "ok" }, { "frame": 40, "event": "late" }, { "frame": 1, "event": "not ok" } ] }
  }
})";
    Hero t(broken);
    const auto view=t.view();
    const auto& a=*view.clip("a");
    CHECK_EQ(a.exposures.size(),std::size_t{6});
    CHECK(a.length==6 && !a.fps && !a.loop);
    CHECK(view.part("/clips/a/fps")->text=="0" && view.part("/clips/a/loop")->text=="yes" && view.part("/clips/a/frames/0/hold")->text=="0");
    CHECK(view.part("/clips/a/frames/3/source",1)->text=="x" && view.part("/clips/a/frames/3/source",3)->state==ValuePart::Missing);
    CHECK(view.part("/clips/a/frames/3/pivot",1)->state==ValuePart::Valid && view.part("/clips/a/frames/3/pivot",0)->text=="left");
    CHECK(view.part("/clips/a/events/0/frame")->text=="-1" && !a.events[0].frame && a.events[1].frame==40u);
    for (const auto& e : a.exposures) CHECK(!e.drawing && (e.index==1 || !e.defect.empty())); // 1 waits for its sheet.

    // Every repair stands on its own, whatever else is wrong. Each starts from the broken text.
    const std::vector<std::function<Status(AnimationEdit&)>> repairs{
        [](auto& e){return e.setFps("a",24);},
        [](auto& e){return e.setLoop("a",false);},
        [](auto& e){return e.setLoop("a",true);},
        [](auto& e){return e.setHold("a",{0},1<<19);},
        [](auto& e){return e.setAlias("body",bodySheet);},     // Reveals that there is no "jump".
        [](auto& e){return e.removeAlias("body","face");},
        [](auto& e){return e.replaceArtwork("a",{2},{faceSheet,"smile",{},{},{}});},
        [](auto& e){return e.setComponent("a",3,1,0);},
        [](auto& e){return e.setComponent("a",3,3,20);},
        [](auto& e){return e.setPivot("a",{3},3.f,{});},
        [](auto& e){return e.setImage("a",{4},"Art/prop.png");},
        [](auto& e){return e.replaceArtwork("a",{5},{{},{},"Art/prop.png",{},{}});},
        [](auto& e){return e.remove("a",{0});},
        [](auto& e){return done(e.move("a",{5},0));},
        [](auto& e){return done(e.insert("a",3,{{faceSheet,"smile",{},{},{}}}));},
        [](auto& e){return done(e.setEventFrame("a",{0},2));},
        [](auto& e){return done(e.setEventFrame("a",{1},2));},
        [](auto& e){return e.renameEvents("a",{1},"later");},    // Its frame is still wrong.
        [](auto& e){return e.renameEvents("a",{2},"ok");},
        [](auto& e){return done(e.moveEvents("a",{2},1));},      // Its name is still wrong.
        [](auto& e){return done(e.addEvent("a",1,"new"));},
        [](auto& e){return e.removeEvents("a",{0});},
        [](auto& e){e.eventsFollow=true; return done(e.move("a",{5},0));},
        [](auto& e){return e.renameClip("a","b");},
        [](auto& e){return e.renameAlias("body","torso");}};
    for (std::size_t i=0;i<repairs.size();++i) {
        const auto failure=t.apply(repairs[i]);
        if (!failure.empty()) CHECK_EQ("repair "+std::to_string(i)+": "+failure,std::string{});
        else REQUIRE(t.s().undo());
    }
    CHECK(t.doc->text==broken);

    // A repair leaves the other values alone, and a wrong new value is refused.
    CHECK_EQ(t.apply([](auto& e){return e.setPivot("a",{3},3.f,{});}),std::string{});
    CHECK(t.frames("a")[3]["pivot"]==(Json{3,7.5}) && t.frames("a")[3]["source"]==(Json{25,"x",20}));
    CHECK(!t.apply([](auto& e){return e.setComponent("a",3,3,21);}).empty());
    CHECK_EQ(t.apply([](auto& e){return e.replaceArtwork("a",{2},{faceSheet,"smile",{},{},{}});}),std::string{});
    CHECK(t.frames("a")[2]["extra"]==(Json{1,2}) && t.json()["clips"]["a"]["note"]=="keep me" && t.doc->text.contains("[1,  2]"));
}

SCHUIMM_TEST(Animations_ProblemsOfASpritesheetAreItsOwn)
{
    Hero t;
    REQUIRE(t.s().open(faceSheet));
    REQUIRE(t.s().edit(faceSheet,R"({"version":1,"pages":{"p":"Art/face.png"},"sprites":{"smile":{"page":"p","source":[0,0,8,8]},"walk_1":{"page":"p","source":[8,8,80,8]}}})"));
    auto view=t.view(); // The unsaved sheet counts.
    CHECK(view.issues.size()==1 && view.aliases[1].defect.contains(faceSheet));
    CHECK(view.clip("walk")->exposures[2].drawing.has_value());
    CHECK_EQ(t.apply([](auto& e){return e.setHold("walk",{2},9);}),std::string{});
    CHECK(!t.runtime().has_value());
    // A removed sprite is a problem of the frames that show it.
    REQUIRE(t.s().edit(faceSheet,R"({"version":1,"pages":{"p":"Art/face.png"},"sprites":{"walk_1":{"page":"p","source":[8,8,8,8]}}})"));
    view=t.view();
    CHECK(view.issues.size()==1 && view.clip("walk")->exposures[2].defect.contains("smile"));
}

namespace {
const std::string actor=R"({"version":1,"id":"hero","animation_resources":{"main":"Actors/Hero/hero.anim.json","x":"Actors/Hero/other.anim.json"},
  "default_animation":"idle","animations":{
    "idle":{"any":{"resource":"main","clip":"idle"}},
    "walk":{"south":{"resource":"main","clip":"walk"},"east":{"resource":"x","clip":"walk"},"west":{"resource":"main","clip":"walk","flip_x":true},"fallback":"south"}}})";
const std::string artwork=R"("animation_resources":{"r":"Actors/Hero/hero.anim.json","x":"Actors/Hero/other.anim.json"},"default_animation":"go",
    "animations":{"go":{"resource":"r","clip":"walk"},"other":{"resource":"x","clip":"walk"}})";
std::map<std::string,std::string> users()
{
    return {{"Actors/Hero/other.anim.json",R"({"version":1,"clips":{"walk":{"fps":1,"loop":true,"frames":[{"image":"Art/prop.png"}]}}})"},
            {"Actors/Hero/hero.actor.json",actor},
            {"Rooms/hall.room.json",R"({"version":1,"id":"hall","size":{"width":64,"height":32},"objects":[{"id":"o","position":[0,0],)"+artwork+
                R"(}],"layers":[{"id":"sky",)"+artwork+"}]}"},
            {"Interfaces/hud.interface.json",R"({"version":1,"id":"hud","objects":[{"id":"o","position":[0,0],)"+artwork+"}]}"},
            {"Items/orb.item.json",R"({"version":1,"id":"orb",)"+artwork+"}"},
            {"Scripts/Uses.sch","func test() -> void:\n\tvar name: string = \"walk\"\n"}};
}
std::string withCursor(Hero& t)
{
    const auto game=t.project->game;
    auto root=roomSource(t.s().source(game));
    root["cursors"]={{{"id","a"},{"animation",animPath},{"clip","walk"}},{{"id","b"},{"animation","Actors/Hero/other.anim.json"},{"clip","walk"}}};
    REQUIRE(t.s().open(game));
    REQUIRE(t.s().edit(game,root.dump(2)));
    return game;
}
} // namespace

SCHUIMM_TEST(Animations_RenamedClipsKeepTheirReferences)
{
    Hero t(typical,users());
    const auto game=withCursor(t);
    const auto uses=clipUses(t.s(),animPath,{"walk"});
    CHECK_EQ(uses.uses.size(),std::size_t{7});
    CHECK(uses.unreadable.empty() && uses.conflicts.empty() && uses.scripts.size()==1);
    std::map<std::string,std::string> before;
    for (const auto& use : uses.uses) before[use.path]=t.s().source(use.path);
    CHECK_EQ(t.apply([](auto& e){return e.renameClip("walk","stroll");}),std::string{});
    CHECK(clipUses(t.s(),animPath,{"walk"}).uses.empty() && clipUses(t.s(),animPath,{"stroll"}).uses.size()==7);
    CHECK_EQ(clipUses(t.s(),"Actors/Hero/other.anim.json",{"walk"}).uses.size(),std::size_t{6}); // Untouched.
    const auto hero=roomSource(t.s().source("Actors/Hero/hero.actor.json"));
    CHECK(hero["animations"].contains("walk") && hero["animations"]["walk"]["west"]["clip"]=="stroll" && hero["animations"]["walk"]["west"]["flip_x"]==true);
    CHECK(roomSource(t.s().source(game))["cursors"][0]["clip"]=="stroll");
    REQUIRE(t.s().undo()); // One step for everything.
    for (const auto& [file,text] : before) CHECK(t.s().source(file)==text);
    CHECK(t.doc->text==typical);
    REQUIRE(t.s().redo());
    CHECK_EQ(clipUses(t.s(),animPath,{"stroll"}).uses.size(),std::size_t{7});
}

SCHUIMM_TEST(Animations_UsedClipsNeedAReplacement)
{
    Hero t(typical,users());
    (void)withCursor(t);
    auto edit=t.edit();
    REQUIRE(edit.removeClip("walk"));
    CHECK(edit.removed()==Names_{"walk"} && edit.affected(t.s()).uses.size()==7);
    CHECK(edit.commit(t.s(),{true,{},false}).error().message.contains("still used"));
    CHECK(!edit.commit(t.s(),{true,{{"walk","gone"}},false}));
    CHECK(t.doc->text==typical);
    REQUIRE(edit.commit(t.s(),{true,{{"walk","idle"}},false}));
    CHECK_EQ(clipUses(t.s(),animPath,{"idle"}).uses.size(),std::size_t{8});
    REQUIRE(t.s().undo());

    // A resource that cannot be checked stops the change until the designer accepts it.
    const std::string room="Rooms/hall.room.json";
    REQUIRE(t.s().open(room));
    const auto good=t.s().source(room);
    auto odd=roomSource(good);
    odd["objects"][0]["animations"]=Json::array({{{"resource","r"},{"clip","walk"}}});
    REQUIRE(t.s().edit(room,odd.dump()));
    auto blocked=t.edit();
    REQUIRE(blocked.renameClip("walk","stroll"));
    CHECK(blocked.commit(t.s()).error().message.contains("/objects/0/animations"));
    REQUIRE(blocked.commit(t.s(),{false,{},true}));
    REQUIRE(t.s().undo());
    // An error that cannot hide the name is no obstacle.
    odd=roomSource(good);
    odd["objects"][0]["animations"]["odd"]=12;
    odd["objects"][0]["position"]="left";
    REQUIRE(t.s().edit(room,odd.dump()));
    CHECK_EQ(t.apply([](auto& e){return e.renameClip("walk","stroll");}),std::string{});
    REQUIRE(t.s().undo());

    // Nor may a document be skipped that differs from its file.
    REQUIRE(t.s().edit(room,good+" "));
    t.put(room,good+"\n\n");
    REQUIRE(t.s().refresh());
    REQUIRE(t.s().documents().at(room)->conflict);
    CHECK(t.apply([](auto& e){return e.renameClip("walk","stroll");}).contains(room));
    REQUIRE(t.s().resolve(room,false));
    REQUIRE(fs::remove(t.disk(room)));
    REQUIRE(t.s().refresh());
    CHECK(t.apply([](auto& e){return e.renameClip("walk","stroll");}).contains(room));
    CHECK(t.doc->text==typical);
}

// The runtime also accepts paths such as "./Actors/Hero/hero.anim.json". They mean the same file.
SCHUIMM_TEST(Animations_PathsWrittenDifferentlyAreTheSameFile)
{
    auto files=users();
    for (auto& [file,text] : files) {
        const std::string plain="\"Actors/Hero/hero.anim.json\"";
        if (const auto at=text.find(plain); at!=text.npos) text.replace(at,plain.size(),"\"./Actors//Hero/../Hero/hero.anim.json\"");
        if (const auto at=text.rfind(plain); at!=text.npos) text.replace(at,plain.size(),"\"./Actors/Hero/hero.anim.json\"");
    }
    Hero t(typical,files);
    const auto game=withCursor(t);
    auto root=roomSource(t.s().source(game));
    root["cursors"][0]["animation"]="Actors/./Hero/hero.anim.json";
    REQUIRE(t.s().edit(game,root.dump(2)));
    CHECK_EQ(clipUses(t.s(),animPath,{"walk"}).uses.size(),std::size_t{7});
    CHECK_EQ(t.apply([](auto& e){return e.renameClip("walk","stroll");}),std::string{});
    CHECK_EQ(clipUses(t.s(),animPath,{"stroll"}).uses.size(),std::size_t{7});
    CHECK(t.s().source("Actors/Hero/hero.actor.json").contains("./Actors//Hero/../Hero/hero.anim.json"));
    REQUIRE(t.s().undo());

    // The animation itself may name its spritesheets and images like that.
    auto own=t.json();
    own["spritesheets"]["body"]="./Actors/Hero/body.sprites.json";
    own["clips"]["idle"]["frames"][0]["image"]="Art//prop.png";
    t.set(own.dump(2));
    REQUIRE(t.runtime().has_value());
    const auto view=t.view();
    CHECK(view.issues.empty() && view.clip("walk")->exposures[0].drawing.has_value() && view.clip("idle")->exposures[0].drawing.has_value());
    // No second name for a spritesheet that has one.
    CHECK_EQ(t.apply([](auto& e){return done(e.insert("walk",0,{{bodySheet,"walk_2",{},{},{}}}));}),std::string{});
    CHECK_EQ(t.view().aliases.size(),std::size_t{2});
    CHECK_EQ(t.apply([](auto& e){return e.setComponent("idle",0,2,10);}),std::string{});
    CHECK(t.json()["spritesheets"]["body"]=="./Actors/Hero/body.sprites.json" && t.frames("idle")[0]["image"]=="Art//prop.png");
}

// Valid JSON with the clip where the format has no reference. Each refuses a rename and a removal,
// and names the place. A clip that the part does not spell is free to change.
SCHUIMM_TEST(Animations_MalformedUsersAreReported)
{
    Hero t;
    const std::string a="Actors/Hero/hero.actor.json",r="Rooms/hall.room.json",i="Interfaces/hud.interface.json",o="Items/orb.item.json";
    const std::string head=R"({"version":1,"animation_resources":{"r":"Actors/Hero/hero.anim.json","x":"Actors/Hero/other.anim.json"},)";
    const std::string art=R"("animation_resources":{"r":"Actors/Hero/hero.anim.json","x":"Actors/Hero/other.anim.json"},"animations":)";
    const std::string go=R"({"resource":"r","clip":"walk"})";
    struct Case { std::string file,text,pointer; };
    const std::vector<Case> hidden{
        {a,head+R"("animations":[{"any":)"+go+"}]}","/animations"},
        {a,head+R"("animations":{"a/b":[)"+go+"]}}","/animations/a~1b"},
        {a,head+R"("animations":{"w":{"south":["r","walk"]}}})","/animations/w/south"},
        {a,head+R"("animations":{"w":{"up":{"resource":"r","clip":["walk"]}}}})","/animations/w/up"},
        {a,head+R"("animations":{"w":{"any":{"clip":"walk"}}}})","/animations/w/any"},
        {a,head+R"("animations":{"w":{"any":{"resource":"gone","clip":"walk"}}}})","/animations/w/any"},
        {a,head+R"("animations":{"w":{"any":{"resource":5,"clip":"walk"}}}})","/animations/w/any"},
        {a,head+R"("animation":{"w":{"any":)"+go+"}}}","/animation/w/any"},
        {a,head+R"("rig":"Actors/Hero/hero.rig.json","animations":{"w":{"any":)"+go+"}}}","/animations/w/any"},
        {a,R"({"version":1,"animation_resources":"Actors/Hero/hero.anim.json","animations":{"w":{"any":)"+go+"}}}","/animations/w/any"},
        {r,R"({"version":1,"objects":{"o":{)"+art+R"({"go":)"+go+"}}}}","/objects"},
        {r,R"({"version":1,"objects":[{)"+art+"["+go+"]}]}","/objects/0/animations"},
        {r,R"({"version":1,"layers":[{},{)"+art+R"({"go":"walk"}}]})","/layers/1/animations/go"},
        {r,R"({"version":1,"layers":[[{)"+art+R"({"go":)"+go+"}}]]}","/layers/0"},
        {r,R"({"version":1,"background":{)"+art+R"({"go":)"+go+"}}}","/background/animations/go"},
        {i,R"({"version":1,"objects":[{)"+art+R"({"go":{"resource":"R","clip":"walk"}}}]})","/objects/0/animations/go"},
        {o,head+R"("animations":{"go":[)"+go+"]}}","/animations/go"},
        {t.project->game,R"({"version":1,"cursors":{"a":{"animation":"Actors/Hero/hero.anim.json","clip":"walk"}}})","/cursors"},
        {t.project->game,R"({"version":1,"cursors":[{"id":"Actors/Hero/hero.anim.json","clip":"walk"}]})","/cursors/0"},
        {t.project->game,R"({"version":1,"cursors":[{"animation":["Actors/Hero/hero.anim.json"],"clip":"walk"}]})","/cursors/0"}};
    for (const auto& c : hidden) {
        const bool listed=t.s().index().contains(c.file);
        const auto old=listed ? t.s().source(c.file) : std::string{};
        t.put(c.file,c.text);
        REQUIRE(t.s().refresh());
        const auto uses=clipUses(t.s(),animPath,{"walk"});
        CHECK_EQ(c.file+c.pointer+" "+std::to_string(uses.unreadable.size()),c.file+c.pointer+" 1");
        REQUIRE(uses.unreadable.size()==1);
        CHECK_EQ(uses.unreadable[0].path+uses.unreadable[0].pointer,c.file+c.pointer);
        CHECK(uses.uses.empty() && uses.conflicts.empty());
        for (bool rename : {true,false}) {
            const auto failure=t.apply([&](auto& e){return rename ? e.renameClip("walk","stroll") : e.removeClip("walk");},{true,{{"walk","idle"}},false});
            CHECK(failure.contains(c.file) && failure.contains(c.pointer));
        }
        CHECK(t.doc->text==typical);
        CHECK(clipUses(t.s(),animPath,{"idle"}).unreadable.empty());
        // Accepted, the animation changes and the malformed resource stays as it is.
        CHECK_EQ(t.apply([](auto& e){return e.renameClip("walk","stroll");},{false,{},true}),std::string{});
        CHECK(t.s().source(c.file)==c.text);
        REQUIRE(t.s().undo());
        if (listed) t.put(c.file,old); else REQUIRE(fs::remove(t.disk(c.file)));
        REQUIRE(t.s().refresh());
    }
    // The same word, but certainly not this clip.
    for (const auto& c : std::vector<Case>{
        {a,head+R"("name":"walk","default_animation":"walk","animations":{"walk":{"any":{"resource":"x","clip":"walk"},"on_finish":"walk"}}})",""},
        {a,R"({"version":1,"rig":"Actors/Hero/hero.rig.json","animations":{"walk":{"any":{"clip":"Actors/Hero/walk.clip.json"}}}})",""},
        {r,R"({"version":1,"objects":[{"id":"walk",)"+art+R"({"walk":{"resource":"x","clip":"walk"},"go":{"resource":"r","clip":5}}}]})",""},
        {t.project->game,R"({"version":1,"cursors":[{"id":"walk","animation":"Actors/Hero/other.anim.json","clip":"walk"}]})",""}}) {
        const bool listed=t.s().index().contains(c.file);
        const auto old=listed ? t.s().source(c.file) : std::string{};
        t.put(c.file,c.text);
        REQUIRE(t.s().refresh());
        const auto uses=clipUses(t.s(),animPath,{"walk"});
        CHECK(uses.uses.empty() && uses.unreadable.empty() && uses.conflicts.empty());
        if (listed) t.put(c.file,old); else REQUIRE(fs::remove(t.disk(c.file)));
        REQUIRE(t.s().refresh());
    }
}

// A missing or conflicting user of a clip blocks the change, whatever its kind and whatever the
// designer accepts.
SCHUIMM_TEST(Animations_MissingAndConflictingUsersBlock)
{
    Hero t(typical,users());
    const auto game=withCursor(t);
    REQUIRE(t.s().saveAll());
    const NameResolution most{true,{{"walk","idle"}},true};
    const auto blocked=[&](const std::string& file) {
        for (bool rename : {true,false}) {
            const auto failure=t.apply([&](auto& e){return rename ? e.renameClip("walk","stroll") : e.removeClip("walk");},most);
            CHECK(failure.contains(file));
        }
        CHECK(t.doc->text==typical);
    };
    for (const auto& file : {std::string("Actors/Hero/hero.actor.json"),std::string("Rooms/hall.room.json"),
                                   std::string("Interfaces/hud.interface.json"),std::string("Items/orb.item.json"),game}) {
        REQUIRE(t.s().open(file));
        const auto text=t.s().source(file);
        if (file!=game) { // The project cannot be read without its game.
            REQUIRE(fs::remove(t.disk(file)));
            REQUIRE(t.s().refresh());
            REQUIRE(t.s().documents().at(file)->missing);
            CHECK(clipUses(t.s(),animPath,{"walk"}).conflicts==Names_{file});
            blocked(file);
            t.put(file,text);
            REQUIRE(t.s().refresh());
        }
        // Another program removed the reference from the file, but not from the open document.
        REQUIRE(t.s().edit(file,text+" "));
        t.put(file,R"({"version":1,"id":"other"})");
        REQUIRE(t.s().refresh());
        REQUIRE(t.s().documents().at(file)->conflict);
        blocked(file);
        // The other way round.
        REQUIRE(t.s().resolve(file,false));
        REQUIRE(t.s().edit(file,R"({"version":1,"id":"mine"})"));
        t.put(file,text);
        REQUIRE(t.s().refresh());
        REQUIRE(t.s().documents().at(file)->conflict);
        blocked(file);
        REQUIRE(t.s().resolve(file,false));
        CHECK(t.s().source(file)==text);
    }
    CHECK_EQ(t.apply([](auto& e){return e.renameClip("walk","stroll");}),std::string{});
    CHECK_EQ(clipUses(t.s(),animPath,{"stroll"}).uses.size(),std::size_t{7});
}

// Some tools write every letter outside ASCII as an escape. Such a file cannot be read either.
SCHUIMM_TEST(Animations_EscapedPathsInBrokenUsers)
{
    Hero t;
    const std::string path="Actors/H\xC3\xA9ro.anim.json",room="Rooms/hall.room.json";
    t.put(path,typical);
    t.put(room,R"({"version":1,"objects":[{"animation_resources":{"r":"Actors/H\u00e9ro.anim.json"},"animations":{"go":{"resource":"r","clip":"walk"}}}]})");
    REQUIRE(t.s().refresh());
    CHECK_EQ(clipUses(t.s(),path,{"walk"}).uses.size(),std::size_t{1});
    t.put(room,R"({"version":1,"objects":[{"animation_resources":{"r":"Actors/H\u00e9ro.anim.json"},)");
    REQUIRE(t.s().refresh());
    CHECK_EQ(clipUses(t.s(),path,{"walk"}).unreadable.size(),std::size_t{1});
    t.put(room,R"({"version":1,"objects":[)");
    REQUIRE(t.s().refresh());
    CHECK(clipUses(t.s(),path,{"walk"}).unreadable.empty());
}

// Undo and redo of a rename change every document or none.
SCHUIMM_TEST(Animations_GroupedUndoIsAllOrNothing)
{
    Hero t(typical,users());
    const std::string room="Rooms/hall.room.json";
    // Only the name changes in the text of the others, whatever their layout.
    const std::string styled="{ \"version\":1,\"id\":\"hall\", \"size\":{\"width\":64,\"height\":32},\n\n\t\"odd\" : [1,  2],\n\"layers\":[ { \"id\":\"sky\", "
        "\"animation_resources\":{\"r\":\"Actors/Hero/hero.anim.json\"},\"default_animation\":\"go\",\"animations\":{\"go\":{\"clip\":  \"walk\",\"resource\":\"r\"}}}]}";
    t.put(room,styled);
    REQUIRE(t.s().refresh());
    CHECK_EQ(t.apply([](auto& e){return e.renameClip("walk","stroll");}),std::string{});
    auto expected=styled;
    expected.replace(expected.find("\"walk\""),6,"\"stroll\"");
    CHECK_EQ(t.s().source(room),expected);

    std::map<std::string,std::string> now;
    auto keep=[&] { now.clear(); for (const auto& [file,doc] : t.s().documents()) now[file]=doc->text; };
    auto same=[&] { for (const auto& [file,text] : now) CHECK(t.s().source(file)==text); };
    const auto refused=[&](bool forward) {
        keep();
        CHECK(!(forward ? t.s().redo() : t.s().undo()));
        same();
    };
    const auto uses=[&](const char* clip) { return clipUses(t.s(),animPath,{clip}).uses.size(); };
    // One of them changed on disk, or its file is gone.
    t.put(room,styled+"\n");
    REQUIRE(t.s().refresh());
    REQUIRE(t.s().documents().at(room)->conflict);
    refused(false);
    REQUIRE(fs::remove(t.disk(room)));
    REQUIRE(t.s().refresh());
    REQUIRE(t.s().documents().at(room)->missing);
    refused(false);
    t.put(room,styled);
    REQUIRE(t.s().refresh()); // As it was, so nothing is left to resolve.
    REQUIRE(t.s().undo());
    CHECK(t.doc->text==typical && t.s().source(room)==styled && uses("walk")==5);
    REQUIRE(t.s().redo());
    CHECK(t.s().source(room)==expected && uses("stroll")==5 && !uses("walk"));
    REQUIRE(t.s().undo());
    // A document without changes takes over what is on disk. The old redo no longer fits it.
    t.put(room,styled+"\n");
    REQUIRE(t.s().refresh());
    CHECK(!t.s().documents().at(room)->conflict && t.s().source(room)==styled+"\n");
    refused(true);
    CHECK(t.doc->text==typical && uses("walk")==5);
}

// Several renames and removals in one change end up where the clips are in the end.
SCHUIMM_TEST(Animations_NamesAreFollowedThroughOneChange)
{
    Hero t(typical,users());
    const auto actorClip=[&](const char* animation,const char* facing) {
        return roomSource(t.s().source("Actors/Hero/hero.actor.json"))["animations"][animation][facing]["clip"].get<std::string>();
    };
    // Swapped.
    CHECK_EQ(t.apply([](auto& e)->Status {
        for (auto [from,to] : {std::pair{"walk","tmp"},{"idle","walk"},{"tmp","idle"}}) if (auto done=e.renameClip(from,to); !done) return done;
        return {};
    }),std::string{});
    CHECK(actorClip("walk","south")=="idle" && actorClip("idle","any")=="walk" && actorClip("walk","east")=="walk");
    REQUIRE(t.s().undo());
    // Renamed and then removed: still a removal of a clip in use.
    auto edit=t.edit();
    REQUIRE(edit.renameClip("walk","stroll") && edit.removeClip("stroll"));
    CHECK(edit.removed()==Names_{"walk"});
    CHECK(!edit.commit(t.s()));
    CHECK(!edit.commit(t.s(),{true,{},false}));
    REQUIRE(edit.commit(t.s(),{true,{{"walk","idle"}},false}));
    CHECK(actorClip("walk","south")=="idle");
    REQUIRE(t.s().undo());
    // A new clip under the old name does not take the references.
    CHECK_EQ(t.apply([](auto& e)->Status {
        if (auto done=e.renameClip("walk","stroll"); !done) return done;
        if (auto done=e.duplicateClip("idle","walk"); !done) return done;
        return e.renameClip("walk","rest");
    }),std::string{});
    CHECK(actorClip("walk","south")=="stroll");
}

// A spritesheet name that a malformed clip may use is not changed behind its back.
SCHUIMM_TEST(Animations_SpritesheetNamesInMalformedClips)
{
    const std::string ref=R"({"sheet":"body","sprite":"walk_1"})";
    for (const auto& [clip,place] : std::vector<std::pair<std::string,std::string>>{
        {R"({"fps":9,"loop":true,"frames":{"0":)"+ref+"}}","/clips/odd/frames"},{"["+ref+"]","/clips/odd"},
        {R"({"fps":9,"loop":true,"frames":[)"+("["+ref+"]")+"]}","/clips/odd/frames/0"},
        {R"({"fps":9,"loop":true,"frames":[{"sheet":["body"],"sprite":"walk_1"}]})","/clips/odd/frames/0"},
        {R"({"fps":9,"loop":true,"frame":[)"+ref+"]}","/clips/odd/frame"}}) {
        Hero t;
        auto root=t.json();
        root["clips"]["odd"]=roomSource("{\"v\":"+clip+"}")["v"];
        t.set(root.dump(2));
        const auto text=t.doc->text;
        for (const auto& failure : {t.apply([](auto& e){return e.renameAlias("body","torso");}),t.apply([](auto& e){return e.removeAlias("body","face");})}) {
            if (!failure.contains(place)) CHECK_EQ(place,failure);
        }
        CHECK(t.doc->text==text);
        // The other name is not in it.
        CHECK_EQ(t.apply([](auto& e){return e.renameAlias("face","head");}),std::string{});
    }
}

// Another spritesheet under the same name changes what such references show.
SCHUIMM_TEST(Animations_ReassignedSpritesheetsInMalformedClips)
{
    const std::string other="Actors/Hero/other.sprites.json";
    Hero t(typical,{{other,R"({"version":1,"pages":{"p":"Art/body.png"},"grids":[{"page":"p","origin":[0,0],"cell_size":[16,16],"columns":2,"rows":1,"pivot":[0,0],"names":["walk_1","walk_2"]}]})"}});
    auto root=t.json();
    root["clips"]["odd"]={{"fps",9},{"loop",true},{"frames",Json::array({{{"sheet",{"body"}},{"sprite","walk_1"}}})}};
    t.set(root.dump(2));
    const auto text=t.doc->text;
    CHECK(t.apply([&](auto& e){return e.setAlias("body",other);}).contains("/clips/odd/frames/0"));
    CHECK(t.doc->text==text);
    CHECK_EQ(t.apply([](auto& e){return e.setAlias("body",bodySheet);}),std::string{}); // The same one.
    CHECK(t.apply([&](auto& e){return e.setAlias("face",other);}).contains("smile")); // Not hidden, but wrong.
    // Nor may a rename give them a spritesheet that they did not have.
    root["clips"]["odd"]["frames"][0]["sheet"]=Json::array({"head"});
    t.set(root.dump(2));
    CHECK(t.apply([](auto& e){return e.renameAlias("face","head");}).contains("/clips/odd/frames/0"));
    CHECK_EQ(t.apply([&](auto& e){return e.setAlias("body",other);}),std::string{});
    // A missing spritesheet can always be replaced.
    for (const Json& missing : {Json("Actors/Hero/gone.sprites.json"),Json(5)}) {
        root["clips"]["odd"]["frames"][0]["sheet"]=Json::array({"body"});
        root["spritesheets"]["body"]=missing;
        t.set(root.dump(2));
        CHECK_EQ(t.apply([&](auto& e){return e.setAlias("body",other);}),std::string{});
        CHECK(t.view().clip("walk")->exposures[0].drawing.has_value());
    }
}

// An exposure keeps its own problems, and never passes them on to one that had none.
SCHUIMM_TEST(Animations_ProblemsStayWithTheirExposure)
{
    const std::string broken=R"({"version":1,"spritesheets":{"body":"Actors/Hero/body.sprites.json"},"clips":{"c":{"fps":9,"loop":true,"frames":[
        {"image":"Art/prop.png","source":[0,0,40,20]},{"image":"Art/prop.png","source":[0,0,30,20]},{"image":"Art/prop.png","source":[0,0,40,20]}]},
        "d":{"fps":9,"loop":true,"frames":[{"image":"Art/prop.png"}]}}})";
    Hero t(broken);
    const auto issues=[&] {
        std::vector<std::string> out;
        for (const auto& issue : t.view().issues) out.push_back(issue.key.substr(std::string("/clips/").size()));
        return out;
    };
    const auto wide=[](AnimationEdit& e,int i) { return e.setComponent("c",i,2,40); };
    using Change=std::function<Status(AnimationEdit&)>;
    REQUIRE(issues()==(Names_{"c/frames/0","c/frames/2"}));
    // The same wrong rectangle in a good exposure is a new problem, also when one of the others is
    // repaired, or goes away, in the same change.
    for (const Change& change : std::vector<Change>{
        [&](auto& e){return wide(e,1);},
        [&](auto& e){if (auto done=e.setComponent("c",0,2,30); !done) return done; return wide(e,1);},
        [&](auto& e){if (auto done=e.remove("c",{0}); !done) return done; return wide(e,0);},
        [&](auto& e){if (auto moved=e.move("c",{1},0); !moved) return done(moved); return wide(e,0);},
        [&](auto& e){if (auto copies=e.duplicate("c",{1}); !copies) return done(copies); return wide(e,2);},
        [&](auto& e){if (auto placed=e.insert("c",1,{{{},{},"Art/prop.png",RectI{0,0,30,20},{}}}); !placed) return done(placed); return wide(e,1);},
        [&](auto& e){return done(e.insert("c",0,{{{},{},"Art/prop.png",RectI{0,0,40,20},{}}}));},
        [&](auto& e){if (auto copy=e.duplicateClip("d","e"); !copy) return copy; return e.setComponent("e",0,2,40);},
        [&](auto& e){if (auto gone=e.removeClip("c"); !gone) return gone; if (auto copy=e.duplicateClip("d","c"); !copy) return copy; return e.setComponent("c",0,2,40);}})
        CHECK(t.apply(change,{true,{},false}).contains("outside"));
    CHECK(t.doc->text==broken);

    // What was wrong may move, be copied on purpose and be left for later.
    const auto accept=[&](const Change& change,const Names_& left) {
        CHECK_EQ(t.apply(change,{true,{},false}),std::string{});
        CHECK(issues()==left);
        REQUIRE(t.s().undo());
        CHECK(t.doc->text==broken);
    };
    accept([](auto& e){return done(e.move("c",{0},2));},{"c/frames/1","c/frames/2"});
    accept([](auto& e){return done(e.move("c",{0,2},2));},{"c/frames/1","c/frames/2"});
    accept([](auto& e){return done(e.duplicate("c",{0,1}));},{"c/frames/0","c/frames/2","c/frames/4"});
    accept([](auto& e){return e.remove("c",{0});},{"c/frames/1"});
    accept([](auto& e){return e.setHold("c",{0},4);},{"c/frames/0","c/frames/2"});
    accept([](auto& e){if (auto held=e.setHold("c",{0},4); !held) return held; return done(e.split("c",2));},{"c/frames/0","c/frames/1","c/frames/3"});
    accept([](auto& e){return e.duplicateClip("c","e");},{"c/frames/0","c/frames/2","e/frames/0","e/frames/2"});
    accept([](auto& e){if (auto moved=e.move("c",{0},2); !moved) return done(moved); if (auto copy=e.duplicateClip("c","e"); !copy) return copy; return e.renameClip("c","f");},
           {"e/frames/1","e/frames/2","f/frames/1","f/frames/2"});
    accept([](auto& e){if (auto moved=e.move("c",{0},2); !moved) return done(moved); return e.setComponent("c",1,2,35);},{"c/frames/1","c/frames/2"}); // Less wrong.
    // Another image for a moved exposure may leave its own rectangle outside.
    accept([](auto& e){if (auto moved=e.move("c",{0},2); !moved) return done(moved); return e.setImage("c",{1},"Art/face.png");},{"c/frames/1","c/frames/1","c/frames/2"});

    // Paste copies an exposure of the same clip. Elsewhere it would be a new problem.
    const auto copied=copyExposures(t.s(),animPath,"c",{0});
    REQUIRE(copied.has_value());
    accept([&](auto& e){return done(e.paste("c",1,*copied));},{"c/frames/0","c/frames/1","c/frames/3"});
    CHECK(t.apply([&](auto& e){return done(e.paste("d",0,*copied));}).contains("outside"));
}

// The problem of an event is known by its frame and name, which every edit of an event checks.
SCHUIMM_TEST(Animations_ProblemsOfEventsDoNotSpread)
{
    Hero t(R"({"version":1,"clips":{"c":{"fps":9,"loop":false,"frames":[{"image":"Art/prop.png","hold":4}],"events":[
        {"frame":9,"event":"late"},{"frame":1,"event":"late"},{"frame":2,"event":"not ok"},{"frame":3,"event":"ok"}]}}})");
    const auto text=t.doc->text;
    REQUIRE(t.view().issues.size()==2);
    CHECK(!t.apply([](auto& e){return done(e.setEventFrame("c",{1},9));}).empty());
    CHECK(!t.apply([](auto& e){return done(e.moveEvents("c",{1},8));}).empty());
    CHECK(!t.apply([](auto& e){return e.renameEvents("c",{3},"not ok");}).empty());
    CHECK(!t.apply([](auto& e){return done(e.addEvent("c",9,"late"));}).empty());
    CHECK(!t.apply([](auto& e){return done(e.duplicateEvents("c",{1},9));}).empty());
    CHECK(t.doc->text==text);
    CHECK_EQ(t.apply([](auto& e){return done(e.duplicateEvents("c",{2},1));}),std::string{}); // On purpose.
    CHECK(t.view().issues.size()==3);
}

// Any two problems can be repaired in either order, each in its own change.
SCHUIMM_TEST(Animations_TwoProblemsInEitherOrder)
{
    using Change=std::function<Status(AnimationEdit&)>;
    struct Defect { std::string pointer; Json value; Change repair; };
    const auto part=[](std::size_t i,int n)->Change { return [=](AnimationEdit& e) { return e.setComponent("idle",0,i,n); }; };
    const std::vector<Defect> defects{
        {"/spritesheets/body","Actors/Hero/gone.sprites.json",[](auto& e){return e.setAlias("body",bodySheet);}},
        {"/spritesheets/face",5,[](auto& e){return e.setAlias("face",faceSheet);}},
        {"/clips/walk/fps",0,[](auto& e){return e.setFps("walk",24);}},
        {"/clips/walk/loop","yes",[](auto& e){return e.setLoop("walk",true);}},
        {"/clips/walk/frames/0/hold",0,[](auto& e){return e.setHold("walk",{0},2);}},
        {"/clips/walk/frames/1/hold","3",[](auto& e){return e.setHold("walk",{1},3);}},
        {"/clips/walk/frames/2/sprite","frown",[](auto& e){return e.replaceArtwork("walk",{2},{faceSheet,"smile",{},{},{}});}},
        {"/clips/walk/frames/3/sheet","legs",[](auto& e){return e.replaceArtwork("walk",{3},{bodySheet,"walk_1",{},{},{}});}},
        {"/clips/walk/events/0/frame",-4,[](auto& e){return done(e.setEventFrame("walk",{0},1));}},
        {"/clips/walk/events/1/frame",400,[](auto& e){return done(e.setEventFrame("walk",{1},1));}},
        {"/clips/walk/events/2/event","not ok",[](auto& e){return e.renameEvents("walk",{2},"dust");}},
        {"/clips/idle/frames/0/source/0",900,part(0,0)},
        {"/clips/idle/frames/0/source/1","y",part(1,0)},
        {"/clips/idle/frames/0/source/2",0,part(2,20)},
        {"/clips/idle/frames/0/source/3",nullptr,part(3,16)},
        {"/clips/idle/frames/0/pivot/0","left",[](auto& e){return e.setPivot("idle",{0},10.f,{});}},
        {"/clips/idle/frames/0/pivot/1",Json::object(),[](auto& e){return e.setPivot("idle",{0},{},16.f);}},
        {"/clips/idle/frames/1/image","Art/gone.png",[](auto& e){return e.setImage("idle",{1},"Art/prop.png");}}};
    Hero t;
    int tried=0;
    for (const auto& first : defects) for (const auto& second : defects) {
        if (first.pointer==second.pointer) continue;
        auto root=roomSource(typical);
        root["clips"]["walk"]["events"][0]["frame"]=1; // Within the clip, whatever happens to the holds.
        root[Json::json_pointer(first.pointer)]=first.value;
        root[Json::json_pointer(second.pointer)]=second.value;
        t.set(root.dump(1));
        const auto before=t.view().issues.size();
        CHECK(before>=1);
        const auto names=first.pointer+" then "+second.pointer+": ";
        for (const auto* defect : {&first,&second}) {
            if (const auto failure=t.apply(defect->repair); !failure.empty()) CHECK_EQ(names+failure,std::string{});
            // The other value stays as it was written.
            if (defect==&first) CHECK(t.json()[Json::json_pointer(second.pointer)]==second.value);
        }
        if (!t.view().issues.empty()) CHECK_EQ(names+t.view().issues.front().message,std::string{});
        CHECK(t.runtime().has_value());
        ++tried;
    }
    CHECK_EQ(tried,int(defects.size()*(defects.size()-1)));
}

SCHUIMM_TEST(Animations_StaleEditsAreRefused)
{
    Hero t;
    auto old=t.edit();
    REQUIRE(old.setHold("walk",{0},5));
    REQUIRE(t.apply([](auto& e){return e.setFps("walk",10);}).empty());
    CHECK(!old.commit(t.s()));
    CHECK(t.view().clip("walk")->exposures[0].hold==2);
    // Changed on disk while it is modified.
    t.put(animPath,initialSource(Kind::Animation,""));
    REQUIRE(t.s().refresh());
    REQUIRE(t.doc->conflict);
    CHECK(!t.apply([](auto& e){return e.setFps("walk",11);}).empty());
    // Text that is not JSON keeps its last words.
    REQUIRE(t.s().resolve(animPath,false));
    t.set("{ \"version\": 1, ");
    CHECK(!t.view().readable);
    CHECK(!t.apply([](auto& e){return e.addClip("x",1,true);}).empty());
    CHECK(t.doc->text=="{ \"version\": 1, ");
}

// The editor's checks and the runtime decoder accept the same resources, whatever single value is
// removed or replaced.
SCHUIMM_TEST(Animations_ChecksAgreeWithTheRuntime)
{
    Hero t;
    const auto good=t.json();
    std::vector<Json::json_pointer> places;
    const std::function<void(const Json&,const Json::json_pointer&)> walk=[&](const Json& value,const Json::json_pointer& at) {
        if (!at.empty()) places.push_back(at);
        if (value.is_object()) for (const auto& [name,part] : value.items()) walk(part,at/name);
        else if (value.is_array()) for (std::size_t i=0;i<value.size();++i) walk(value[i],at/i);
    };
    walk(good,Json::json_pointer());
    const std::vector<Json> wrong{nullptr,0,-1,1,7,8,9,1.5,1e9,true,"","walk_1","face","Art/prop.png","../x.png",Json::array(),Json::object(),
                                  Json{1,2},Json{0,0,30,20},Json{0,0,31,20},std::string(65,'a')};
    int tried=0,valid=0;
    auto compare=[&](const Json& root,const std::string& what) {
        t.doc->text=root.dump();
        const auto view=readAnimation(*t.session,animPath,*t.store);
        const bool accepted=view.issues.empty() && view.incomplete.empty(),runtime=t.runtime().has_value();
        ++tried;
        valid+=runtime;
        if (accepted!=runtime) CHECK_EQ(what,std::string("the same result"));
    };
    for (const auto& place : places) {
        for (const auto& value : wrong) {
            auto next=good;
            next[place]=value;
            compare(next,place.to_string()+" = "+value.dump());
        }
        auto next=good;
        if (next[place.parent_pointer()].is_object()) next[place.parent_pointer()].erase(place.back());
        else next[place.parent_pointer()].erase(std::size_t(std::stoi(place.back())));
        compare(next,place.to_string()+" removed");
        if (good[place].is_object()) { next=good; next[place]["extra"]=1; compare(next,place.to_string()+" extra"); }
    }
    CHECK(tried>1000 && valid>50 && valid<tried);
    t.doc->text=typical;
}

SCHUIMM_TEST(Animations_ArtworkChoices)
{
    Hero t;
    for (const char* name : {"Art/walk_10.png","Art/walk_2.png","Art/walk_01.png"}) t.image(name,{4,6});
    REQUIRE(t.s().refresh());
    auto names=[](const std::vector<ArtworkChoice>& choices) {
        Names_ out;
        for (const auto& c : choices) out.push_back(c.name);
        return out;
    };
    // Images in counting order, whole.
    const auto images=artworkChoices(t.s(),*t.store,"");
    CHECK(names(images)==(Names_{"Art/body.png","Art/extra.png","Art/face.png","Art/prop.png","Art/walk_01.png","Art/walk_2.png","Art/walk_10.png"}));
    REQUIRE(images[6].drawing);
    CHECK(images[6].drawing->source==(RectI{0,0,4,6}) && images[6].art.image=="Art/walk_10.png" && !images[6].art.source);
    // Cells in the order of the grid, then the other sprites.
    const auto body=artworkChoices(t.s(),*t.store,bodySheet);
    CHECK(names(body)==(Names_{"walk_1","walk_2","turn"}));
    CHECK(body[2].drawing && body[2].drawing->image.string()=="Art/extra.png" && body[2].art.sheet==bodySheet);
    CHECK(artworkChoices(t.s(),*t.store,"Art/none.sprites.json").empty());
    CHECK(wholeImage(t.s(),"Art/prop.png",{.5f,1}).pivot==(Vec2{15,20}));
    // Every sprite of a spritesheet at once, in this order.
    CHECK(t.apply([&](auto& e) {
        std::vector<Artwork2D> art;
        for (const auto& c : body) art.push_back(c.art);
        return done(e.insert("idle",1,art,2));
    }).empty());
    CHECK(sprites(*t.view().clip("idle"))==(Names_{"prop.png:1","walk_1:2","walk_2:2","turn:2","prop.png:1"}));
    // A sprite that cannot be read is listed but has no drawing.
    REQUIRE(t.s().open(faceSheet));
    REQUIRE(t.s().edit(faceSheet,R"({"version":1,"pages":{"p":"Art/gone.png"},"sprites":{"smile":{"page":"p","source":[0,0,8,8]}}})"));
    const auto face=artworkChoices(t.s(),*t.store,faceSheet);
    REQUIRE(face.size()==1);
    CHECK(!face[0].drawing);
}

SCHUIMM_TEST(Animations_ResizedRectangle)
{
    const Extent2D image{32,16};
    const RectI r{4,4,10,8};
    CHECK(resized(r,1,1,3,2,image)==(RectI{4,4,13,10}));
    CHECK(resized(r,-1,0,3,9,image)==(RectI{7,4,7,8}));
    CHECK(resized(r,1,1,1000000,1000000,image)==(RectI{4,4,28,12}));
    CHECK(resized(r,-1,-1,-1000000,-1000000,image)==(RectI{0,0,14,12}));
    CHECK(resized(r,-1,-1,1000000,1000000,image)==(RectI{13,11,1,1}));
    CHECK(resized(r,1,1,-1000000,-1000000,image)==(RectI{4,4,1,1}));
}

SCHUIMM_TEST(Animations_TimelineScale)
{
    TimelineScale scale;
    scale.pixels=10;
    CHECK(scale.x(3)==30 && scale.frame(45)==4.5);
    scale.reveal(30,32,100,200); // Twenty frames fit.
    CHECK(scale.left==12);
    scale.reveal(5,40,100,200); // Both ends do not fit: the start wins.
    CHECK(scale.left==5);
    scale.left=99;
    scale.clamp(100,200);
    CHECK(scale.left==80);
    scale.clamp(4,200); // A short clip starts at the left.
    CHECK(scale.left==0);
    scale.reveal(1e12,1e12+1,1000000000001ull,200);
    CHECK(scale.x(1e12+1)==200);
    // Zooming keeps the frame under the mouse in place, within the limits.
    scale={100,10};
    scale.zoom(2,50,1000,200,64);
    CHECK(scale.pixels==20 && scale.frame(50)==105);
    scale.zoom(1e9,50,1000,200,64);
    CHECK(scale.pixels==64 && scale.frame(50)==105);
    scale.zoom(1e-9,50,1000,200,64);
    CHECK(scale.pixels==.2 && scale.left==0); // The whole clip.
    scale.zoom(1e-9,50,4,200,64);
    CHECK(scale.pixels==2); // A short clip can be smaller than the view.
    scale.zoom(0,50,4,200,64);
    CHECK(scale.pixels==2);
    scale.fit(animation::maxClipLength,200,64);
    CHECK(scale.left==0 && scale.x(double(animation::maxClipLength))==200);
    scale.fit(2,200,64);
    CHECK(scale.pixels==64);
    scale.fit(0,200,64);
    CHECK(scale.pixels==64);
}

SCHUIMM_TEST(Animations_TimelineRuler)
{
    auto steps=[](double pixels) { const auto s=rulerSteps(pixels,50,6); return std::pair{s.label,s.tick}; };
    using Steps=std::pair<std::uint64_t,std::uint64_t>;
    CHECK(steps(60)==(Steps{1,1}));
    CHECK(steps(30)==(Steps{2,1}));
    CHECK(steps(10)==(Steps{5,1}));
    CHECK(steps(5)==(Steps{10,2}));
    CHECK(steps(3)==(Steps{20,2}));
    CHECK(steps(1)==(Steps{50,10})); // Not 20, which does not divide 50.
    // Any scale of the longest clip: readable, and few enough to draw.
    for (double pixels=1e-4;pixels<300;pixels*=1.1) {
        const auto s=rulerSteps(pixels,50,6);
        CHECK(double(s.label)*pixels>=50 && s.label%s.tick==0 && (s.tick==s.label || double(s.tick)*pixels>=6));
    }
    CHECK(rulerSteps(0,50,6).label>0); // Ends.
}

SCHUIMM_TEST(Animations_TimelineMoves)
{
    using enum TimelineMove;
    const std::vector<std::uint64_t> starts{0,2,5,6}; // Holds of 2, 3, 1 and 2.
    auto go=[&](TimelineMove move,std::uint64_t frame) { return moved(move,frame,8,starts); };
    CHECK(go(Start,7)==0 && go(End,0)==7);
    CHECK(go(NextFrame,6)==7 && go(NextFrame,7)==7 && go(PreviousFrame,1)==0 && go(PreviousFrame,0)==0);
    CHECK(go(NextBoundary,0)==2 && go(NextBoundary,3)==5 && go(NextBoundary,5)==6 && go(NextBoundary,7)==7);
    CHECK(go(PreviousBoundary,7)==6 && go(PreviousBoundary,6)==5 && go(PreviousBoundary,3)==2 && go(PreviousBoundary,0)==0);
    CHECK(go(NextFrame,100)==7); // The clip became shorter.
    for (auto move : {Start,PreviousBoundary,PreviousFrame,NextFrame,NextBoundary,End}) CHECK(moved(move,3,0,{})==0);
    // Keyframes need not start at 0, and may lie on the end of the clip.
    const std::vector<std::uint64_t> keys{3,8};
    CHECK(moved(PreviousBoundary,2,8,keys)==2 && moved(NextBoundary,2,8,keys)==3 && moved(NextBoundary,3,8,keys)==3);
    const auto last=animation::maxClipLength-1;
    CHECK(moved(NextFrame,last,animation::maxClipLength,{})==last);
    CHECK(secondsText(3,12)=="0.250 s" && secondsText(animation::maxClipLength,1)=="1048576.000 s" && secondsText(3,0)=="0.000 s");
}

// The preview of an authored clip is the game's playback of the decoded resource.
SCHUIMM_TEST(Animations_PreviewAgreesWithTheRuntime)
{
    using animation::playbackSpeedOne;
    for (const int fps : {1,12,13,24,60,240}) for (const bool loop : {true,false}) {
        Hero hero;
        AnimationEdit edit(*hero.session,hero.doc,hero.store);
        REQUIRE(edit.setFps("walk",fps) && edit.setLoop("walk",loop));
        // Two events on frame 0, one on the last frame and one on a boundary. Once also on the end.
        REQUIRE(edit.addEvent("walk",2,"step") && (loop || edit.addEvent("walk",8,"done")));
        // Exposures come from two texture pages.
        REQUIRE(edit.commit(*hero.session));
        const auto view=readAnimation(*hero.session,animPath,*hero.store);
        const auto* clip=view.clip("walk");
        REQUIRE(clip && clip->fps==fps && clip->length==8);
        auto decoded=decodeAnimation(*hero.session,animPath,hero.doc->text);
        REQUIRE(decoded);
        animation::AnimationPlayer game;
        game.play(*animation::AnimationClipRef::find(std::make_shared<animation::AnimationResource>(std::move(*decoded)),"walk"));
        PreviewPlayback preview;
        preview.reset({clip->length,*clip->fps,*clip->loop,playedEvents(*clip)});
        std::vector<animation::ClipEvent> happened;
        preview.play();
        const double steps[]{1./60,1./144,.0123,0,.25,.0007,1./13,.031};
        const std::uint32_t speeds[]{playbackSpeedOne,playbackSpeedOne/3,playbackSpeedOne*4,1049};
        std::set<int> seen;
        std::size_t events=0;
        for (int i=0;i<4000;++i) {
            if (i%97==0) { game.setSpeed(speeds[i/97%4]); preview.setSpeed(speeds[i/97%4]); }
            if (i%211==200) { game.pause(); preview.pause(); }
            if (i%211==210) { game.resume(); preview.play(); }
            if (i==1500) { game.restart(); preview.restart(); }
            const auto flicks=animation::animationFlicks(steps[i%8]);
            const auto stretch=game.advance(flicks);
            happened.clear();
            const auto all=animation::forEachCrossedEvent(game.clip(),stretch,animation::maxEventsPerAdvance,[&](const auto& e) { happened.push_back(e); });
            const auto passed=preview.advance(flicks);
            REQUIRE(passed.visited==all.visited && passed.dropped==all.dropped);
            // The newest ones, in the same order.
            const auto kept=std::min(happened.size(),PreviewPlayback::maxPassed);
            REQUIRE(preview.passed().size()>=kept && preview.passed().size()<=PreviewPlayback::maxPassed);
            for (std::size_t n=0;n<kept;++n) REQUIRE(preview.passed()[preview.passed().size()-1-n].event==happened[happened.size()-1-n]);
            events+=happened.size();
            REQUIRE(preview.position()==game.position() && preview.playing()==(game.status()==animation::PlaybackStatus::Playing));
            const auto* shown=clip->at(preview.frame());
            REQUIRE(std::size_t(shown->index)==game.frameIndex() && shown->drawing && *shown->drawing==game.currentSprite());
            seen.insert(shown->index);
            if (game.status()==animation::PlaybackStatus::Finished) { game.restart(); preview.play(); }
        }
        CHECK(seen.size()==4 && events>10);
    }
}

namespace {
// "step@0 dust@0", in the order of the game.
std::string timeline(const ClipView& clip)
{
    std::string out;
    for (const auto& e : playedEvents(clip)) out+=(out.empty() ? "" : " ")+e.name+"@"+std::to_string(e.frame);
    return out;
}
std::string eventClip(int length,bool loop,const Json& events)
{
    Json root{{"version",1},{"clips",{{"c",{{"fps",10},{"loop",loop},{"frames",Json::array()},{"events",events}}}}}};
    for (int i=0;i<length;++i) root["clips"]["c"]["frames"].push_back({{"image","Art/prop.png"},{"pivot",{i,0}}});
    return root.dump(2);
}
Json eventAt(int frame,const char* name) { return {{"frame",frame},{"event",name}}; }
} // namespace

SCHUIMM_TEST(Animations_EventOperations)
{
    Hero t(eventClip(6,false,Json::array({eventAt(3,"step"),eventAt(0,"step"),eventAt(0,"dust")})));
    const auto original=t.doc->text;
    auto now=[&]{return timeline(*t.view().clip("c"));};
    Indices where;
    auto keep=[&](Result<Indices> result)->Status { if (!result) return done(result); where=*result; return {}; };
    CHECK_EQ(now(),std::string("step@0 dust@0 step@3"));
    CHECK(eventNames(t.view())==(Names_{"step","dust"}));
    // A new event comes behind those on its frame. Names may repeat.
    CHECK_EQ(t.apply([&](auto& e){return keep(e.addEvent("c",0,"step"));}),std::string{});
    CHECK(now()=="step@0 dust@0 step@0 step@3" && where==Indices{3});
    CHECK_EQ(t.apply([&](auto& e){return keep(e.orderEvent("c",3,-1));}),std::string{});
    CHECK(now()=="step@0 step@0 dust@0 step@3" && where==Indices{2});
    CHECK(!t.apply([&](auto& e){return keep(e.orderEvent("c",1,-1));}).empty());
    CHECK(!t.apply([&](auto& e){return keep(e.orderEvent("c",0,1));}).empty());
    // Moved ones also come behind, in their own order, whatever their place in the file is.
    CHECK_EQ(t.apply([&](auto& e){return keep(e.moveEvents("c",{1,3},3));}),std::string{});
    CHECK_EQ(now(),std::string("step@0 step@3 step@3 dust@3"));
    for (int i : where) CHECK(t.view().clip("c")->events[std::size_t(i)].frame==3u);
    CHECK(where.size()==2);
    while (t.doc->text!=original) REQUIRE(t.s().undo());
    CHECK_EQ(t.apply([&](auto& e){return keep(e.setEventFrame("c",{1},3));}),std::string{});
    CHECK(now()=="dust@0 step@3 step@3" && where==Indices{1});
    REQUIRE(t.s().undo());
    CHECK(!t.apply([&](auto& e){return keep(e.moveEvents("c",{0,1},-1));}).empty());
    CHECK(!t.apply([&](auto& e){return keep(e.moveEvents("c",{0},4));}).empty());
    // Copies keep their distances. The end of this clip may have events.
    CHECK_EQ(t.apply([&](auto& e){return keep(e.duplicateEvents("c",{0,2},3));}),std::string{});
    CHECK(now()=="step@0 dust@0 step@3 dust@3 step@6" && where==(Indices{3,4}));
    CHECK(!t.apply([&](auto& e){return keep(e.duplicateEvents("c",{0,2},4));}).empty());
    CHECK_EQ(t.apply([](auto& e){return e.renameEvents("c",{0,1},"foot");}),std::string{});
    CHECK_EQ(now(),std::string("foot@0 dust@0 foot@3 dust@3 step@6"));
    CHECK_EQ(t.apply([](auto& e){return e.removeEvents("c",{0,1,2,3,4});}),std::string{});
    CHECK(!t.json()["clips"]["c"].contains("events"));
    // Limits. Nothing needs a script.
    CHECK_EQ(t.apply([](auto& e){return done(e.addEvent("c",6,std::string(64,'x')));}),std::string{});
    for (const std::string& name : {std::string(65,'x'),std::string("two words"),std::string(),std::string("1st")})
        CHECK(!t.apply([&](auto& e){return done(e.addEvent("c",0,name));}).empty());
    CHECK(!t.apply([](auto& e){return done(e.addEvent("c",7,"x"));}).empty());
    CHECK_EQ(t.apply([](auto& e){ for (int i=0;i<1023;++i) if (auto added=e.addEvent("c",std::uint64_t(i%7),"x"); !added) return done(added); return Status{}; }),std::string{});
    REQUIRE(t.runtime() && t.runtime()->clips[0].events.size()==1024);
    CHECK(!t.apply([](auto& e){return done(e.addEvent("c",0,"x"));}).empty());
    Hero loop(eventClip(6,true,Json::array()));
    CHECK(loop.apply([](auto& e){return done(e.addEvent("c",6,"x"));}).contains("frame 0"));
    CHECK_EQ(loop.apply([](auto& e){return done(e.addEvent("c",5,"x"));}),std::string{});
}

SCHUIMM_TEST(Animations_EventsStayOrFollow)
{
    // Holds of 2, 3, 1 and 2, and an event on the end.
    auto file=roomSource(eventClip(4,false,Json::array({eventAt(8,"end"),eventAt(5,"c"),eventAt(4,"late"),eventAt(2,"b"),eventAt(0,"a")})));
    for (const auto& [i,hold] : {std::pair{0,2},std::pair{1,3},std::pair{3,2}}) file["clips"]["c"]["frames"][std::size_t(i)]["hold"]=hold;
    Hero t(file.dump(2));
    const auto original=t.doc->text;
    using Change=std::function<Status(AnimationEdit&)>;
    auto run=[&](bool follow,const Change& change,std::optional<EventFix> fix={}) {
        auto edit=t.edit();
        edit.eventsFollow=follow;
        if (auto made=change(edit); !made) return made.error().message;
        if (!edit.displaced().empty() && fix) REQUIRE(edit.settleEvents(*fix));
        if (auto published=edit.commit(t.s()); !published) return std::string("refused: ")+published.error().message;
        const auto out=timeline(*t.view().clip("c"));
        // One undo step, with its events.
        REQUIRE(t.view().issues.empty() && t.s().undo());
        CHECK(t.doc->text==original);
        return out;
    };
    const Artwork2D prop{{},{},"Art/prop.png",{},{}};
    const Change insert=[&](auto& e){return done(e.insert("c",1,{prop},3));},longer=[](auto& e){return e.setHold("c",{0},4);},
        shorter=[](auto& e){return e.setHold("c",{1},1);},gone=[](auto& e){return e.remove("c",{1});},last=[](auto& e){return e.remove("c",{3});},
        swap=[](auto& e){return done(e.move("c",{1},4));},split=[](auto& e){return done(e.split("c",3));},copy=[](auto& e){return done(e.duplicate("c",{1}));},
        loop=[](auto& e){return e.setLoop("c",true);};
    const std::string same="a@0 b@2 late@4 c@5 end@8";
    for (const auto& change : {insert,longer,swap,split,copy}) CHECK_EQ(run(false,change),same);
    CHECK_EQ(run(true,insert),std::string("a@0 b@5 late@7 c@8 end@11"));
    CHECK_EQ(run(true,longer),std::string("a@0 b@4 late@6 c@7 end@10"));
    CHECK_EQ(run(true,swap),std::string("a@0 c@2 b@5 late@7 end@8"));
    CHECK_EQ(run(true,split),same);
    CHECK_EQ(run(true,copy),std::string("a@0 b@2 late@4 c@8 end@11"));
    // Without its frame an event needs a decision.
    for (const bool follow : {false,true}) for (const auto& change : {shorter,gone}) CHECK(run(follow,change).starts_with("refused"));
    CHECK(t.doc->text==original);
    CHECK_EQ(run(false,shorter,EventFix::Move),std::string("a@0 b@2 late@4 c@5 end@6"));
    CHECK_EQ(run(false,gone,EventFix::Move),std::string("a@0 b@2 late@4 c@5 end@5"));
    CHECK_EQ(run(false,gone,EventFix::Remove),std::string("a@0 b@2 late@4 c@5"));
    CHECK_EQ(run(true,shorter,EventFix::Move),std::string("a@0 b@2 late@2 c@3 end@6"));
    CHECK_EQ(run(true,shorter,EventFix::Remove),std::string("a@0 b@2 c@3 end@6"));
    // Before the events of the exposure that comes in its place.
    CHECK_EQ(run(true,gone,EventFix::Move),std::string("a@0 b@2 late@2 c@2 end@5"));
    CHECK_EQ(run(true,gone,EventFix::Remove),std::string("a@0 c@2 end@5"));
    CHECK_EQ(run(true,last),std::string("a@0 b@2 late@4 c@5 end@6"));
    CHECK(run(false,loop).contains("frame 0"));
    CHECK_EQ(run(false,loop,EventFix::Move),std::string("a@0 b@2 late@4 c@5 end@7"));
    CHECK_EQ(run(false,loop,EventFix::Remove),std::string("a@0 b@2 late@4 c@5"));
}

// Every old timeline frame is known by its exposure (its pivot) and place in it. An event that follows
// must be on the same one after any edit, and otherwise be reported.
SCHUIMM_TEST(Animations_EventsFollowTheirFrames)
{
    std::mt19937 random(7);
    auto below=[&](std::size_t n) { return int(random()%n); };
    const auto frames=[](const ClipView& clip) {
        std::vector<std::pair<int,int>> out;
        std::map<int,int> next; // A split exposure goes on counting.
        for (const auto& e : clip.exposures) for (std::uint32_t i=0;i<e.hold;++i) out.emplace_back(int(e.pivot.x),next[int(e.pivot.x)]++);
        return out;
    };
    int lost=0,moved=0;
    for (int round=0;round<150;++round) {
        auto file=roomSource(eventClip(5,round%2,Json::array()));
        int length=0;
        for (auto& frame : file["clips"]["c"]["frames"]) { const int hold=1+below(4); frame["hold"]=hold; length+=hold; }
        for (int i=0;i<8;++i) file["clips"]["c"]["events"].push_back(eventAt(below(std::size_t(length)+(round%2 ? 0 : 1)),("e"+std::to_string(i)).c_str()));
        Hero t(file.dump());
        const auto original=t.doc->text;
        for (const bool follow : {true,false}) {
            const auto before=*t.view().clip("c");
            const auto was=frames(before);
            auto edit=t.edit();
            edit.eventsFollow=follow;
            Indices chosen{below(5),below(5)};
            const int kind=below(5);
            const auto at=std::uint32_t(below(was.size()));
            if (kind==0) REQUIRE(edit.remove("c",chosen));
            else if (kind==1) REQUIRE(edit.move("c",chosen,below(6)));
            else if (kind==2) REQUIRE(edit.setHold("c",chosen,1+below(4)));
            else if (kind==3) { Artwork2D art{{},{},"Art/prop.png",{},{99,0}}; REQUIRE(edit.insert("c",below(6),{art},2)); }
            else if (!edit.split("c",at)) continue;
            std::map<std::string,std::uint32_t> without;
            for (const auto& e : edit.displaced()) without[e.name]=e.to;
            lost+=int(without.size());
            REQUIRE(without.empty() || !edit.commit(t.s()));
            REQUIRE(edit.settleEvents(EventFix::Move) && edit.commit(t.s()));
            const auto view=t.view();
            const auto& after=*view.clip("c");
            const auto is=frames(after);
            REQUIRE(view.issues.empty() && after.events.size()==before.events.size());
            for (const auto& old : before.events) {
                const auto now=std::ranges::find(after.events,old.name,&ClipMark::name);
                REQUIRE(now!=after.events.end());
                if (without.contains(old.name)) { CHECK(now->frame==without.at(old.name)); continue; }
                if (!follow) { CHECK(now->frame==old.frame); continue; }
                moved+=now->frame!=old.frame;
                if (*old.frame==before.length) CHECK(*now->frame==after.length);
                else CHECK(*now->frame<after.length && is[*now->frame]==was[*old.frame]);
            }
            // Lost only when their frame is.
            if (follow) for (const auto& old : before.events) if (without.contains(old.name) && *old.frame<before.length) CHECK(!std::ranges::contains(is,was[*old.frame]));
            if (t.doc->text!=original) REQUIRE(t.s().undo());
            REQUIRE(t.doc->text==original);
        }
    }
    CHECK(lost>50 && moved>50);
}

SCHUIMM_TEST(Animations_PreviewEvents)
{
    constexpr auto second=animation::flicksPerSecond;
    const std::vector<animation::ClipEvent> events{{0,"a"},{0,"b"},{2,"c"},{3,"d"},{4,"end"}};
    PreviewPlayback p;
    auto names=[&] { std::string out; for (const auto& e : p.passed()) out+=e.event.name+std::to_string(e.event.frame)+" "; return out; };
    auto run=[&](std::uint64_t flicks) { const auto n=p.passed().size(); p.advance(flicks); std::string out; for (std::size_t i=n;i<p.passed().size();++i) out+=p.passed()[i].event.name; return out; };
    p.reset({4,1,false,events});
    // Nothing but playing passes events.
    p.seek(3); p.seek(0); p.startHere(); p.endHere(); p.setRange({}); p.seek(2); p.advance(second); p.stop();
    CHECK(p.passed().empty());
    p.play();
    CHECK(p.passed().empty());
    CHECK_EQ(run(0),std::string()); // No time, no events, as in the game.
    CHECK_EQ(run(1),std::string("ab"));
    CHECK_EQ(run(2*second-2),std::string());
    CHECK_EQ(run(1),std::string("c")); // Exactly on the boundary, and only once.
    CHECK_EQ(run(second/2),std::string());
    p.pause();
    CHECK_EQ(run(5*second),std::string());
    p.play();
    CHECK_EQ(run(5*second),std::string("dend"));
    CHECK(!p.playing() && names()=="a0 b0 c2 d3 end4 ");
    // From the middle: the frame under the playhead was reached already.
    p.seek(2);
    CHECK(p.passed().empty());
    p.play();
    CHECK_EQ(run(second),std::string("d"));
    // Repeating a clip that plays once: its end, then its start, however large the step is.
    for (const int parts : {1,2,3,8}) {
        p.setLoop(true);
        p.restart();
        for (int i=0;i<8*parts;++i) p.advance(second/std::uint64_t(parts));
        CHECK_EQ(names(),std::string("c2 d3 end4 a0 b0 c2 d3 end4 a0 b0 ").substr(6));
    }
    p.restart();
    const auto all=p.advance(8*second);
    CHECK(all.visited==12 && !all.dropped);
    // A part: what lies outside it never happens, and its end is excluded.
    p.setRange(PreviewPlayback::Range{2,3});
    p.restart();
    for (int i=0;i<12;++i) p.advance(second/3);
    CHECK_EQ(names(),std::string("c2 c2 c2 c2 c2 "));
    p.setRange(PreviewPlayback::Range{3,4}); // Up to the end of the clip, which belongs to it.
    p.restart();
    for (int i=0;i<2;++i) p.advance(second);
    CHECK_EQ(names(),std::string("d3 end4 d3 end4 d3 "));
    // A loop has no end of its own. Shown once, it stops there.
    p.reset({4,1,true,{events.begin(),events.end()-1}});
    p.setLoop(false);
    p.play();
    CHECK(p.advance(9*second).visited==4 && !p.playing());
    // Bounded, whatever happens in one step.
    std::vector<animation::ClipEvent> many(1024,{0,"x"});
    p.reset({1,240,true,many});
    p.setSpeed(animation::maxPlaybackSpeedUnits);
    p.play();
    const auto burst=p.advance(second);
    CHECK(burst.visited==animation::maxEventsPerAdvance && burst.dropped>100000 && p.passed().size()==PreviewPlayback::maxPassed);
    // Edits keep the place. Changed events start a new list.
    p.reset({4,1,false,events});
    p.setSpeed(animation::playbackSpeedOne);
    p.play();
    p.advance(second+second/2);
    p.update({4,1,false,{{1,"early"},{2,"c"}}});
    CHECK(p.playing() && p.passed().empty() && p.frame()==1);
    CHECK_EQ(run(second),std::string("c"));
}

// Reaching the last frame is not the end of the preview. Putting the playhead there is a wish to see
// the clip again.
SCHUIMM_TEST(Animations_PreviewResumesOnTheLastFrame)
{
    using animation::timelineUnitsPerFrame;
    constexpr auto second=animation::flicksPerSecond;
    PreviewPlayback p;
    const auto passed=[&] { std::string out; for (const auto& e : p.passed()) out+=e.event.name; return out; };
    p.reset({4,1,false,{{0,"a"},{3,"d"},{4,"end"}}});
    for (const std::uint64_t into : {std::uint64_t{0},std::uint64_t{1},second/2}) { // Exactly on the frame, and within it.
        p.restart();
        p.advance(3*second+into);
        p.pause();
        CHECK(p.frame()==3 && !p.playing());
        p.play();
        CHECK(p.frame()==3 && p.playing());
        p.advance(second-into-1);
        CHECK(p.playing());
        p.advance(1);
        CHECK(!p.playing() && p.position()==4*timelineUnitsPerFrame);
        CHECK_EQ(passed(),std::string("adend")); // Each once.
        p.play(); // Finished.
        CHECK(p.frame()==0 && p.playing());
    }
    for (const std::uint64_t at : {3,0}) { // Put there, also after a pause there.
        p.restart();
        p.advance(3*second);
        p.pause();
        p.seek(at);
        p.play();
        CHECK(p.frame()==0 && p.playing());
    }
    // One frame: its start is also its last frame.
    p.reset({1,1,false,{{0,"a"}}});
    p.play();
    p.advance(1);
    p.pause();
    p.play();
    CHECK_EQ(passed(),std::string("a"));
    p.advance(second-1);
    CHECK(!p.playing() && passed()=="a");
    // The last frame of a part, also of one frame.
    p.reset({10,1,false});
    for (const std::uint64_t start : {3,5}) {
        p.setRange(PreviewPlayback::Range{start,6});
        p.restart();
        p.advance((5-start)*second+second/4);
        p.pause();
        const auto at=p.position();
        p.play();
        CHECK(p.playing() && p.position()==at);
        p.pause();
        p.advance(second);
        p.seek(5);
        p.play();
        CHECK(p.frame()==start && p.playing());
    }
    // A part that ends where the preview was paused. The playhead was not put there.
    p.reset({10,1,false});
    p.play();
    p.advance(4*second);
    p.pause();
    p.endHere();
    p.play();
    CHECK(p.frame()==4 && p.playing());
    // A clip that became shorter shows its last frame. There is nothing left to go on with.
    p.pause();
    p.update({3,1,false});
    CHECK(p.frame()==2);
    p.play();
    CHECK(p.frame()==0 && p.playing());
}

SCHUIMM_TEST(Animations_PreviewRange)
{
    using animation::timelineUnitsPerFrame;
    constexpr auto second=animation::flicksPerSecond;
    PreviewPlayback p;
    CHECK(!p.playable() && p.frame()==0 && p.range()==(PreviewPlayback::Range{0,0}));
    p.play();
    p.restart();
    p.seek(5);
    p.startHere();
    p.advance(second);
    CHECK(!p.playing() && p.frame()==0 && !p.limited());
    p.reset({10,1,false});
    // The start is included, the end is not.
    p.setRange(PreviewPlayback::Range{3,6});
    p.play(); // The playhead is outside.
    CHECK(p.frame()==3 && p.playing());
    p.advance(3*second-1);
    CHECK(p.frame()==5 && p.playing());
    p.advance(1);
    CHECK(p.frame()==5 && !p.playing() && p.position()==6*timelineUnitsPerFrame);
    p.play();
    CHECK(p.frame()==3 && p.playing());
    // Repeating is the preview's own. The wrap goes directly to the start and keeps the fraction.
    p.setLoop(true);
    p.advance(3*second+second/2);
    CHECK(p.position()==3*timelineUnitsPerFrame+timelineUnitsPerFrame/2 && !p.timing().loop);
    p.advance(3000*second);
    CHECK(p.position()==3*timelineUnitsPerFrame+timelineUnitsPerFrame/2 && p.playing());
    // A new range keeps the place when it can.
    p.setRange(PreviewPlayback::Range{2,9});
    CHECK(p.playing() && p.position()==3*timelineUnitsPerFrame+timelineUnitsPerFrame/2);
    p.setRange(PreviewPlayback::Range{7,9});
    CHECK(p.playing() && p.frame()==7);
    // Scrubbing pauses, and may leave the range.
    p.seek(1);
    p.advance(second);
    CHECK(!p.playing() && p.frame()==1);
    p.seek(8);
    p.play();
    CHECK(p.playing() && p.frame()==8); // It repeats, so the last frame plays.
    p.stop();
    CHECK(!p.playing() && p.frame()==7);
    p.setLoop(false);
    p.seek(8);
    p.play();
    CHECK(p.playing() && p.frame()==7);
    p.seek(100);
    CHECK(p.frame()==9);
    // From the playhead. The other side moves out of the way.
    p.seek(4); p.endHere();
    CHECK(p.range()==(PreviewPlayback::Range{0,5}));
    p.seek(6); p.startHere();
    CHECK(p.range()==(PreviewPlayback::Range{6,10}));
    p.seek(0); p.startHere();
    CHECK(!p.limited());
    p.setRange(PreviewPlayback::Range{4,4});
    CHECK(!p.limited());
}

SCHUIMM_TEST(Animations_PreviewFollowsEdits)
{
    using animation::timelineUnitsPerFrame;
    constexpr auto second=animation::flicksPerSecond;
    PreviewPlayback p;
    p.reset({10,2,true});
    p.setSpeed(animation::playbackSpeedOne/2);
    p.play();
    p.advance(4*second+second/2);
    const auto at=4*timelineUnitsPerFrame+timelineUnitsPerFrame/2;
    CHECK(p.position()==at);
    for (const auto& next : {PreviewPlayback::Timing{12,2,true},PreviewPlayback::Timing{12,5,true},PreviewPlayback::Timing{5,5,false}}) {
        p.update(next);
        CHECK(p.playing() && p.position()==at && p.loop()==next.loop);
    }
    p.update({3,5,false});
    CHECK(!p.playing() && p.frame()==2);
    p.update({0,5,false});
    CHECK(!p.playable() && p.frame()==0);
    p.update({6,0,false}); // The FPS has to be repaired first. The playhead still moves.
    p.seek(4);
    p.play();
    CHECK(!p.playing() && p.frame()==4);
    p.update({6,12,false});
    p.setRange(PreviewPlayback::Range{2,6});
    p.play();
    CHECK(p.playing() && p.frame()==4);
    p.update({4,12,false});
    CHECK(p.range()==(PreviewPlayback::Range{2,4}) && !p.playing() && p.frame()==3);
    // Too long for the game.
    p.update({std::uint64_t{animation::maxClipLength}+1,12,false});
    CHECK(!p.playable());
    p.update({animation::maxClipLength,240,false});
    p.setRange({});
    p.seek(animation::maxClipLength-2);
    p.play();
    p.setSpeed(animation::maxPlaybackSpeedUnits);
    p.advance(second);
    CHECK(!p.playing() && p.frame()==animation::maxClipLength-1);
    // Another clip starts anew, at the chosen speed.
    p.setLoop(true);
    p.reset({5,12,false});
    CHECK(p.frame()==0 && !p.loop() && !p.limited() && p.speed()==animation::maxPlaybackSpeedUnits);
}

SCHUIMM_TEST(Animations_OnionSkins)
{
    ClipView clip;
    std::uint64_t start=0;
    for (const int hold : {10,1,10,3}) {
        auto& e=clip.exposures.emplace_back();
        e.index=int(clip.exposures.size())-1;
        e.hold=std::uint32_t(hold);
        e.start=start;
        start+=std::uint64_t(hold);
    }
    clip.length=start;
    auto drawn=[&](std::uint64_t frame,OnionSettings settings) {
        std::vector<int> out;
        for (const auto& skin : onionSkins(clip,frame,settings)) {
            CHECK(skin.following==(skin.exposure>clip.at(frame)->index) && skin.opacity>0 && skin.opacity<=settings.opacity);
            out.push_back(skin.exposure);
        }
        return out;
    };
    // The same neighbours during the whole hold.
    for (const std::uint64_t frame : {11,15,20}) CHECK(drawn(frame,{true,1,1,.4f})==(std::vector<int>{1,3}));
    CHECK(drawn(15,{true,2,0,.4f})==(std::vector<int>{0,1}));
    CHECK(drawn(0,{true,100,100,1})==(std::vector<int>{3,2,1})); // Never around the ends.
    CHECK(drawn(23,{true,1,1,1})==(std::vector<int>{2}));
    CHECK(drawn(15,{false,1,1,1}).empty() && drawn(15,{true,-1,0,1}).empty());
    const auto skins=onionSkins(clip,15,{true,2,1,.5f});
    REQUIRE(skins.size()==3);
    CHECK(skins[0].opacity==.25f && skins[1].opacity==.5f && skins[2].opacity==.5f);
    CHECK(onionSkins({},0,{true,1,1,1}).empty());
}

SCHUIMM_TEST(Animations_Thumbnails)
{
    auto image=*Image::create({8,4});
    for (int y=0;y<4;++y) for (int x=0;x<8;++x) {
        const auto p=image.pixel(x,y);
        p[0]=x<4 ? 200 : 100;
        p[3]=x%2 ? 255 : 0; // Every other column is transparent, with a colour that must not show.
        if (!(x%2)) p[1]=255;
    }
    const auto small=thumbnail(image,{0,0,8,4},2);
    REQUIRE(small.size()==(Extent2D{2,1}));
    CHECK(small.pixel(0,0)[0]==200 && small.pixel(1,0)[0]==100);
    CHECK(small.pixel(0,0)[1]==0 && small.pixel(0,0)[3]==128);
    // Small artwork is enlarged with hard pixels.
    const auto large=thumbnail(image,{3,0,2,1},8);
    REQUIRE(large.size()==(Extent2D{8,4}));
    CHECK(large.pixel(3,3)[0]==200 && large.pixel(3,3)[3]==255 && large.pixel(4,0)[3]==0);
    CHECK(thumbnail(image,{0,0,1,4},2).size()==(Extent2D{1,2}));
    CHECK(thumbnail(image,{7,0,2,1},8).isEmpty() && thumbnail(image,{-1,0,2,1},8).isEmpty() && thumbnail(image,{0,0,0,1},8).isEmpty());
}

#ifdef TEST_COMPILER
// The ordinary workflow in one piece, from an empty resource to a built game. What the game plays
// is what the editor shows: the same drawings, pivots, timing and events.
SCHUIMM_TEST(Animations_BuildPlaysWhatTheEditorShows)
{
    Hero t(initialSource(Kind::Animation,""));
    const Artwork2D first{bodySheet,"walk_1",{},{},{}},second{bodySheet,"walk_2",{},{},{}},turn{bodySheet,"turn",{},{},{}},smile{faceSheet,"smile",{},{},{}};
    CHECK_EQ(t.apply([](auto& e){return e.addClip("walk",13,true);}),std::string{});
    CHECK_EQ(t.apply([](auto& e){return e.addClip("idle",24,false);}),std::string{});
    CHECK(!t.view().incomplete.empty());
    // Two spritesheets, one with two texture pages, and an image with a crop and a pivot.
    CHECK_EQ(t.apply([&](auto& e){return done(e.insert("walk",0,{first,second,turn,smile},3));}),std::string{});
    CHECK_EQ(t.apply([&](auto& e){return done(e.insert("walk",1,{wholeImage(t.s(),"Art/prop.png",{.5f,1})}));}),std::string{});
    CHECK_EQ(t.apply([](auto& e){return e.setSource("walk",1,RectI{2,3,20,11});}),std::string{});
    CHECK_EQ(t.apply([](auto& e){return e.setPivot("walk",{1},-4.5f,11.f);}),std::string{});
    CHECK_EQ(t.apply([&](auto& e){return done(e.insert("idle",0,{smile},5));}),std::string{});
    CHECK_EQ(t.apply([](auto& e){return done(e.addEvent("walk",1,"step"));}),std::string{});
    CHECK_EQ(t.apply([](auto& e){return done(e.addEvent("walk",1,"dust"));}),std::string{});
    CHECK_EQ(t.apply([](auto& e){return done(e.addEvent("walk",0,"start"));}),std::string{});
    CHECK_EQ(t.apply([](auto& e){return done(e.addEvent("idle",5,"rested"));}),std::string{}); // On its end.
    CHECK_EQ(t.apply([](auto& e){e.eventsFollow=true; return done(e.move("walk",{0},5));}),std::string{});
    CHECK_EQ(t.apply([](auto& e){return done(e.split("walk",2));}),std::string{});
    CHECK_EQ(t.apply([](auto& e){return e.setHold("walk",{4},2);}),std::string{});

    // A room shows both clips, and a clip gets another name afterwards.
    std::string room;
    for (const auto& [file,entry] : t.s().index()) if (entry.kind==Kind::Room) room=file;
    REQUIRE(t.s().open(room));
    auto scene=roomSource(t.s().source(room));
    for (const char* clip : {"walk","idle"}) scene["objects"].push_back({{"id",std::string("hero_")+clip},{"position",{20,20}},
        {"animation_resources",{{"main",animPath}}},{"animations",{{"go",{{"resource","main"},{"clip",clip}}}}},{"default_animation","go"}});
    REQUIRE(t.s().edit(room,scene.dump(2)));
    CHECK_EQ(t.apply([](auto& e){return e.renameClip("walk","stroll");}),std::string{});
    const auto shown=t.view();
    REQUIRE(shown.issues.empty() && shown.incomplete.empty());
    REQUIRE(t.s().saveAll());

    Build job(t.s(),{TEST_COMPILER,""},path::join(t.base,"Data"));
    REQUIRE(t.s().startScan(true));
    REQUIRE(job.start(Operation::Build));
    const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(60);
    while (job.active() && std::chrono::steady_clock::now()<until) {
        job.tick();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    REQUIRE(job.state()==State::Succeeded);
    const auto bytes=fs::readFile(path::join(path::parent(job.archive()),"CompiledAssets/Output/Actors/Hero/hero.animb"));
    REQUIRE(bytes);
    auto decoded=animation::decodeAnimationRecord(*bytes,"hero");
    REQUIRE(decoded);
    const auto built=std::make_shared<animation::AnimationResource>(std::move(*decoded));
    REQUIRE(built->clips.size()==2 && shown.clips.size()==2);
    for (const auto& clip : built->clips) {
        const auto* view=shown.clip(clip.name);
        REQUIRE(view && view->exposures.size()==clip.frames.size());
        CHECK(int(clip.fps)==*view->fps && clip.loop==*view->loop && clip.length==view->length && clip.events==playedEvents(*view));
        for (std::size_t i=0;i<clip.frames.size();++i) {
            const auto& e=view->exposures[i];
            CHECK(e.drawing && *e.drawing==clip.frames[i].sprite && e.hold==clip.frames[i].hold && e.start==clip.frameStarts[i]);
        }
        // Played side by side, past the end and around the loop.
        animation::AnimationPlayer game;
        game.play(*animation::AnimationClipRef::find(built,clip.name));
        PreviewPlayback preview;
        preview.reset({view->length,*view->fps,*view->loop,playedEvents(*view)});
        preview.play();
        std::size_t happened=0;
        for (int i=0;i<400;++i) {
            const auto step=animation::animationFlicks(i%3 ? 1./60 : .041);
            const auto all=animation::forEachCrossedEvent(game.clip(),game.advance(step),animation::maxEventsPerAdvance,[&](const auto& e) {
                ++happened;
                CHECK(std::ranges::contains(playedEvents(*view),e));
            });
            CHECK_EQ(preview.advance(step).visited,all.visited);
            REQUIRE(view->at(preview.frame())->drawing && *view->at(preview.frame())->drawing==game.currentSprite());
        }
        CHECK(clip.loop ? happened>6 : happened==1);
    }
    // The drawings came from the pages and with the pivots that they have in the spritesheets.
    const auto& stroll=built->clips[*built->findClip("stroll")];
    std::set<std::string> pages;
    for (const auto& frame : stroll.frames) pages.insert(frame.sprite.image.string());
    CHECK_EQ(pages.size(),std::size_t{4});
    CHECK(std::ranges::any_of(stroll.frames,[](const auto& f){return f.sprite.pivot==Vec2{-3.5f,15};}));
    CHECK(std::ranges::any_of(stroll.frames,[](const auto& f){return f.sprite.pivot==Vec2{-4.5f,11} && f.sprite.source==RectI{2,3,20,11};}));
}
#endif

SCHUIMM_TEST(Animations_AnExposureAlwaysHasATitle)
{
    Exposure e;
    e.index=3;
    CHECK_EQ(e.title(),std::string("Exposure 4"));
    e.image="Art/prop.png";
    CHECK_EQ(e.title(),std::string("prop.png"));
    e.sprite="arm";
    CHECK_EQ(e.title(),std::string("arm"));
}
