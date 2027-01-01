// Sprite animation editing in the editor core: the projection of unfinished and broken resources,
// every AnimationEdit operation, and references from actors, rooms, interfaces, items and cursors.
#include "Editor/Animations.h"
#include "Editor/Thumbnail.h"
#include "Editor/Playback.h"
#include "Editor/Timeline.h"
#include "Core/Image/Image.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Resource/Image/ImageEncoder.h"
#include "TestFramework.h"

#include <chrono>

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
    CHECK(freeAlias(t.view(),bodySheet)=="body_2" && freeAlias(t.view(),"Art/Big Cat.sprites.json")=="Big_Cat");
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
        // An event on frame 7 is valid in both cases. Exposures come from two texture pages.
        REQUIRE(edit.commit(*hero.session));
        const auto view=readAnimation(*hero.session,animPath,*hero.store);
        const auto* clip=view.clip("walk");
        REQUIRE(clip && clip->fps==fps && clip->length==8);
        auto decoded=decodeAnimation(*hero.session,animPath,hero.doc->text);
        REQUIRE(decoded);
        animation::AnimationPlayer game;
        game.play(*animation::AnimationClipRef::find(std::make_shared<animation::AnimationResource>(std::move(*decoded)),"walk"));
        PreviewPlayback preview;
        preview.reset({clip->length,*clip->fps,*clip->loop});
        preview.play();
        const double steps[]{1./60,1./144,.0123,0,.25,.0007,1./13,.031};
        const std::uint32_t speeds[]{playbackSpeedOne,playbackSpeedOne/3,playbackSpeedOne*4,1049};
        std::set<int> seen;
        for (int i=0;i<4000;++i) {
            if (i%97==0) { game.setSpeed(speeds[i/97%4]); preview.setSpeed(speeds[i/97%4]); }
            if (i%211==200) { game.pause(); preview.pause(); }
            if (i%211==210) { game.resume(); preview.play(); }
            if (i==1500) { game.restart(); preview.restart(); }
            const auto flicks=animation::animationFlicks(steps[i%8]);
            game.advance(flicks);
            preview.advance(flicks);
            REQUIRE(preview.position()==game.position() && preview.playing()==(game.status()==animation::PlaybackStatus::Playing));
            const auto* shown=clip->at(preview.frame());
            REQUIRE(std::size_t(shown->index)==game.frameIndex() && shown->drawing && *shown->drawing==game.currentSprite());
            seen.insert(shown->index);
            if (game.status()==animation::PlaybackStatus::Finished) { game.restart(); preview.play(); }
        }
        CHECK(seen.size()==4);
    }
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
