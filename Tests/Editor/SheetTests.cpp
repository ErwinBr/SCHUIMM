// Spritesheet editing in the editor core: the projection of incomplete and broken sheets, every
// SheetEdit operation, and references from animations, rigs and keyframe clips.
#include "Editor/Sheets.h"
#include "Animation/AnimationRecords.h"
#include "Animation/SpriteSheetLoader.h"
#include "Editor/Build.h"
#include "Core/Image/Image.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Resource/Image/ImageEncoder.h"
#include "TestFramework.h"

#include <chrono>
#include <thread>

using namespace schuimm;
using namespace schuimm::editor;
using namespace schuimm::editor::visual;
using json::Json;

namespace {
void put(const std::string& path,std::string_view text)
{
    REQUIRE(fs::createDirectories(std::string(path::parent(path))));
    REQUIRE(fs::writeFileAtomically(path,std::as_bytes(std::span(text))));
}
const std::string sheetPath="Actors/Hero/hero.sprites.json";
const std::string animPath="Actors/Hero/hero.anim.json";
const std::string rigPath="Actors/Hero/hero.rig.json";
const std::string clipPath="Actors/Hero/wave.clip.json";

struct Sheets {
    std::string base=path::join(EDITOR_TEST_ROOT,"sheet-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::optional<Project> project;
    std::optional<Session> session;
    std::shared_ptr<Document> doc;

    explicit Sheets(const std::string& text=initialSource(Kind::Sheet,""))
    {
        REQUIRE(fs::createDirectory(base,true));
        project=*createProject({base,"Adventure","game"});
        image("Art/front.png",{64,32});
        image("Art/back.png",{40,40});
        image("Art/tiny.png",{16,16});
        session.emplace(*project,path::join(base,"Recovery"));
        put(disk(sheetPath),text);
        REQUIRE(session->refresh());
        doc=*session->open(sheetPath);
    }
    std::string disk(const std::string& file) const { return path::join(project->assetRoot(),file); }
    void image(const std::string& file,Extent2D size)
    {
        REQUIRE(fs::createDirectories(std::string(path::parent(disk(file)))));
        auto bytes=encodePng(*Image::create(size));
        REQUIRE(bytes && fs::writeFileAtomically(disk(file),*bytes));
    }
    Session& s() { return *session; }
    Sheet view() { return readSheet(*session,sheetPath); }
    SheetEdit edit() { return {*session,doc}; }
    Json json() { return roomSource(doc->text); }
    // What the runtime makes of the current document.
    Result<animation::SpriteSheet> runtime()
    {
        return animation::decodeSpriteSheet(std::as_bytes(std::span(doc->text)),sheetPath,[&](const AssetPath& p)->Result<Extent2D> {
            return session->index().at(p.string()).dimensions;
        });
    }
};
const std::string typical=R"({
  "version": 1,
  "pages": { "front": "Art/front.png", "back": "Art/back.png" },
  "grids": [
    { "page": "front", "origin": [0, 0], "cell_size": [16, 16], "columns": 3, "rows": 2, "pivot": [8, 16],
      "names": ["walk_1", "walk_2", null, "idle", null, null], "pivots": { "walk_2": [7, 15] } }
  ],
  "sprites": {
    "head": { "page": "back", "source": [0, 0, 10, 12], "pivot": [5, 12] },
    "hand": { "page": "front", "source": [48, 0, 8, 8] }
  }
})";
void references(Sheets& t)
{
    // The other sheet has a sprite with the same name: it must never change.
    put(t.disk("Actors/Hero/other.sprites.json"),R"({"version":1,"pages":{"p":"Art/tiny.png"},
        "sprites":{"walk_2":{"page":"p","source":[0,0,4,4]},"head":{"page":"p","source":[0,0,4,4]}}})");
    put(t.disk(animPath),R"({ "version": 1,
  "spritesheets": { "hero": "Actors/Hero/hero.sprites.json", "also": "Actors/Hero/hero.sprites.json", "other": "Actors/Hero/other.sprites.json" },
  "clips": { "walk": { "fps": 4, "loop": true, "frames": [
    { "sheet": "hero", "sprite": "walk_1" },
    { "sheet": "hero", "sprite": "walk_2", "hold": 3 },
    { "sheet": "other", "sprite": "walk_2" },
    { "sheet": "also", "sprite": "walk_2" } ] } } })");
    put(t.disk(rigPath),R"({ "version": 1, "spritesheets": { "h": "Actors/Hero/hero.sprites.json" },
  "nodes": [ { "name": "root" }, { "name": "head", "parent": "root", "sprite": { "sheet": "h", "sprite": "head" } } ] })");
    put(t.disk(clipPath),R"({ "version": 1, "fps": 12, "length": 6, "loop": true,
  "spritesheets": { "h": "Actors/Hero/hero.sprites.json", "o": "Actors/Hero/other.sprites.json" },
  "tracks": [ { "node": "head", "property": "sprite", "keyframes": [
    { "frame": 0, "value": { "sheet": "h", "sprite": "head" } },
    { "frame": 2, "value": { "sheet": "o", "sprite": "head" } },
    { "frame": 3, "value": { "sheet": "h", "sprite": "walk_2" } } ] } ] })");
    REQUIRE(t.s().refresh());
}
int count(std::string_view text,std::string_view part)
{
    int n=0;
    for (auto at=text.find(part);at!=text.npos;at=text.find(part,at+part.size())) ++n;
    return n;
}
const SheetResolution removal{true,{},false};
} // namespace

