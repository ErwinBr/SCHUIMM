#include "TestFramework.h"
#include "Editor/Resources.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"

#include <chrono>
#include <algorithm>
#ifndef _WIN32
#include <unistd.h>
#endif

using namespace schuimm;
using namespace schuimm::editor;

namespace {
std::string temporary()
{
    auto dir = path::join(EDITOR_TEST_ROOT, "edit-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    REQUIRE(fs::createDirectory(dir, true));
    return dir;
}
void put(const std::string& path, std::string_view text)
{
    REQUIRE(fs::writeFileAtomically(path, std::as_bytes(std::span(text))));
}
std::string get(const std::string& path)
{
    auto data = fs::readFile(path);
    REQUIRE(data);
    return {reinterpret_cast<const char*>(data->data()), data->size()};
}
struct Example {
    std::string base = temporary();
    Project project = *createProject({base, "Adventure", "game"});
    Session session{project, path::join(base, "Recovery")};
    Example() { REQUIRE(session.refresh()); }
};
const std::string start = "Rooms/Start.room.json";
std::size_t locate(const Analysis& a, const std::string& pointer)
{
    for (std::size_t i = 0; i < a.fields.size(); ++i)
        if (a.fields[i].pointer == pointer) return i;
    REQUIRE(false);
    return 0;
}
} // namespace

SCHUIMM_TEST(Editor_ActorDemoInventory)
{
    auto demo = loadProject(path::join(ACTOR_ROOT, "ActorDemo.schuimm-project.json"));
    REQUIRE(demo);
    Session s(*demo);
    REQUIRE(s.refresh());
    for (auto k : {Kind::Game, Kind::Actor, Kind::Room, Kind::Interface, Kind::Item, Kind::Sheet,
                   Kind::Animation, Kind::Clip, Kind::Rig, Kind::Script, Kind::Audio, Kind::Font, Kind::Image})
        CHECK(!s.choices(k).empty());
    for (const auto& [key, file] : s.index()) {
        if (file.kind > Kind::Clip) continue;
        auto stamp = file.stamp;
        auto doc = s.open(key);
        REQUIRE(doc);
        CHECK((*doc)->model.supported);
        REQUIRE(s.save(key));
        CHECK(*fs::fileStamp(s.absolute(key)) == stamp);
        REQUIRE(s.close(key));
    }
    for (const auto& p : s.problems()) std::fprintf(stderr, "%s: %s\n", p.path.c_str(), p.message.c_str());
    CHECK(s.problems().empty());
}

SCHUIMM_TEST(Editor_TextAndStructured)
{
    Example ex;
    auto& s = ex.session;
    auto doc = *s.open(start);
    CHECK(*s.open("Rooms/./Start.room.json") == doc);
    const auto original = doc->text;
    REQUIRE(s.edit(start, "{\n  \"id\": 1, \"id\": 2}"));
    CHECK(!doc->model.syntax.empty());
    CHECK(!s.property(start, 0, Change::Set, "{}"));
    CHECK(!s.close(start));
    REQUIRE(s.undo());
    CHECK(!doc->modified());
    CHECK(doc->text == original);
    REQUIRE(s.redo());
    REQUIRE(s.save(start));
    CHECK(get(s.absolute(start)) == doc->text);
    REQUIRE(s.undo());
    CHECK(doc->modified());
    REQUIRE(s.edit(start, "{\n invalid"));
    s.validate();
    CHECK(!s.problems().empty());
    CHECK(s.problems().front().line == 2);
    REQUIRE(s.edit(start, R"({"version":2,"future":7})"));
    CHECK(!doc->model.supported);
    const std::string source = R"({ "version":1, "future": {"x":1.00}, "values":[1, 2], "id":"a" })";
    REQUIRE(s.edit(start, source));
    REQUIRE(s.property(start, locate(doc->model, "/id"), Change::Set, "\"b\""));
    CHECK(doc->text.find(R"("future": {"x":1.00})") != std::string::npos);
    REQUIRE(s.property(start, locate(doc->model, "/values/1"), Change::Up));
    CHECK(doc->text.find("[2, 1]") != std::string::npos);
    REQUIRE(s.property(start, locate(doc->model, "/values/0"), Change::Remove));
    REQUIRE(s.property(start, locate(doc->model, "/values"), Change::Append, "3"));
    CHECK(doc->text.find("[1, 3]") != std::string::npos);
    CHECK(!s.property(start, 0, Change::Append, "2", "id"));
    s.validate();
    CHECK(!s.problems().empty());
    REQUIRE(s.close(start, true));
}

SCHUIMM_TEST(Editor_Transactions)
{
    Example ex;
    auto& s = ex.session;
    auto game = *s.open(ex.project.game);
    const auto before = game->text;
    const std::string room = "Rooms/Café.room.json";
    REQUIRE(s.create(room, initialSource(Kind::Room, "cafe"), true));
    CHECK(s.index().at(room).registered);
    REQUIRE(s.undo());
    CHECK(!s.index().contains(room));
    CHECK(game->text == before);
    REQUIRE(s.redo());
    REQUIRE(s.enrol(room, false));
    CHECK(!s.index().at(room).reachable);
    REQUIRE(s.enrol(room, true));
    CHECK(!s.enrol(room, true));
    REQUIRE(s.duplicate(room, "Other.room.json", "other"));
    CHECK(!s.duplicate(room, "Bad.room.json", "cafe"));
    auto open = *s.open(room);
    CHECK(!s.erase(room));
    CHECK(!s.erase(ex.project.game, true));
    CHECK(!s.move("Rooms", "Rooms/More"));
    CHECK(!s.move("Rooms", "../Elsewhere"));
    CHECK(!s.folder("AUX"));
    REQUIRE(s.folder("Maps"));
    REQUIRE(s.move("Rooms", "Maps/rooms"));
    CHECK(open->path == "Maps/rooms/Café.room.json");
    CHECK(game->text.find("Maps/rooms/Start.room.json") != std::string::npos);
    REQUIRE(s.undo());
    CHECK(open->path == room);
    REQUIRE(s.move("Rooms", "ROOMS"));
    REQUIRE(s.undo());
    s.failStep = [](std::size_t n) { return n == 3; };
    const auto baseline = game->text;
    CHECK(!s.move("Rooms", "Interior"));
    CHECK(get(s.absolute(ex.project.game)) == baseline);
    CHECK(fs::fileInfo(s.absolute(room)));
    CHECK(!fs::fileInfo(s.absolute("Interior")));
    s.failStep = {};
    REQUIRE(s.erase("Rooms", true));
    CHECK(open->missing);
    REQUIRE(s.undo());
    CHECK(!open->missing);
    REQUIRE(s.redo());
    REQUIRE(s.undo());
    REQUIRE(s.move(room, "New.room.json"));
    put(s.absolute("New.room.json"), "{}");
    CHECK(!s.undo());
    CHECK(get(s.absolute("New.room.json")) == "{}");
    CHECK(!fs::fileInfo(s.absolute(room)));
}

SCHUIMM_TEST(Editor_ImportAndReferences)
{
    Example ex;
    auto& s = ex.session;
    auto file = path::join(ex.base, "Image.png");
    put(file, "broken png");
    const auto external = temporary();
    REQUIRE(fs::createDirectory(path::join(external, "Nested")));
    put(path::join(external, "Nested/Start.sch"), "func ready():");
    REQUIRE(s.import({{external, "Source"}}));
    CHECK(s.index().contains("Source/Nested/Start.sch"));
    REQUIRE(s.undo());
    CHECK(!s.index().contains("Source"));
    REQUIRE(s.redo());
    REQUIRE(s.folder("Images"));
    REQUIRE(s.import({{file,"Images/Hero.png"}, {file,"Images/Two.png"}}));
    CHECK(!s.import({{file,"Images/Hero.png"}}));
    REQUIRE(s.undo());
    REQUIRE(s.redo());
    const std::string item = "Hero.item.json";
    REQUIRE(s.create(item, R"({"id":"hero","version":1,"name":"Images/Hero.png","sprite":"Images/Hero.png"})"));
    auto doc = *s.open(item);
    REQUIRE(s.edit(item, "{"));
    CHECK(!s.move("Images", "Art"));
    REQUIRE(s.undo());
    REQUIRE(s.move("Images", "Art"));
    CHECK(doc->text.find(R"("name":"Images/Hero.png")") != std::string::npos);
    CHECK(doc->text.find(R"("sprite":"Art/Hero.png")") != std::string::npos);
    CHECK(!within("Images/ActorBackup/x", "Images/Actor"));
    CHECK(analyse("a.actor.json", R"({"animations":{"idle":{"any":{"clip":"x.clip.json"}}}})").references.empty());
    CHECK(analyse("a.clip.json", R"({"tracks":[{"property":"sprite","keyframes":[{"value":{"image":"a.png"}}]}]})").references.size() == 1);
    REQUIRE(s.edit(item, R"({"sprite":"Art/Two.png"})"));
    CHECK(!s.move("Art/Two.png", "Other.png"));
}

SCHUIMM_TEST(Editor_ExternalChangesAndRecovery)
{
    Example ex;
    auto& s = ex.session;
    auto doc = *s.open(start);
    auto game = *s.open(ex.project.game);
    put(s.absolute(start), "{\"version\":1}");
    REQUIRE(s.refresh());
    CHECK(doc->text == "{\"version\":1}");
    REQUIRE(s.edit(start, "{broken"));
    REQUIRE(s.edit(ex.project.game, game->text + "\n"));
    REQUIRE(s.checkpoint());
    put(s.absolute(start), "{\"external\":true}");
    CHECK(!s.saveAll());
    CHECK(!game->modified());
    CHECK(doc->conflict && doc->modified());
    auto records = s.recoveries();
    REQUIRE(records && records->size() == 1);
    Session second(ex.project, path::join(ex.base, "Recovery"));
    REQUIRE(second.refresh());
    REQUIRE(second.recover(records->front()));
    CHECK(second.documents().at(start)->conflict);
    CHECK(get(s.absolute(start)) == "{\"external\":true}");
    REQUIRE(s.resolve(start, true));
    CHECK(get(s.absolute(start)) == "{\"external\":true}");
    REQUIRE(s.save(start));
    CHECK(s.recoveries()->empty());
    REQUIRE(fs::remove(s.absolute(start)));
    REQUIRE(s.refresh());
    CHECK(doc->missing);
    REQUIRE(s.edit(start, "unfinished"));
    REQUIRE(s.checkpoint());
    CHECK(!s.save(start));
    CHECK(!fs::fileInfo(s.absolute(start)));
    Session third(ex.project, path::join(ex.base, "Recovery"));
    REQUIRE(third.refresh());
    REQUIRE(third.recover(s.recoveries()->front()));
    CHECK(third.documents().at(start)->missing);
    put(s.recoveries()->front().record, "{");
    CHECK(s.recoveries()->front().path.empty());
}

SCHUIMM_TEST(Editor_Reconciliation)
{
    Example ex;
    auto& s = ex.session;
    const auto disk = get(ex.project.gameFile());
    REQUIRE(fs::rename(s.absolute("Rooms"), s.absolute("Scenes")));
    REQUIRE(s.refresh(true, {{"Rooms","Scenes",true}}));
    CHECK(!s.moves().empty());
    CHECK(get(ex.project.gameFile()) == disk);
    REQUIRE(s.move("Rooms","Scenes",true));
    REQUIRE(s.undo());
    CHECK(get(ex.project.gameFile()) == disk);
    CHECK(fs::fileInfo(s.absolute("Scenes/Start.room.json")));
    REQUIRE(s.redo());
    REQUIRE(fs::createDirectory(s.absolute("Build")));
    put(s.absolute("Build/generated.room.json"), "{}");
    put(s.absolute("Outside.schb"), "ignored");
    put(s.absolute("Broken.item.json"), R"({"version":1,"sprite":"scenes/Start.room.json"})");
#ifndef _WIN32
    REQUIRE(::symlink(ex.project.assetRoot().c_str(), s.absolute("Cycle").c_str()) == 0);
    CHECK(!s.create("Cycle/Escape.sch", "x"));
#endif
    REQUIRE(s.refresh());
    CHECK(!s.index().contains("Cycle"));
    CHECK(!s.index().contains("Build/generated.room.json"));
    CHECK(!s.index().contains("Outside.schb"));
    CHECK(std::ranges::any_of(s.problems(), [](const auto& p) { return p.message.starts_with("Incorrect case"); }));
    put(ex.project.descriptor, "{}");
    CHECK(!s.refresh());
    CHECK(!s.folder("Forbidden"));
}

SCHUIMM_TEST(Editor_RootProjectAndInterruption)
{
    const auto base = temporary();
    const auto game = path::join(base, "Demo.game.json");
    put(game, R"({"version":1,"id":"game","program":"Scripts/Game.schb","rooms":["Old.room.json"]})");
    put(path::join(base, "Old.room.json"), R"({"version":1,"id":"room","size":{"width":320,"height":200},"script":"Room.sch"})");
    put(path::join(base, "Room.sch"), "");
    auto project = associateGame(path::join(base, "Demo.schuimm-project.json"), ".", "Demo.game.json");
    REQUIRE(project);
    Session s(*project);
    REQUIRE(s.refresh());
    CHECK(s.index().size() == 3);
    CHECK(s.index().at("Old.room.json").kind == Kind::Room);
    REQUIRE(s.move("Room.sch", "Script.sch"));
    CHECK(s.source("Old.room.json").find("Script.sch") != std::string::npos);
    CHECK(!s.move("Demo.game.json", "Moved.game.json"));
    CHECK(!s.erase("Demo.schuimm-project.json", true));
    auto original = get(game);
    s.failStep = [&](std::size_t n) {
        if (n != 3) return false;
        put(game, "new external file"); // The pending rollback cannot overwrite this.
        return true;
    };
    CHECK(!s.move("Old.room.json", "New.room.json"));
    CHECK(get(game) == "new external file");
    Session reopen(*project);
    CHECK(!reopen.refresh());
    bool preserved = false;
    auto stores = fs::listDirectory(path::join(base, ".schuimm"));
    REQUIRE(stores);
    for (const auto& entry : *stores) {
        auto folder = path::join(path::join(base, ".schuimm"), entry.name);
        auto files = fs::listDirectory(folder);
        REQUIRE(files);
        for (const auto& f : *files)
            if (get(path::join(folder, f.name)) == original) preserved = true;
    }
    CHECK(preserved);
}

SCHUIMM_TEST(Editor_Fingerprint)
{
    Example ex;
    auto& s = ex.session;
    auto doc = *s.open(start);
    const auto game = get(ex.project.gameFile());
    put(s.absolute("Copy.room.json"), doc->text);
    REQUIRE(fs::remove(s.absolute(start)));
    REQUIRE(s.refresh());
    REQUIRE(s.moves().size() == 1);
    CHECK(!s.moves().front().reliable);
    CHECK(s.moves().front().to == "Copy.room.json");
    CHECK(get(ex.project.gameFile()) == game);
    CHECK(!s.save(start));
    CHECK(!s.close(start, false));
    CHECK(doc->missing && !doc->modified());
    REQUIRE(s.move(start, "Copy.room.json", true));
    CHECK(!doc->missing);
    CHECK(get(ex.project.gameFile()) != game);
}

SCHUIMM_TEST(Editor_AmbiguousMove)
{
    Example ex;
    auto& s = ex.session;
    const auto original = get(s.absolute(start));
    auto doc = *s.open(start);
    REQUIRE(s.edit(start, original + "\n"));
    put(s.absolute("Copy.room.json"), original);
    put(s.absolute("Other.room.json"), original);
    REQUIRE(fs::remove(s.absolute(start)));
    REQUIRE(s.refresh());
    REQUIRE(!s.moves().empty());
    CHECK(s.moves().front().to.empty());
    CHECK(doc->modified() && doc->missing);
    REQUIRE(s.checkpoint());
    REQUIRE(s.move(start, "Other.room.json", true));
    auto copies = s.recoveries();
    REQUIRE(copies && copies->size() == 1);
    CHECK(copies->front().path == doc->path);
    CHECK(copies->front().text == doc->text);
    CHECK(doc->path == "Other.room.json");
    CHECK(doc->modified() && !doc->missing);
    CHECK(get(s.absolute(doc->path)) == original);
    REQUIRE(s.undo());
    CHECK(doc->path == "Other.room.json");
    CHECK(fs::fileInfo(s.absolute(doc->path)));
    REQUIRE(s.undo());
    CHECK(doc->text == original);
    REQUIRE(s.redo());
    REQUIRE(s.redo());
    CHECK(doc->modified() && !doc->missing);
}

SCHUIMM_TEST(Editor_ProtectedExternalChange)
{
    Example ex;
    auto& s = ex.session;
    REQUIRE(s.create("Future.actor.json", R"({"version":77})"));
    CHECK(!s.move(start, "Test.room.json"));
    REQUIRE(s.erase("Future.actor.json", true));
    auto d = *s.open(start);
    REQUIRE(s.edit(start, d->text + "\n"));
    auto other = loadProject(path::join(ex.base, "Missing.schuimm-project.json"));
    CHECK(!other);
    CHECK(d->modified());
    CHECK(!s.move(start, "Other.room.json"));
    put(s.absolute("Rooms/External.sch"), "external");
    CHECK(!s.erase("Rooms", true));
    CHECK(get(s.absolute("Rooms/External.sch")) == "external");
    REQUIRE(s.save(start));
    REQUIRE(s.refresh());
    REQUIRE(s.erase("Rooms", true));
    REQUIRE(s.undo());
    CHECK(get(s.absolute("Rooms/External.sch")) == "external");
}

SCHUIMM_TEST(Editor_SchemaPositions)
{
    using Pair = std::pair<const char*, const char*>;
    for (const auto& [file, text] : std::initializer_list<Pair>{
        {"a.game.json", R"({"export":{"icon":"a.png"}})"},
        {"a.room.json", R"({"objects":[{"animation_resources":{"run":"a.anim.json"}}]})"},
        {"a.interface.json", R"({"layers":[{"sprite":"a.png"}]})"},
        {"a.item.json", R"({"script":"Item.sch"})"},
        {"a.actor.json", R"({"animation_resources":{"idle":"a.anim.json"}})"},
        {"a.sprites.json", R"({"pages":{"p":"a.png"}})"},
        {"a.anim.json", R"({"clips":{"idle":{"frames":[{"image":"a.png"}]}}})"},
        {"a.rig.json", R"({"nodes":[{"sprite":{"image":"a.png"}}]})"},
        {"a.clip.json", R"({"spritesheets":{"p":"a.sprites.json"}})"}})
        CHECK(analyse(file, text).references.size() == 1);
    auto rigged = analyse("a.actor.json", R"({"rig":"a.rig.json","animations":{"idle":{"east":{"clip":"a.clip.json"}}}})");
    CHECK(rigged.references.size() == 2);
    CHECK(analyse("a.game.json", R"({"program":"Game.schb","speech":{"font":"file.ttf"}})").references.empty());
}


SCHUIMM_TEST(Editor_IndependentRecovery)
{
    Example ex;
    auto& first = ex.session;
    const auto game = ex.project.game;
    REQUIRE(first.open(game));
    REQUIRE(first.edit(game, "deferred"));
    REQUIRE(first.checkpoint());
    Session next(ex.project, path::join(ex.base, "Recovery"));
    REQUIRE(next.refresh());
    const auto old = next.recoveries(true)->front();
    const auto original = get(next.absolute(game));
    auto active = *next.open(game);
    REQUIRE(next.edit(game, "current"));
    put(next.absolute("Z.item.json"), "{}");
    REQUIRE(next.refresh());
    for (const auto& file : {start, std::string("Z.item.json")}) {
        REQUIRE(next.open(file));
        REQUIRE(next.edit(file, file));
    }
    REQUIRE(next.checkpoint());
    REQUIRE(next.recoveries()->size() == 4);
    REQUIRE(next.recoveries(true)->size() == 1);
    CHECK(!next.recover(old));
    CHECK(active->text == "current");
    REQUIRE(next.recover(old, true));
    CHECK(active == next.documents().at(game));
    CHECK(active->text == "deferred");
    auto deferred = *next.recoveries(true);
    REQUIRE(deferred.size() == 1);
    CHECK(deferred.front().text == "current");
    CHECK(!next.discardRecovery(old));
    REQUIRE(next.discardRecovery(deferred.front()));
    CHECK(next.recoveries(true)->empty());
    CHECK(get(next.absolute(game)) == original);

    // Block the first checkpoint target with a directory. Later files must
    // still get their newer buffers, including when a record cannot be read.
    REQUIRE(game < start);
    REQUIRE(fs::remove(old.record));
    REQUIRE(fs::createDirectory(old.record));
    REQUIRE(next.edit(game, "blocked"));
    REQUIRE(next.edit(start, "second"));
    REQUIRE(next.edit("Z.item.json", "third"));
    CHECK(!next.checkpoint());
    auto copies = *next.recoveries();
    CHECK(std::ranges::any_of(copies, [](const auto& r) { return r.path == start && r.text == "second"; }));
    CHECK(std::ranges::any_of(copies, [](const auto& r) { return r.path == "Z.item.json" && r.text == "third"; }));
}

SCHUIMM_TEST(Editor_RelocatedConflict)
{
    Example ex;
    auto& s = ex.session;
    auto doc = *s.open(start);
    const auto game = get(ex.project.gameFile());
    const auto original = doc->text;
    const std::string target = "Moved.room.json";
    REQUIRE(s.edit(start, original + "\n"));
    REQUIRE(s.checkpoint());
    REQUIRE(fs::rename(s.absolute(start), s.absolute(target)));
    put(s.absolute(target), original + " ");
    REQUIRE(s.refresh(true, {{start, target, true}}));
    REQUIRE(s.confirmRelocation(start, target));
    CHECK(s.documents().at(target) == doc);
    CHECK(doc->conflict && doc->modified() && !doc->missing);
    CHECK(doc->text == original + "\n");
    CHECK(doc->baseline == original);
    CHECK(!s.save(target));
    CHECK(!s.move(start, target, true));
    CHECK(get(ex.project.gameFile()) == game);
    CHECK(get(s.absolute(target)) == original + " ");
    auto copies = *s.recoveries();
    REQUIRE(copies.size() == 1);
    CHECK(copies.front().path == target && copies.front().text == doc->text);
    REQUIRE(s.resolve(target, true));
    REQUIRE(s.save(target));
    REQUIRE(s.move(start, target, true));
    CHECK(get(s.absolute(target)) == original + "\n");
    CHECK(get(ex.project.gameFile()).find(target) != std::string::npos);
    REQUIRE(s.undo());
    CHECK(doc->path == target && get(ex.project.gameFile()) == game);

    REQUIRE(fs::rename(s.absolute(target), s.absolute(start)));
    put(s.absolute(start), original + "  ");
    REQUIRE(s.refresh());
    REQUIRE(s.confirmRelocation(target, start));
    CHECK(doc->text == original + "  " && !doc->conflict && !doc->modified());
}

SCHUIMM_TEST(Editor_StrictNamesAndDiagnosticPointers)
{
    Example ex;
    auto& s = ex.session;
    for (int i = 0; i <= static_cast<int>(Kind::Clip); ++i) {
        const auto kind = static_cast<Kind>(i);
        CHECK(classify("Assets/Test" + suffix(kind)) == kind);
        CHECK(classify("Assets/" + suffix(kind)) == Kind::Other);
    }
    CHECK(classify("Test.ROOM.json") == Kind::Other);
    put(s.absolute("Generic.json"), get(s.absolute(start)));
    put(ex.project.gameFile(), R"({"version":1,"id":"game","program":"Scripts/Game.schb","rooms":["Generic.json"]})");
    REQUIRE(s.refresh());
    CHECK(s.index().at("Generic.json").kind == Kind::Other);
    CHECK(!s.index().at("Generic.json").registered);
    CHECK(!s.enrol("Generic.json", true));
    CHECK(std::ranges::any_of(s.problems(), [](const auto& p) {
        return p.pointer == "/rooms/0" && p.message.find(".room.json") != std::string::npos;
    }));
    REQUIRE(s.open(start));
    REQUIRE(s.edit(start, R"({"version":1,"id":"start","size":{"width":320,"height":200},
        "objects":[{"id":"a","position":[0,0]},{"id":"b","position":[0,0]},{"id":"c","position":false}]})"));
    s.validate();
    CHECK(std::ranges::any_of(s.problems(), [](const auto& p) {
        return p.path == start && p.pointer == "/objects/2/position";
    }));
    REQUIRE(s.edit(start, R"({"version":1,"extra.a/b~c":true})"));
    s.validate();
    CHECK(std::ranges::any_of(s.problems(), [](const auto& p) {
        return p.path == start && p.pointer == "/extra.a~1b~0c";
    }));
}