SCHUIMM_TEST(Sheets_FromNothingToAFinishedSheet)
{
    Sheets t;
    auto view=t.view();
    CHECK(view.readable && view.pages.empty() && view.issues.empty());
    CHECK(view.incomplete.contains("texture page"));
    CHECK(sheetTree(view).rows.empty());

    auto edit=t.edit();
    CHECK(!edit.addPage("1st","Art/front.png"));
    CHECK(!edit.addPage("front","Art/missing.png"));
    REQUIRE(edit.addPage("front","Art/front.png"));
    CHECK(!edit.addPage("front","Art/back.png"));
    REQUIRE(edit.commit(t.s()));
    // A page without sprites is unfinished, not broken.
    view=t.view();
    CHECK(view.issues.empty() && view.incomplete.contains("sprite"));
    CHECK(view.page("front")->size==(Extent2D{64,32}));

    auto grid=t.edit();
    CHECK(!grid.addGrid("back",{{{0,0}},{{16,16}},{},4,2},{}));
    auto key=grid.addGrid("front",{{{0,0}},{{16,16}},{},4,2},{8,16});
    REQUIRE(key && *key=="/grids/0");
    REQUIRE(grid.commit(t.s()));
    CHECK(!t.view().incomplete.empty() && t.view().grids.at(0).names.size()==8);
    CHECK(!t.runtime().has_value());

    auto names=t.edit();
    REQUIRE(names.nameCells(0,{{0,"walk_1"},{5,"walk_2"}}));
    REQUIRE(names.commit(t.s()));
    CHECK(t.view().incomplete.empty());
    REQUIRE(t.runtime().has_value());
    CHECK(t.runtime()->find("walk_2")->sprite.source==(RectI{16,16,16,16}));

    // The same image as a second page, and a manual sprite on a page that has a grid.
    auto more=t.edit();
    REQUIRE(more.addPage("again","Art/front.png"));
    REQUIRE(more.addSprite("whole","front",{1,2,30,20},{15,20}));
    REQUIRE(more.commit(t.s()));
    REQUIRE(t.runtime().has_value());
    CHECK(t.runtime()->pages.size()==2 && t.runtime()->sprites.size()==3);
    CHECK(t.view().sprite("/sprites/whole")->pivot==(Vec2{15,20}));

    REQUIRE(t.s().save(sheetPath));
    const auto saved=t.doc->text;
    REQUIRE(t.s().close(sheetPath));
    t.doc=*t.s().open(sheetPath);
    CHECK(t.doc->text==saved && !t.doc->modified());
}

SCHUIMM_TEST(Sheets_ProjectionAndExplorerTree)
{
    Sheets t(typical);
    const auto view=t.view();
    CHECK(view.issues.empty() && view.incomplete.empty());
    CHECK_EQ(view.sprites.size(),std::size_t{5});
    const auto walk=view.sprite("/grids/0/names/1");
    REQUIRE(walk!=nullptr);
    CHECK(walk->name=="walk_2" && walk->ownPivot && walk->pivot==(Vec2{7,15}) && walk->source==(RectI{16,0,16,16}));
    CHECK(!view.named("idle")->ownPivot && view.named("idle")->pivot==(Vec2{8,16}));
    // An unused cell has no sprite, but can be selected.
    CHECK(!view.sprite("/grids/0/names/2"));
    CHECK(view.entry("/grids/0/names/2")->source==(RectI{32,0,16,16}));
    CHECK(!view.entry("/grids/0/names/6") && !view.entry("/grids/0"));
    // Every resolved value is what the runtime uses.
    const auto runtime=t.runtime();
    REQUIRE(runtime.has_value());
    for (const auto& sprite : view.sprites) {
        const auto* used=runtime->find(sprite.name);
        REQUIRE(used!=nullptr);
        CHECK(used->sprite.source==*sprite.source && used->sprite.pivot==sprite.pivot);
    }

    const auto tree=sheetTree(view);
    std::vector<std::string> keys;
    for (const auto& row : tree.rows) keys.push_back(row.key+"<"+row.parent);
    CHECK(keys==(std::vector<std::string>{"/pages/back<","/sprites/head</pages/back","/pages/front<","/grids/0</pages/front",
        "/grids/0/names/0</grids/0","/grids/0/names/1</grids/0","/grids/0/names/3</grids/0","/sprites/hand</pages/front"}));
    CHECK(tree.find("/pages/back")->kind==NodeKind::SheetPage && tree.find("/pages/back")->renameable());
    CHECK(!tree.find("/grids/0")->renameable() && tree.find("/grids/0")->deletable());
    CHECK(!t.doc->modified());
}

SCHUIMM_TEST(Sheets_PagesRenameReplaceAndRemove)
{
    Sheets t(typical);
    auto rename=t.edit();
    CHECK(!rename.renamePage("front","back"));
    CHECK(!rename.renamePage("front","fr ont"));
    REQUIRE(rename.renamePage("front","body"));
    REQUIRE(rename.commit(t.s()));
    CHECK(t.json()["grids"][0]["page"]=="body" && t.json()["sprites"]["hand"]["page"]=="body");
    CHECK(t.json()["sprites"]["head"]["page"]=="back");
    REQUIRE(t.runtime().has_value());

    // A smaller image keeps every definition and reports what no longer fits.
    auto replace=t.edit();
    REQUIRE(replace.setImage("body","Art/tiny.png"));
    REQUIRE(replace.commit(t.s()));
    auto view=t.view();
    CHECK(view.sprites.size()==5 && view.page("body")->defect.empty());
    CHECK(!view.grids[0].defect.empty() && !view.sprite("/sprites/hand")->defect.empty());
    CHECK(view.sprite("/sprites/head")->defect.empty());
    // Repair one entry at a time, although others are still broken.
    auto hand=t.edit();
    REQUIRE(hand.setSource("/sprites/hand",{8,0,8,8}));
    REQUIRE(hand.commit(t.s()));
    auto shrink=t.edit();
    REQUIRE(shrink.setGrid(0,{{},{{5,5}},{},{},{}}));
    REQUIRE(shrink.commit(t.s()));
    CHECK(t.view().issues.empty());
    REQUIRE(t.runtime().has_value());
    for (int i=0;i<3;++i) REQUIRE(t.s().undo());

    auto drop=t.edit();
    REQUIRE(drop.removePage("body"));
    CHECK(drop.removed()==(std::vector<std::string>{"hand","idle","walk_1","walk_2"}));
    CHECK(!drop.commit(t.s())); // Not confirmed.
    REQUIRE(drop.commit(t.s(),removal));
    CHECK(t.json()["pages"].size()==1 && t.json()["grids"].empty() && t.json()["sprites"].size()==1);
    REQUIRE(t.runtime().has_value());
    REQUIRE(t.s().undo());
    REQUIRE(t.s().undo());
    CHECK(t.doc->text==typical && !t.doc->modified());
}

SCHUIMM_TEST(Sheets_ManualSprites)
{
    Sheets t(typical);
    auto edit=t.edit();
    CHECK(!edit.addSprite("walk_1","front",{0,0,4,4},{})); // A grid cell has the name.
    REQUIRE(edit.addSprite("foot","front",{60,28,4,4},{2,4}));
    REQUIRE(edit.commit(t.s()));
    auto outside=t.edit();
    REQUIRE(outside.setSource("/sprites/foot",{61,28,4,4}));
    CHECK(!outside.commit(t.s()));
    auto negative=t.edit();
    REQUIRE(negative.setSource("/sprites/foot",{-1,0,4,4}));
    CHECK(!negative.commit(t.s()));
    auto empty=t.edit();
    REQUIRE(empty.setSource("/sprites/foot",{0,0,0,4}));
    CHECK(!empty.commit(t.s()));
    CHECK(t.view().named("foot")->source==(RectI{60,28,4,4}));

    // Another page: same name and pivot, but the rectangle has to fit.
    auto page=t.edit();
    CHECK(!page.setPage("/sprites/foot","back"));
    REQUIRE(page.setSource("/sprites/foot",{20,28,4,4}));
    REQUIRE(page.setPage("/sprites/foot","back"));
    REQUIRE(page.commit(t.s()));
    CHECK(t.view().named("foot")->page=="back" && t.view().named("foot")->pivot==(Vec2{2,4}));

    auto copy=t.edit();
    CHECK(!copy.duplicateSprite("foot","head"));
    REQUIRE(copy.duplicateSprite("foot",freeSpriteName(t.view(),"foot")));
    REQUIRE(copy.commit(t.s()));
    CHECK(t.json()["sprites"]["foot_2"]==t.json()["sprites"]["foot"]);
    auto change=t.edit();
    REQUIRE(change.setPivot({"/sprites/foot_2"},-3.5f,{}));
    REQUIRE(change.commit(t.s()));
    CHECK(t.view().named("foot_2")->pivot==(Vec2{-3.5f,4}) && t.view().named("foot")->pivot==(Vec2{2,4}));
    CHECK(t.doc->text.contains("[-3.5, 4]") || t.doc->text.contains("[-3.5,4]"));
}

SCHUIMM_TEST(Sheets_GridGeometryKeepsNamesInTheirCells)
{
    Sheets t(typical);
    auto outside=t.edit();
    REQUIRE(outside.setGrid(0,{{{32,0}},{},{},{},{}}));
    CHECK(!outside.commit(t.s())); // The complete extent of a valid grid is checked.
    auto many=t.edit();
    CHECK(!many.setGrid(0,{{},{},{},20000,1}));
    CHECK(!many.setGrid(0,{{},{},{},200,200}));

    auto wider=t.edit();
    auto dropped=wider.setGrid(0,{{},{},{},4,{}});
    REQUIRE(dropped && dropped->empty());
    REQUIRE(wider.commit(t.s()));
    CHECK(t.json()["grids"][0]["names"]==(Json{"walk_1","walk_2",nullptr,nullptr,"idle",nullptr,nullptr,nullptr}));
    REQUIRE(t.runtime().has_value());
    CHECK(t.runtime()->find("idle")->sprite.source==(RectI{0,16,16,16}));

    auto smaller=t.edit();
    dropped=smaller.setGrid(0,{{},{},{},1,2});
    REQUIRE(dropped);
    CHECK(*dropped==std::vector<std::string>{"walk_2"});
    CHECK(smaller.removed()==std::vector<std::string>{"walk_2"});
    CHECK(!smaller.commit(t.s()));
    REQUIRE(smaller.commit(t.s(),removal));
    CHECK(t.json()["grids"][0]["names"]==(Json{"walk_1","idle"}));
    CHECK(!t.json()["grids"][0].contains("pivots")); // The override went with its cell.
    REQUIRE(t.s().undo());
    CHECK(t.view().named("walk_2")->pivot==(Vec2{7,15}));

    CHECK(dividedCell({2412,3260},{0,0},{6,5},{0,0})==(std::array{402,652}));
    CHECK(dividedCell({64,32},{1,2},{3,2},{2,1})==(std::array{19,14})); // What remains stays unused.
    CHECK(dividedCell({64,32},{0,0},{64,32},{0,0})==(std::array{1,1}));
    CHECK(dividedCell({64,32},{0,0},{65,1},{0,0})==(std::array{0,0}));
    CHECK(dividedCell({64,32},{0,0},{3,1},{32,0})==(std::array{0,0}));
    CHECK(dividedCell({64,32},{0,0},{0,1},{0,0})==(std::array{0,0}));
    CHECK(dividedCell({64,32},{0,0},{16384,16384},{16384,16384})==(std::array{0,0}));
    CHECK(fittingCells({64,32},{0,0},{16,16},{0,0})==(std::array{4,2}));
    CHECK(fittingCells({64,32},{1,1},{16,16},{2,0})==(std::array{3,1}));
    CHECK(fittingCells({64,32},{60,0},{16,16},{0,0})==(std::array{0,0}));
}

SCHUIMM_TEST(Sheets_NamingCells)
{
    Sheets t(typical);
    const auto view=t.view();
    auto names=sequentialNames(view,0,{0,1,2,4},"walk_",1,2);
    REQUIRE(names.size()==4);
    CHECK(names[0].name=="walk_01" && names[3].name=="walk_04" && names[3].cell==4);
    for (const auto& name : names) CHECK(name.issue.empty());
    CHECK(sequentialNames(view,0,{0},"head",1,0)[0].name=="head1");
    CHECK(!sequentialNames(view,0,{2},"1walk_",1,2)[0].issue.empty());
    // Existing names of cells that are not renamed are never overwritten.
    names=sequentialNames(view,0,{2,4},"walk_",1,1);
    CHECK(!names[0].issue.empty() && !names[1].issue.empty());
    auto clash=t.edit();
    CHECK(!clash.nameCells(0,{{2,"walk_1"}}));
    CHECK(!clash.nameCells(0,{{2,"head"}}));
    CHECK(!clash.nameCells(0,{{2,"new"},{4,"new"}}));
    CHECK(!clash.nameCells(0,{{2,"no good"}}));
    CHECK(!clash.nameCells(0,{{6,"beyond"}}));

    // An override follows its name, and cells may exchange names.
    auto swap=t.edit();
    REQUIRE(swap.nameCells(0,{{0,"walk_2"},{1,"walk_1"}}));
    REQUIRE(swap.commit(t.s()));
    CHECK(t.json()["grids"][0]["pivots"]==(Json{{"walk_1",{7,15}}}));
    CHECK(t.view().sprite("/grids/0/names/1")->pivot==(Vec2{7,15}));
    REQUIRE(t.s().undo());

    auto unused=t.edit();
    REQUIRE(unused.nameCells(0,{{1,""}}));
    CHECK(unused.removed()==std::vector<std::string>{"walk_2"});
    REQUIRE(unused.commit(t.s(),removal));
    CHECK(t.json()["grids"][0]["names"][1].is_null() && !t.json()["grids"][0].contains("pivots"));
    REQUIRE(t.runtime().has_value());
}

SCHUIMM_TEST(Sheets_InheritedAndIndividualPivots)
{
    Sheets t(typical);
    auto shared=t.edit();
    REQUIRE(shared.setPivot({"/grids/0"},6.f,{}));
    REQUIRE(shared.commit(t.s()));
    CHECK(t.view().named("walk_1")->pivot==(Vec2{6,16}) && t.view().named("walk_2")->pivot==(Vec2{7,15}));

    // Several at once, in one step; the coordinate that is not given stays each sprite's own.
    auto several=t.edit();
    REQUIRE(several.setPivot({"/grids/0/names/0","/grids/0/names/1","/sprites/head"},{},40.f));
    REQUIRE(several.commit(t.s()));
    CHECK(t.view().named("walk_1")->pivot==(Vec2{6,40}) && t.view().named("walk_1")->ownPivot);
    CHECK(t.view().named("walk_2")->pivot==(Vec2{7,40}) && t.view().named("head")->pivot==(Vec2{5,40}));
    CHECK(t.view().named("idle")->pivot==(Vec2{6,16}));
    REQUIRE(t.runtime().has_value());
    CHECK(t.runtime()->find("walk_1")->sprite.pivot==(Vec2{6,40}));
    REQUIRE(t.s().undo());
    CHECK(!t.view().named("walk_1")->ownPivot && t.view().named("head")->pivot==(Vec2{5,12}));
    REQUIRE(t.s().redo());

    auto preset=t.edit();
    REQUIRE(preset.presetPivot({"/grids/0/names/3","/sprites/head"},{0.5f,1}));
    REQUIRE(preset.commit(t.s()));
    CHECK(t.view().named("idle")->pivot==(Vec2{8,16}) && t.view().named("head")->pivot==(Vec2{5,12}));

    auto reset=t.edit();
    REQUIRE(reset.resetPivot({"/grids/0/names/0","/grids/0/names/1","/grids/0/names/3"}));
    REQUIRE(reset.commit(t.s()));
    CHECK(!t.json()["grids"][0].contains("pivots"));
    CHECK(t.view().named("walk_2")->pivot==(Vec2{6,16}));
    auto nothing=t.edit();
    CHECK(!nothing.resetPivot({"/grids/0/names/0"}));
    CHECK(!nothing.setPivot({"/grids/0/names/2"},1.f,1.f)); // Unused.
    CHECK(!nothing.setPivot({"/sprites/head"},2e6f,1.f));
}

SCHUIMM_TEST(Sheets_RenamingUpdatesEveryStructuredUse)
{
    Sheets t(typical);
    references(t);
    put(t.disk("hero.sch"),"global:\n\tfunc hint():\n\t\tsay(\"walk_2\")\n");
    REQUIRE(t.s().refresh());
    const auto uses=spriteUses(t.s(),sheetPath,{"walk_2","head"});
    CHECK_EQ(uses.uses.size(),std::size_t{5});
    REQUIRE(uses.scripts.size()==1);
    CHECK(uses.scripts[0].path=="hero.sch");

    // Unsaved contents of an open resource count, not the file.
    auto anim=*t.s().open(animPath);
    auto text=anim->text;
    text.replace(text.find("\"hold\": 3"),9,"\"hold\": 7");
    REQUIRE(t.s().edit(animPath,text));

    auto edit=t.edit();
    REQUIRE(edit.renameSprite("/grids/0/names/1","stride"));
    CHECK(edit.removed().empty());
    REQUIRE(edit.commit(t.s()));
    CHECK(t.json()["grids"][0]["pivots"]==(Json{{"stride",{7,15}}}));
    CHECK(count(anim->text,"\"stride\"")==2 && count(anim->text,"\"walk_2\"")==1);
    CHECK(anim->text.contains("\"hold\": 7"));
    CHECK(anim->text.contains(R"({ "sheet": "other", "sprite": "walk_2" })"));
    // The clip was not open: it is now, with an unsaved change.
    REQUIRE(t.s().documents().contains(clipPath));
    CHECK(t.s().documents().at(clipPath)->modified());
    CHECK(!t.s().documents().contains(rigPath));
    for (const auto& problem : t.s().problems()) CHECK(classify(problem.path)==Kind::Script);

    REQUIRE(t.s().undo());
    CHECK(t.doc->text==typical && anim->text==text);
    CHECK(!t.s().documents().at(clipPath)->modified());
    REQUIRE(t.s().redo());
    REQUIRE(t.s().saveAll());
    CHECK(t.view().named("stride") && !anim->modified());

    auto head=t.edit();
    REQUIRE(head.renameSprite("/sprites/head","skull"));
    REQUIRE(head.commit(t.s()));
    CHECK(roomSource(t.s().source(rigPath))["nodes"][1]["sprite"]["sprite"]=="skull");
    CHECK(roomSource(t.s().source(clipPath))["tracks"][0]["keyframes"][0]["value"]["sprite"]=="skull");
    CHECK(roomSource(t.s().source(clipPath))["tracks"][0]["keyframes"][1]["value"]["sprite"]=="head");
}

SCHUIMM_TEST(Sheets_ReferencedSpritesAreNotDeleted)
{
    Sheets t(typical);
    references(t);
    const auto anim=t.s().source(animPath);
    for (const Keys& keys : {Keys{"/grids/0/names/1"},Keys{"/grids/0"},Keys{"/pages/front"},Keys{"/sprites/head"}}) {
        auto edit=t.edit();
        REQUIRE(edit.remove(keys));
        CHECK(!edit.affected(t.s()).uses.empty());
        auto result=edit.commit(t.s(),removal);
        CHECK(!result && result.error().message.contains("still used"));
    }
    auto resize=t.edit();
    REQUIRE(resize.setGrid(0,{{},{},{},1,{}}));
    CHECK(!resize.commit(t.s(),removal));
    CHECK(t.doc->text==typical && t.s().source(animPath)==anim);

    auto edit=t.edit();
    REQUIRE(edit.remove({"/grids/0/names/1"}));
    CHECK(!edit.commit(t.s(),{true,{{"walk_2","gone"}},false}));
    REQUIRE(edit.commit(t.s(),{true,{{"walk_2","idle"}},false}));
    CHECK(count(t.s().source(animPath),"\"idle\"")==2);
    REQUIRE(t.runtime().has_value());
    CHECK(t.s().problems().empty());
    REQUIRE(t.s().undo());
    CHECK(t.doc->text==typical && t.s().source(animPath)==anim);

    // An unused sprite goes without further ado, but still explicitly.
    auto hand=t.edit();
    REQUIRE(hand.remove({"/sprites/hand"}));
    CHECK(!hand.commit(t.s()));
    REQUIRE(hand.commit(t.s(),removal));
}

SCHUIMM_TEST(Sheets_UnsafeRelatedResourcesBlockTheWholeChange)
{
    Sheets t(typical);
    references(t);
    auto rig=*t.s().open(rigPath);
    const auto valid=rig->text;
    REQUIRE(t.s().edit(rigPath,"{ \"spritesheets\": \"Actors/Hero/hero.sprites.json\", "));
    auto edit=t.edit();
    REQUIRE(edit.renameSprite("/sprites/head","skull"));
    auto result=edit.commit(t.s());
    CHECK(!result && result.error().message.contains(rigPath));
    CHECK(t.doc->text==typical && !t.s().documents().contains(clipPath));
    // Accepting that keeps the unreadable text as it is.
    const auto broken=rig->text;
    REQUIRE(edit.commit(t.s(),{false,{},true}));
    CHECK(rig->text==broken && t.view().named("skull"));
    REQUIRE(t.s().undo());

    REQUIRE(t.s().edit(rigPath,valid+" "));
    put(t.disk(rigPath),valid+"\n");
    REQUIRE(t.s().refresh());
    REQUIRE(rig->conflict);
    auto again=t.edit();
    REQUIRE(again.renameSprite("/sprites/head","skull"));
    result=again.commit(t.s());
    CHECK(!result && t.doc->text==typical);
    REQUIRE(t.s().resolve(rigPath,true));
    auto last=t.edit();
    REQUIRE(last.renameSprite("/sprites/head","skull"));
    REQUIRE(last.commit(t.s()));
}

SCHUIMM_TEST(Sheets_BrokenSheetsAreRepairedStepByStep)
{
    // Several independent defects: a missing image, an invalid override, a dangling override, a
    // malformed sprite, a duplicate name and an unknown page.
    Sheets t(R"({ "version": 1,
      "pages": { "front": "Art/front.png", "gone": "Art/gone.png" },
      "grids": [
        { "page": "front", "origin": [0, 0], "cell_size": [16, 16], "columns": 2, "rows": 1, "names": ["one", "two"],
          "pivots": { "one": ["x", 3], "three": [0, 0] } },
        { "page": "nowhere", "origin": [0, 0], "cell_size": [8, 8], "columns": 1, "rows": 1, "names": ["four"] } ],
      "sprites": { "bad": { "page": "front", "source": [0, 0, "w", 4] }, "one": { "page": "front", "source": [0, 0, 1, 1] },
                   "far": { "page": "gone", "source": [100, 100, 10, 10] } } })");
    auto view=t.view();
    CHECK(view.readable && view.pages.size()==2 && view.grids.size()==2 && view.sprites.size()==6);
    CHECK(!view.page("gone")->defect.empty() && view.page("front")->defect.empty());
    CHECK(!view.grids[0].defect.empty() && !view.grids[1].defect.empty());
    CHECK(!view.sprite("/sprites/bad")->defect.empty() && !view.sprite("/sprites/bad")->source);
    CHECK(!view.sprite("/sprites/one")->defect.empty());  // A duplicate.
    CHECK(view.sprite("/sprites/far")->defect.empty());   // Only its page is broken.
    CHECK(sheetTree(view).find(sheetOrphans) && sheetTree(view).find("/grids/1")->parent==sheetOrphans);

    const auto before=view.issues.size();
    // A valid edit elsewhere is accepted, an invalid one is not hidden by the other errors.
    auto fine=t.edit();
    REQUIRE(fine.setPivot({"/grids/0/names/1"},4.f,5.f));
    REQUIRE(fine.commit(t.s()));
    CHECK(t.view().issues.size()==before);
    auto worse=t.edit();
    REQUIRE(worse.setGrid(0,{{{60,0}},{},{},{},{}}));
    CHECK(!worse.commit(t.s()));
    auto outside=t.edit();
    REQUIRE(outside.setSource("/sprites/one",{64,0,4,4}));
    CHECK(!outside.commit(t.s()));

    // Each repair on its own, in any order.
    const auto step=[&](auto change) {
        const auto left=t.view().issues.size();
        auto edit=t.edit();
        REQUIRE(change(edit));
        REQUIRE(edit.commit(t.s(),removal));
        CHECK(t.view().issues.size()<left);
    };
    step([](SheetEdit& e){return e.setPage("/grids/1","front");});
    step([](SheetEdit& e){return e.setSource("/sprites/bad",{0,0,4,4});});
    step([](SheetEdit& e){return e.resetPivot({"/grids/0/names/0"});});
    step([](SheetEdit& e){return e.renameSprite("/sprites/one","single");});
    auto image=t.edit();
    REQUIRE(image.setImage("gone","Art/tiny.png"));
    REQUIRE(image.commit(t.s()));
    CHECK(t.view().page("gone")->defect.empty());
    CHECK(!t.view().sprite("/sprites/far")->defect.empty()); // Exposed by the repair.
    step([](SheetEdit& e){return e.setSource("/sprites/far",{0,0,10,10});});
    // The dangling override is the last one.
    REQUIRE(t.view().issues.size()==1);
    CHECK(t.view().issues[0].message.contains("three"));
    step([](SheetEdit& e){return e.dropStrayPivots(0);});
    CHECK(t.view().issues.empty());
    REQUIRE(t.runtime().has_value());
}

SCHUIMM_TEST(Sheets_UnreadableAndExternalChanges)
{
    Sheets t(typical);
    auto stale=t.edit();
    REQUIRE(stale.setPivot({"/sprites/head"},1.f,1.f));
    put(t.disk(sheetPath),typical+"\n");
    REQUIRE(t.s().refresh());
    CHECK(!stale.commit(t.s())); // Built on the previous text.
    CHECK(t.doc->text==typical+"\n");
    REQUIRE(t.s().edit(sheetPath,"{ \"version\": 1, "));
    CHECK(!t.view().readable);
    CHECK(!t.edit().addPage("p","Art/tiny.png"));
    REQUIRE(t.s().undo());

    // Formatting and unrelated text survive a structural edit.
    auto edit=t.edit();
    REQUIRE(edit.setPivot({"/sprites/head"},6.f,12.f));
    REQUIRE(edit.commit(t.s()));
    auto expected=typical+"\n";
    expected.replace(expected.find("[5, 12]"),7,"[6, 12]");
    CHECK(t.doc->text==expected);
}

SCHUIMM_TEST(Sheets_LargeSheetReportsEveryProblem)
{
    Json sprites=Json::object();
    for (int i=0;i<8000;++i) sprites["s"+std::to_string(i)]={{"page","p"},{"source",{0,0,i%97==0 ? 90 : 4,4}}};
    Json names=Json::array();
    for (int i=0;i<4096;++i) names.push_back("c"+std::to_string(i));
    Sheets t(Json{{"version",1},{"pages",{{"p","Art/front.png"}}},{"sprites",sprites},{"grids",{{{"page","p"},{"origin",{0,0}},
        {"cell_size",{1,1}},{"columns",64},{"rows",64},{"names",names}}}}}.dump());
    const auto view=t.view();
    CHECK(view.sprites.size()==12096);
    CHECK_EQ(view.issues.size(),std::size_t{84}); // Every 97th sprite is too wide, and the grid too tall.
    std::set<std::string> reported;
    for (const auto& issue : view.issues) reported.insert(issue.key);
    CHECK(reported.contains("/grids/0"));
    for (int i=0;i<8000;++i) CHECK(reported.contains("/sprites/s"+std::to_string(i))==(i%97==0));
}

#ifdef TEST_COMPILER
namespace {
void copyTree(const std::string& from,const std::string& to)
{
    REQUIRE(fs::createDirectories(to));
    const auto entries=fs::listDirectory(from);
    REQUIRE(entries);
    for (const auto& entry : *entries) {
        const auto source=path::join(from,entry.name),target=path::join(to,entry.name);
        if (entry.type==fs::FileType::Directory) { copyTree(source,target); continue; }
        const auto bytes=fs::readFile(source);
        REQUIRE(bytes && fs::writeFile(target,*bytes));
    }
}
} // namespace

// What the editor shows, what the runtime loads and what the rig uses are the same pivots.
SCHUIMM_TEST(Sheets_BuildUsesTheEditedPivots)
{
    const auto root=path::join(EDITOR_TEST_ROOT,"sheet-build-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    copyTree(path::join(ACTOR_ROOT,"Assets"),path::join(root,"Assets"));
    const auto bytes=fs::readFile(path::join(ACTOR_ROOT,"ActorDemo.schuimm-project.json"));
    REQUIRE(bytes && fs::writeFile(path::join(root,"ActorDemo.schuimm-project.json"),*bytes));
    const auto project=loadProject(path::join(root,"ActorDemo.schuimm-project.json"));
    REQUIRE(project);
    Session session(*project,path::join(root,"Recovery"));
    REQUIRE(session.refresh());
    const std::string file="Actors/Puppet/puppet.sprites.json";
    const auto doc=session.open(file);
    REQUIRE(doc);

    const auto before=readSheet(session,file);
    const auto* legs=before.named("legs_stand");
    REQUIRE(legs && legs->grid>=0);
    SheetEdit edit(session,*doc);
    REQUIRE(edit.setPivot({legs->key},-3.f,21.5f));
    REQUIRE(edit.renameSprite(before.named("torso")->key,"chest"));
    REQUIRE(edit.commit(session));
    REQUIRE(session.saveAll());

    Build job(session,{TEST_COMPILER,""},path::join(root,"Data"));
    REQUIRE(session.startScan(true));
    REQUIRE(job.start(Operation::Build));
    const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(60);
    while (job.active() && std::chrono::steady_clock::now()<until) {
        job.tick();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    REQUIRE(job.state()==State::Succeeded);

    const auto output=path::join(path::parent(job.archive()),"CompiledAssets/Output/Actors/Puppet");
    const auto sheetBytes=fs::readFile(path::join(output,"puppet.spritesb")),rigBytes=fs::readFile(path::join(output,"puppet.rigb"));
    REQUIRE(sheetBytes && rigBytes);
    const auto sheet=animation::decodeSpriteSheetRecord(*sheetBytes,"sheet");
    const auto rig=animation::decodeRigRecord(*rigBytes,"rig");
    REQUIRE(sheet && rig);
    const auto shown=readSheet(session,file);
    CHECK(shown.issues.empty());
    std::size_t compared=0;
    for (const auto& sprite : shown.sprites) {
        const auto* built=sheet->find(sprite.name);
        REQUIRE(built);
        CHECK(built->sprite.pivot==sprite.pivot);
        CHECK(built->sprite.source==*sprite.source);
        ++compared;
    }
    CHECK(compared==before.sprites.size());
    CHECK(shown.named("legs_stand")->pivot==(Vec2{-3,21.5f}));
    const auto node=rig->findNode("legs"),torso=rig->findNode("torso");
    REQUIRE(node && torso);
    CHECK(rig->nodes[*node].restSprite==sheet->find("legs_stand")->sprite);
    CHECK(rig->nodes[*torso].restSprite==sheet->find("chest")->sprite);
}
#endif
