#include "Editor/Definitions.h"
#include "Editor/Geometry.h"
#include "Editor/InterfacePreview.h"
#include "Editor/Composition.h"
#include "Editor/Visual.h"
#include "TestFramework.h"
#include "Editor/Resources.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"

#include <chrono>
#include <thread>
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

SCHUIMM_TEST(Editor_ScriptDocuments)
{
    Example ex;
    auto& s = ex.session;
    const std::string file = "Scripts/Game.sch";
    auto doc = *s.open(file);
    CHECK(*s.open(file) == doc);
    auto room = *s.open(start);
    const auto unchanged = fs::fileStamp(s.absolute(file));
    REQUIRE(s.save(file));
    CHECK(*fs::fileStamp(s.absolute(file)) == *unchanged);
    const std::string invalid = "func café(:\r\n\tprint(\"半";
    REQUIRE(s.edit(file, invalid));
    REQUIRE(s.edit(start, room->text + " "));
    REQUIRE(s.checkpoint());
    CHECK(s.recoveries()->size() == 2);
    Session next(ex.project, path::join(ex.base, "Recovery"));
    REQUIRE(next.refresh());
    auto copies = *next.recoveries(true);
    for (const auto& copy : copies) {
        if (copy.path == file) REQUIRE(next.recover(copy));
    }
    CHECK(next.source(file) == invalid);
    CHECK(next.documents().at(file)->modified());
    CHECK(next.recoveries(true)->size() == 1);
    CHECK(!s.close(file));
    REQUIRE(s.saveAll());
    CHECK(!room->modified() && !doc->modified());
    CHECK(get(s.absolute(file)) == invalid);
    REQUIRE(s.undo());
    CHECK(room->modified() && !doc->modified());
    REQUIRE(s.undo());
    CHECK(doc->modified());
    REQUIRE(s.redo());
    CHECK(!doc->modified() && doc->text == invalid);
    REQUIRE(s.close(file));
    CHECK(room->modified());
}

SCHUIMM_TEST(Editor_ScriptRelocation)
{
    Example ex;
    auto& s = ex.session;
    const std::string name = "Scripts/Game.sch", moved = "Scripts/Été game.sch", other = "Other.sch";
    auto doc = *s.open(name);
    const auto disk = doc->text;
    REQUIRE(s.edit(name, disk + "# unsaved"));
    REQUIRE(s.checkpoint());
    REQUIRE(s.move(name, moved));
    CHECK(doc == *s.open(moved));
    CHECK(doc->modified() && doc->text == disk + "# unsaved");
    CHECK(get(s.absolute(moved)) == disk);
    CHECK(get(ex.project.gameFile()).find(moved) != std::string::npos);
    REQUIRE(s.undo());
    CHECK(doc->path == name && doc->modified());
    REQUIRE(s.undo());
    CHECK(doc->text == disk);
    REQUIRE(s.redo());
    REQUIRE(s.redo());
    REQUIRE(fs::rename(s.absolute(moved), s.absolute(other)));
    put(s.absolute(other), "# changed");
    REQUIRE(s.refresh());
    CHECK(doc->missing && !s.save(moved));
    REQUIRE(s.confirmRelocation(moved, other));
    CHECK(doc->path == other && doc->modified() && doc->conflict);
    CHECK(!s.save(other));
    CHECK(!s.move(moved, other, true));
    CHECK(get(s.absolute(other)) == "# changed");
    REQUIRE(s.resolve(other, false));
    CHECK(doc->text == "# changed" && !doc->modified());
    REQUIRE(s.move(moved, other, true));
    put(s.absolute(other), "func fresh():\n\tpass\n");
    REQUIRE(s.refresh());
    CHECK(doc->script.outline.size() == 1 && doc->script.outline.front().name == "fresh");
    REQUIRE(fs::remove(s.absolute(other)));
    REQUIRE(s.refresh());
    CHECK(doc->missing && !s.close(other));
}

SCHUIMM_TEST(Editor_ScriptAnalysis)
{
    const std::string code =
        "# object fake:\r\nvar x: string = \"# func no():\"\r\n"
        "enum State:\n\tON\n\tOFF\nfunc begin():\n\tif True:\n\t\tspawn other(2.5)\n"
        "room:\n\tvar y: int = 0\n\tfunc ready():\n\t\tpass\n"
        "actor:\n\tfunc enter():\n\t\tpass\nitem:\n\tfunc use():\n\t\tpass\n"
        "interface:\n\tfunc init():\n\t\tpass\nobject lamp:\n\tfunc click():\n\t\tpass\nfunc partial(";
    auto info = inspectScript("Test.sch", code);
    CHECK(nextIndent("\tif True: # comment") == "\t\t");
    CHECK(nextIndent("\tprint(\"#:\")") == "\t");
    REQUIRE(info.outline.size() == 17);
    CHECK(info.outline[0].name == "x" && info.outline[0].line == 2);
    CHECK(info.outline[2].parent == 1 && info.outline[2].name == "ON");
    CHECK(info.outline[6].parent == 5 && info.outline[7].kind == "handler");
    CHECK(info.outline.back().name == "partial");
    CHECK(info.folds[5].header && info.folds[6].header && info.folds[7].level == 2);
    for (const auto& symbol : info.outline)
        CHECK(code.substr(static_cast<std::size_t>(symbol.offset), symbol.name.size()) == symbol.name);
    for (const auto ink : {Ink::Keyword, Ink::Literal, Ink::Number, Ink::Declaration, Ink::Comment, Ink::String, Ink::Type})
        CHECK(std::ranges::any_of(info.spans, [ink](const auto& span) { return span.ink == ink; }));
    const auto options = suggestions(info, "");
    for (auto item : {"func", "spawn", "vec2", "Direction.NORTH_EAST", "begin", "change_room", "print"})
        CHECK(std::ranges::find(options, item) != options.end());
    CHECK(std::ranges::find(options, "def") == options.end());
    CHECK(signatures("change_room").find('\n') != std::string::npos);
    CHECK(!inspectScript("A.sch", "var name: string = 'unfinished").issues.empty());
}

SCHUIMM_TEST(Editor_ScriptReplaceAll)
{
    Example ex;
    auto& s = ex.session;
    const std::string name = "Scripts/Game.sch";
    auto doc = *s.open(name);
    REQUIRE(s.edit(name, "# 星星\r\n# 星"));
    REQUIRE(s.replaceAll(name, "星", "é"));
    CHECK(doc->text == "# éé\r\n# é");
    REQUIRE(s.undo());
    CHECK(doc->text == "# 星星\r\n# 星");
    REQUIRE(s.edit(name, std::string(4096, 'a')));
    CHECK(!s.replaceAll(name, "a", std::string(4096, 'b')));
    CHECK(doc->text == std::string(4096, 'a'));
    REQUIRE(s.undo());
    CHECK(doc->text == "# 星星\r\n# 星");
}

SCHUIMM_TEST(Editor_ScriptSearchAndDiagnostics)
{
    Example ex;
    auto& s = ex.session;
    const std::string name = "Scripts/Game.sch";
    const std::string source = "# 🌙\r\n\tprint(\"星 café CAFÉ cafe Cafeteria\")";
    put(s.absolute("closed.sch"), "# Cafe");
    REQUIRE(fs::createDirectory(s.absolute("Build")));
    put(s.absolute("Build/generated.sch"), "cafe");
    REQUIRE(s.refresh());
    auto doc = *s.open(name);
    REQUIRE(s.edit(name, source));
    auto room = *s.open(start);
    REQUIRE(s.edit(start, "{\"label\":\"CAFE\"}"));
    CHECK(s.search("cafe", false, false).size() == 4);
    CHECK(s.search("cafe", false, true).size() == 3);
    CHECK(s.search("cafe", true, true).size() == 1);
    CHECK(s.search("cafe", false, false, [] { return true; }).empty());
    auto matches = s.search("星", true, false);
    REQUIRE(matches.size() == 1);
    auto issue = matches.front();
    CHECK(issue.line == 2 && issue.length == 3);
    CHECK(sourceOffset(source, issue) == source.find("星"));
    ++issue.column;
    CHECK(!sourceOffset(source, issue));
    issue.column = 0;
    CHECK(!sourceOffset(source, issue));
    issue = matches.front();
    issue.line = 100;
    CHECK(!sourceOffset(source, issue));
    issue = matches.front();
    issue.severity = Severity::Warning;
    issue.message = "Synthetic warning";
    auto unsafe = issue;
    unsafe.path = "../Outside.sch";
    s.setCompilerProblems(1, {issue, unsafe});
    s.validate();
    const auto compiler = [](const auto& p) { return p.origin == Origin::Compiler; };
    CHECK(std::ranges::count_if(s.problems(), compiler) == 2);
    REQUIRE(s.edit(name, "var broken: string = '"));
    s.validateScripts();
    CHECK(!sourceOffset(doc->text, issue));
    REQUIRE(std::ranges::count_if(s.problems(), compiler) == 1);
    CHECK(std::ranges::find_if(s.problems(), compiler)->path == unsafe.path);
    CHECK(std::ranges::any_of(s.problems(), [](const auto& p) { return p.origin == Origin::Lexer; }));
    CHECK(std::ranges::any_of(s.problems(), [](const auto& p) { return p.origin == Origin::Resource; }));
    CHECK(room->modified());
}

SCHUIMM_TEST(Editor_SavedScriptMoveHistory)
{
    Example ex;
    auto& s = ex.session;
    const std::string original = "Scripts/Game.sch", moved = "Scripts/Main.sch";
    auto doc = *s.open(original);
    const auto initial = doc->text;
    REQUIRE(s.edit(original, "# mine"));
    REQUIRE(s.move(original, moved));
    REQUIRE(s.save(moved));
    REQUIRE(s.undo());
    CHECK(doc->path == original && !doc->modified());
    CHECK(get(s.absolute(original)) == "# mine");
    CHECK(get(ex.project.gameFile()).contains(original));
    REQUIRE(s.undo());
    CHECK(doc->text == initial && doc->modified());
    REQUIRE(s.save(original));
    REQUIRE(s.redo());
    REQUIRE(s.redo());
    CHECK(doc->path == moved && doc->modified() && get(s.absolute(moved)) == initial);
    REQUIRE(s.saveAll());
    put(s.absolute(moved), "# external");
    CHECK(!s.undo());
    CHECK(get(s.absolute(moved)) == "# external");
    CHECK(get(ex.project.gameFile()).contains(moved));
}

SCHUIMM_TEST(Editor_DiscardMovedScriptHistory)
{
    Example ex;
    auto& s = ex.session;
    const std::string original = "Scripts/Game.sch", moved = "Scripts/Main.sch";
    auto room = *s.open(start);
    REQUIRE(s.edit(start, room->text + "\n"));
    auto doc = *s.open(original);
    REQUIRE(s.edit(original, "# first"));
    REQUIRE(s.move(original, moved));
    REQUIRE(s.edit(moved, "# next"));
    REQUIRE(s.undo());
    REQUIRE(s.close(moved, true));
    CHECK(s.historyLabel(true).empty());
    REQUIRE(s.undo());
    REQUIRE(s.undo());
    CHECK(!room->modified() && s.historyLabel(false).empty());
    REQUIRE(s.redo());
    REQUIRE(s.redo());
    CHECK((*s.open(moved))->text == doc->baseline);
}

SCHUIMM_TEST(Editor_SavedScriptFolderHistory)
{
    Example ex;
    auto& s = ex.session;
    put(s.absolute("Scripts/Other.sch"), "# other");
    REQUIRE(s.refresh());
    REQUIRE(s.open("Scripts/Game.sch"));
    REQUIRE(s.edit("Scripts/Game.sch", "# saved"));
    REQUIRE(s.move("Scripts", "Source"));
    REQUIRE(s.move("Source/Game.sch", "Source/Main.sch"));
    put(s.absolute("Source/Other.sch"), "# external");
    REQUIRE(s.save("Source/Main.sch"));
    REQUIRE(s.undo());
    CHECK(!s.undo());
    CHECK(get(s.absolute("Source/Other.sch")) == "# external");
    put(s.absolute("Source/Other.sch"), "# other");
    REQUIRE(s.undo());
    CHECK(get(s.absolute("Scripts/Game.sch")) == "# saved");
}

SCHUIMM_TEST(Editor_BuildProblems)
{
    Example ex;
    auto& s = ex.session;
    const std::string name = "Scripts/Game.sch";
    auto doc = *s.open(name);
    REQUIRE(s.edit(name, std::string(256 * 1024 + 1, ' ')));
    s.validateScripts();
    CHECK(s.severity(name) == Severity::Info && !s.needsSaveConfirmation(*doc));
    Problem script{name, "Unknown revision", {}, 1, 1};
    script.severity = Severity::Warning;
    Problem room{start, "Check width", "/size/width"};
    room.revision = sourceRevision(s.source(start));
    put(s.absolute("Image.png"), "data");
    REQUIRE(s.refresh());
    s.setCompilerProblems(5, {script, room, {"Image.png", "Invalid media", {}},
                              {"Missing.actor.json", "File missing", {}}, {{}, "Build failed", {}}});
    s.setCompilerProblems(4, {});
    s.validate();
    const auto compiler = [](const auto& p) { return p.origin == Origin::Compiler; };
    REQUIRE(std::ranges::count_if(s.problems(), compiler) == 5);
    for (const auto& p : s.problems()) {
        if (!compiler(p)) continue;
        CHECK(p.build == 5);
        if (p.path == name) CHECK(!p.revision && !sourceOffset(doc->text, p));
        if (p.path == start) CHECK(p.pointer == room.pointer && p.revision == room.revision);
    }
    CHECK(s.severity(name) == Severity::Warning && !s.needsSaveConfirmation(*doc));
    REQUIRE(s.open(start));
    REQUIRE(s.edit(start, s.source(start) + "\n"));
    CHECK(std::ranges::count_if(s.problems(), compiler) == 4);
    script.severity = Severity::Error;
    script.revision = sourceRevision(doc->text);
    s.setCompilerProblems(6, {script});
    CHECK(s.needsSaveConfirmation(*doc));
    REQUIRE(s.edit(name, "# changed"));
    s.setCompilerProblems(7, {script});
    CHECK(std::ranges::none_of(s.problems(), compiler));
    CHECK(!s.needsSaveConfirmation(*doc));
}

SCHUIMM_TEST(Editor_BackgroundInventory)
{
    Example example;
    auto& session = example.session;
    auto opened = session.open(start);
    REQUIRE(opened);
    auto finish = [&] {
        const auto limit = std::chrono::steady_clock::now()+std::chrono::seconds(10);
        while (session.scanning() && std::chrono::steady_clock::now()<limit) {
            REQUIRE(session.pollScan());
            std::this_thread::yield();
        }
        REQUIRE(!session.scanning());
    };
    const auto original = (*opened)->text;
    REQUIRE(session.startScan(true));
    CHECK(!session.startScan(false));
    REQUIRE(session.edit(start,original+" "));
    put(session.absolute(start),original+"\n");
    finish();
    CHECK((*opened)->text == original+" " && !(*opened)->conflict);
    REQUIRE(session.startScan(false,{start}));
    finish();
    CHECK((*opened)->conflict && (*opened)->text == original+" ");
    put(session.absolute(start),original);
    REQUIRE(session.startScan(true));
    session.cancelScan();
    finish();
    CHECK((*opened)->conflict);
    REQUIRE(session.startScan(true));
    finish();
    CHECK(!(*opened)->conflict && (*opened)->modified());
    {
        Example closing;
        REQUIRE(closing.session.startScan(true));
    }
    Example replacement;
    CHECK(!replacement.session.scanning());
}

#ifndef _WIN32
#include "Platform/FileSystem/Transfer.h"
SCHUIMM_TEST(Editor_ExclusiveCopyFallback)
{
    struct Reset { ~Reset() { fs::simulateUnsupportedRename(false); } } reset;
    fs::simulateUnsupportedRename(true);
    Example example;
    auto& session = example.session;
    const auto source = session.absolute(start);
    const auto bytes = get(source);
    fs::AtomicWriteOptions options;
    options.createOnly = true;
    auto copied = fs::writeFileAtomically(path::join(example.base,"exclusive"),{},options);
    REQUIRE(copied && !copied->atomic);
    CHECK(!fs::writeFileAtomically(source,{},options));
    CHECK(get(source)==bytes);
    REQUIRE(session.refresh());
    auto moved = session.move("Rooms","Scenes");
    if (!moved) std::fprintf(stderr,"Move: %s\n",moved.error().message.c_str());
    REQUIRE(moved);
    REQUIRE(session.undo());
    CHECK(get(source)==bytes);
    auto target = session.absolute("occupied");
    put(target,"keep");
    CHECK(!fs::rename(source,target));
    CHECK(get(source)==bytes && get(target)=="keep");
    REQUIRE(fs::remove(target));
    REQUIRE(::symlink(source.c_str(),target.c_str())==0);
    CHECK(!fs::rename(source,target));
    CHECK(get(source)==bytes);
    REQUIRE(::unlink(target.c_str())==0);
}
#endif

SCHUIMM_TEST(Editor_VisualTransaction)
{
    using namespace visual;
    Example e;
    auto& s = e.session;
    auto doc = *s.open(start);
    const std::string first = R"({"id":"one","sprite":"missing.png","position":[2,3]})";
    const std::string second = R"({"id":"two","sprite":"lost.png","position":[6,7]})";
    const auto source = [](std::string items) {
        return "{ \"version\":1, \"size\":{\"width\":320,\"height\":180}, \"unknown\" : [ 9 ], \"objects\":[" + items + "] }\n";
    };
    const auto original = source(first + "," + second);
    REQUIRE(s.edit(start,original));
    REQUIRE(s.save(start));
    auto scene = readRoom(s,start);
    REQUIRE(scene.elements.size() == 2);
    CHECK(scene.elements[0].placeholder && scene.elements[0].capabilities.any());
    Selection selection;
    selection.selected = {"/objects/0","/objects/1"};
    Gesture gesture;
    REQUIRE(gesture.begin(doc,scene,selection));
    gesture.move({10,11});
    gesture.cancel();
    CHECK(!doc->modified() && doc->text == original);
    REQUIRE(gesture.begin(doc,scene,selection));
    gesture.move({20,20});
    gesture.move({5,5},8);
    gesture.preview.at("/objects/0").flipX = true;
    REQUIRE(gesture.commit(s));
    const auto changed = doc->text;
    CHECK(changed.contains("\"unknown\" : [ 9 ]") && changed.ends_with("] }\n"));
    auto moved = readRoom(s,start);
    CHECK((moved.elements[0].placement.position == Vec2{8,8}));
    CHECK((moved.elements[1].placement.position == Vec2{12,12}));
    CHECK(moved.elements[0].placement.flipX);
    REQUIRE(s.checkpoint());
    REQUIRE(s.undo());
    CHECK(doc->text == original && !doc->modified());
    REQUIRE(s.redo());
    CHECK(doc->text == changed);
    REQUIRE(s.undo());
    REQUIRE(gesture.begin(doc,scene,selection));
    gesture.move({1,1});
    REQUIRE(s.edit(start,source(second + "," + first)));
    CHECK(!gesture.commit(s));
    CHECK(doc->text == source(second + "," + first));
    selection.selected = selection.locked = {"/objects/0"};
    auto next = readRoom(s,start);
    selection.reconcile(scene,next);
    CHECK(selection.selected.contains("/objects/1"));
    CHECK(!gesture.begin(doc,next,selection));
    selection.locked.clear();
    auto rename = first;
    rename.replace(rename.find("one"),3,"other");
    REQUIRE(s.edit(start,source(second + "," + rename)));
    scene = readRoom(s,start);
    selection.reconcile(next,scene);
    CHECK(selection.selected.contains("/objects/1"));
    REQUIRE(s.edit(start,source(first + "," + second + "," + rename)));
    next = readRoom(s,start);
    selection.reconcile(scene,next);
    CHECK(selection.selected.contains("/objects/2"));
    REQUIRE(s.edit(start,source(second)));
    selection.reconcile(next,readRoom(s,start));
    CHECK(selection.selected.empty());
    REQUIRE(s.edit(start,source(R"({"position":[1e90,0],"sprite":"a.png"},)" + second)));
    scene = readRoom(s,start);
    REQUIRE(scene.elements.size() == 2);
    CHECK(!scene.elements[0].capabilities.any() && scene.elements[1].capabilities.any());
    REQUIRE(s.edit(start,source(R"({"position":[0,0],"sprite":"a.png","default_animation":"walk"},)" + second)));
    scene = readRoom(s,start);
    REQUIRE(scene.elements.size() == 2);
    CHECK(!scene.elements.front().capabilities.any() && scene.elements.back().capabilities.any());
    REQUIRE(s.edit(start,"{"));
    CHECK(readRoom(s,start).elements.empty());
    CHECK(!gesture.begin(doc,scene,selection));
}

SCHUIMM_TEST(Editor_VisualViewport)
{
    using namespace visual;
    Viewport view;
    view.extent = {640,360};
    view.fit({320,180},0);
    CHECK(view.zoom == 2);
    Vec2 p{30,40};
    const auto anchor = view.document(p);
    view.magnify(3,p);
    CHECK(length(view.document(p) - anchor) < 0.001);
    view.pan({12,18});
    CHECK(length(view.view().apply(anchor) - Vec2{42,58}) < 0.001);
    CHECK((Viewport::snap({-9,15},8) == Vec2{-8,16}));
    Scene scene;
    for (auto key : {"a","b"}) {
        auto& e = scene.elements.emplace_back();
        e.pointer = key;
        e.capabilities.move = true;
        e.placeholder = true;
        e.placement = {{20,30},{2,3},{8,10},90,true,false};
        CHECK(e.contains({20,30}));
        CHECK(!e.contains({1000,1000}));
    }
    Selection state;
    state.pick(scene,{20,30},false,false);
    CHECK(state.selected.contains("b"));
    state.pick(scene,{20,30},false,true);
    CHECK(state.selected.contains("a"));
    state.marquee(scene,{22,32},{18,28},false);
    CHECK(state.selected.size() == 2);
    state.locked.insert("b");
    state.hidden.insert("a");
    state.pick(scene,{20,30},false,false);
    CHECK(state.selected.empty());
}

SCHUIMM_TEST(Editor_VisualPlacement)
{
    using namespace visual;
    Example e;
    auto& session = e.session;
    auto doc = *session.open(start);
    const std::string source = R"({"version":1,"id":"start","size":{"width":128,"height":96},
        "layers":[{"id":"sky","sprite":"sky.png","position":[8, 12], "scale":2}],
        "objects":[{"id":"rock","sprite":"rock.png","position":[31,4],"scale":[0,1]}]})";
    REQUIRE(session.edit(start,source));
    REQUIRE(session.save(start));
    auto scene = readRoom(session,start);
    REQUIRE(scene.elements.size() == 2);
    CHECK(!scene.elements.back().capabilities.any());
    const std::string key = "/layers/0";
    Selection selection;
    selection.selected.insert(key);
    Gesture gesture;
    REQUIRE(gesture.begin(doc,scene,selection));
    gesture.preview.at(key).scale = {1,-1};
    CHECK(!gesture.commit(session));
    CHECK(doc->text == source && !doc->modified());
    REQUIRE(gesture.begin(doc,scene,selection));
    auto& p = gesture.preview.at(key);
    p.scale = {1.5f,3};
    p.rotation = -45;
    p.pivot = {0.25f,7.5f};
    p.flipY = true;
    const auto expected = p;
    REQUIRE(gesture.commit(session));
    CHECK(doc->text.contains(R"("position":[8, 12])"));
    CHECK(doc->text.contains(R"("scale":[0,1])"));
    CHECK(readRoom(session,start).elements.front().placement == expected);
    REQUIRE(session.undo());
    CHECK(doc->text == source && !doc->modified());
    REQUIRE(gesture.begin(doc,scene,selection));
    gesture.move({2.25f,3.75f});
    REQUIRE(session.move(start,"Rooms/Moved.room.json"));
    CHECK(!gesture.commit(session));
    REQUIRE(session.undo());
    CHECK(doc->path == start && doc->text == source);
    REQUIRE(gesture.begin(doc,scene,selection));
    gesture.move({.25f,.5f});
    REQUIRE(session.close(start));
    auto reopened = *session.open(start);
    CHECK(!gesture.commit(session));
    CHECK(reopened->text == source);
}

SCHUIMM_TEST(Editor_VisualCapabilities)
{
    using namespace visual;
    Example e;
    auto& session = e.session;
    auto doc = *session.open(start);
    const std::string source = R"({"version":1,"id":"start","size":{"width":128,"height":96},
        "layers":[{"id":"sky","sprite":"sky.png","position":[8,12]}],
        "actors":[{"id":"guard","actor":"Guard.actor.json","position":[0,0]}]})";
    REQUIRE(session.edit(start,source));
    auto scene = readRoom(session,start);
    REQUIRE(scene.elements.size() == 2);
    Selection selection;
    selection.selected = {"/layers/0","/actors/0"};
    Gesture gesture;
    REQUIRE(gesture.begin(doc,scene,selection));
    CHECK(!gesture.capabilities().flip && !gesture.capabilities().pivot);
    auto forged = scene;
    forged.elements.back().capabilities.flip = true;
    REQUIRE(gesture.begin(doc,forged,selection));
    gesture.preview.at("/actors/0").flipX = true;
    CHECK(!gesture.commit(session) && doc->text == source);
    // A test adapter with custom formatting and restricted operations.
    auto& restricted = scene.elements.back();
    restricted.capabilities = {.move=true,.scale=true,.rotate=true};
    restricted.write = [](const Placement&, const Placement&) -> Result<Members> {
        return Members{{"position","[4,5]"}};
    };
    const auto common = selection.common(scene);
    CHECK(common.move && common.scale && common.rotate && !common.pivot && !common.flip);
    REQUIRE(gesture.begin(doc,scene,selection));
    gesture.move({4,5});
    gesture.preview.at("/actors/0").flipY = true;
    CHECK(!gesture.commit(session));
    CHECK(doc->text == source);
    REQUIRE(gesture.begin(doc,scene,selection));
    gesture.preview.at("/layers/0").pivot.x = 2;
    CHECK(!gesture.commit(session));
    CHECK(doc->text == source);
    REQUIRE(gesture.begin(doc,scene,selection));
    gesture.move({4,5});
    REQUIRE(gesture.commit(session));
    CHECK(doc->text.contains(R"("position":[4,5])"));
    REQUIRE(session.undo());
    CHECK(doc->text == source);
    restricted.capabilities = {.rotate=true};
    REQUIRE(gesture.begin(doc,scene,selection));
    gesture.move({1,1});
    CHECK(gesture.preview == gesture.initial());
    gesture.preview.at("/actors/0").scale.y = 2;
    CHECK(!gesture.commit(session));
    CHECK(doc->text == source);
}

SCHUIMM_TEST(Editor_RoomComposition)
{
    using namespace visual;
    using json::Json;
    Example example;
    auto& s = example.session;
    auto doc = *s.open(start);
    const std::string blank = R"({"version":1,"id":"start","size":{"width":128,"height":96},"future": {"foo": 2}})";
    REQUIRE(s.edit(start,blank));
    Selection state;
    Composition empty(s,doc,state);
    EntryData marker{"/objects",{{"id","switch_a"},{"position",{10,30}}}};
    EntryData other{"/objects",{{"id","switch_b"},{"position",{20,30}},{"interactive",false}}};
    CHECK(!empty.apply(s,Operation::Create,{marker,marker}));
    CHECK(doc->text == blank);
    auto created = empty.apply(s,Operation::Create,{marker,other});
    if (!created) std::fprintf(stderr,"%s\n",created.error().message.c_str());
    REQUIRE(created && created->size() == 2);
    CHECK(!empty.apply(s,Operation::Create,{marker}));
    state.selected = *created;
    auto original = doc->text;
    REQUIRE(s.undo());
    CHECK(doc->text == blank);
    REQUIRE(s.redo());
    CHECK(doc->text == original);
    auto scene = readRoom(s,start);
    CHECK(state.common(scene).move && !state.common(scene).scale);
    Gesture invalid;
    REQUIRE(invalid.begin(doc,scene,state));
    invalid.preview.begin()->second.rotation = 12;
    CHECK(!invalid.commit(s));
    Composition pair(s,doc,state);
    CHECK(!pair.apply(s,Operation::Update,{},{{"opacity",3}}));
    CHECK(!pair.apply(s,Operation::Update,{},{{"pivot",{1,2}}}));
    CHECK(doc->text == original);
    REQUIRE(pair.apply(s,Operation::Update,{},{{"depth",-40},{"opacity",0.5}}));
    CHECK(doc->text.contains("\"interactive\":false"));
    REQUIRE(Composition(s,doc,state).apply(s,Operation::Update,{},{{"depth",nullptr}}));
    CHECK(!doc->text.contains("\"depth\""));
    EntryData incompatible{"/layers",{{"id","bad"},{"sprite","Missing.png"},{"position",{0,0}}}};
    auto baseline = doc->text;
    CHECK(!Composition(s,doc,state).apply(s,Operation::Paste,{marker,incompatible}));
    CHECK(doc->text == baseline);
    auto pasted = Composition(s,doc,state).apply(s,Operation::Paste,pair.copy());
    REQUIRE(pasted && pasted->size() == 2);
    auto after = readRoom(s,start);
    REQUIRE(after.elements.size() == 4);
    CHECK(after.elements[2].id == "switch_a_copy");
    CHECK(after.elements[3].placement.position == Vec2(36,46));
    state.locked = *pasted;
    REQUIRE(Composition(s,doc,state).apply(s,Operation::Erase));
    state.reconcile(after,readRoom(s,start));
    CHECK(state.selected.empty() && state.locked == *created);
    state.selected = {"/objects/0"};
    CHECK(!Composition(s,doc,state).apply(s,Operation::Erase));
    state.locked.clear();
    REQUIRE(Composition(s,doc,state).apply(s,Operation::Update,{},{{"id","renamed"}}));
    CHECK(doc->text.contains("\"future\": {\"foo\": 2}"));
    REQUIRE(s.save(start));
    REQUIRE(s.close(start));
    auto reopened = *s.open(start);
    CHECK(!Composition(s,doc,state).apply(s,Operation::Erase));
    CHECK(reopened->text.contains("renamed"));
    reopened->conflict = true;
    CHECK(!Composition(s,reopened,state).apply(s,Operation::Erase));
}

SCHUIMM_TEST(Editor_IncompleteRoomEdits)
{
    using namespace visual;
    auto project = createProject({temporary(),"Repair","test",640,360,true,true});
    REQUIRE(project);
    Session s(*project);
    REQUIRE(s.refresh());
    auto doc = *s.open(start);
    REQUIRE(s.edit(start,R"({"version":1,"id":"start","size":{"width":128,"height":96},
        "objects":[{"id":"box","position":[2,3],"sprite":"Gone.png"},
                   {"id":"fan","position":[2,3],"animation_resources":{"a":"A.anim.json","b":"B.anim.json"},
                    "animations":{"spin":{"resource":"a","clip":"steps"},"rest":{"resource":"b","clip":"steps"}},
                    "default_animation":"spin"},
                   {"id":"bad","position":"invalid","opacity":2},null]})"));
    Selection state;
    auto update = [&](const json::Json& changes) {
        return Composition(s,doc,state).apply(s,Operation::Update,{},changes);
    };
    state.selected = {"/objects/0"};
    auto missing = Composition(s,doc,state).copy();
    CHECK(!Composition(s,doc,{}).apply(s,Operation::Paste,missing));
    REQUIRE(update({{"id","crate"},{"opacity",0.5},{"depth",17}}));
    CHECK(doc->text.contains("Gone.png"));
    auto baseline = doc->text;
    CHECK(!update({{"id","fan"}}));
    CHECK(!update({{"id","bad name"}}));
    CHECK(!update({{"opacity",2}}));
    CHECK(!update({{"depth","bad"}}));
    CHECK(!update({{"tint","#no"}}));
    CHECK(!update({{"sprite","GoneToo.png"}}));
    CHECK(!update({{"visible",false}}));
    CHECK(doc->text == baseline);
    REQUIRE(update({{"sprite","Lantern.png"}}));
    state.selected = {"/objects/1"};
    REQUIRE(update({{"animation_resources",{{"a","Keeper.anim.json"},{"b","B.anim.json"}}}}));
    CHECK(doc->text.contains("B.anim.json"));
    CHECK(!update({{"animation_resources",{{"a","Keeper.anim.json"},{"b","Bad.anim.json"}}}}));
    CHECK(!update({{"default_animation","rest"}}));
    CHECK(!update({{"animations",{{"spin",{{"resource","a"},{"clip","missing"}}},
                                  {"rest",{{"resource","b"},{"clip","steps"}}}}}}));
    REQUIRE(update({{"animation_resources",{{"a","Keeper.anim.json"},{"b","Keeper.anim.json"}}}}));
    state.selected = {"/objects/2"};
    REQUIRE(update({{"opacity",0.4}}));
    CHECK(doc->text.contains(R"("position":"invalid")"));
    state.selected.insert("/objects/3");
    state.locked = {"/objects/3"};
    CHECK(!Composition(s,doc,state).apply(s,Operation::Erase));
    state.locked.clear();
    baseline = doc->text;
    REQUIRE(Composition(s,doc,state).apply(s,Operation::Erase));
    CHECK(!doc->text.contains("invalid"));
    REQUIRE(s.undo());
    CHECK(doc->text == baseline);
}

SCHUIMM_TEST(Editor_RoomFrames)
{
    using namespace visual;
    auto project = createProject({temporary(),"Preview","test",640,360,true,true});
    REQUIRE(project);
    Session s(*project);
    REQUIRE(s.refresh());
    auto doc = *s.open(start);
    auto sheet = *s.open("Keeper.sprites.json");
    REQUIRE(s.edit(sheet->path,R"({"version":1,"pages":{"a":"Keeper.png","b":"Lantern.png"},
        "sprites":{"step":{"page":"a","source":[44,0,44,68],"pivot":[22,68]},
                   "still":{"page":"b","source":[2,1,16,24],"pivot":[7,18]}}})"));
    REQUIRE(s.edit(start,R"({"version":1,"id":"start","size":{"width":640,"height":360}})"));
    EntryData layer{"/layers",{{"id","scene"},{"position",{0,0}},{"sprite","Harbour.png"}}};
    EntryData animated{"/objects",{{"id","fan"},{"position",{10,30}},{"scale",{2,3}},{"rotation",90},
        {"flip_y",true},{"opacity",0.5},{"tint","#ABCDEF"},{"animation_resources",{{"main","Keeper.anim.json"}}},
        {"animations",{{"spin",{{"resource","main"},{"clip","steps"}}}}},{"default_animation","spin"}}};
    EntryData actor{"/actors",{{"id","fan"},{"actor","Keeper.actor.json"},{"position",{10,30}}}};
    auto keys = Composition(s,doc,{}).apply(s,Operation::Create,{layer,animated,actor});
    if (!keys) std::fprintf(stderr,"%s\n",keys.error().message.c_str());
    REQUIRE(keys);
    auto scene = readRoom(s,start);
    REQUIRE(scene.elements.size() == 3);
    auto& fan = scene.elements[1];
    REQUIRE(fan.appearance && fan.appearance->parts.size() == 1);
    CHECK(fan.appearance->parts.front().source.x == 44);
    CHECK(fan.placement.scale == Vec2(2,3) && fan.placement.flipY && fan.placement.rotation == 90);
    CHECK(fan.tint == 0xabcdefff && fan.opacity == .5f);
    CHECK(fan.capabilities.flip && !fan.capabilities.pivot);
    REQUIRE(scene.elements[2].appearance && scene.elements[2].appearance->parts.size() == 1);
    const auto revision = s.revision();
    advance(fan,.2);
    CHECK(fan.size == Vec2(16,24) && fan.offset == Vec2(-7,-18));
    CHECK(fan.appearance->parts.front().image->string() == "Lantern.png");
    REQUIRE(restart(fan));
    CHECK(fan.size == Vec2(44,68));
    for (int i = 0; i < 10; ++i) advance(fan,.02);
    CHECK(fan.size == Vec2(16,24) && s.revision() == revision);
    auto order = scene.order();
    REQUIRE(order.size() == 3);
    CHECK(order[1] == &fan && order[2]->form == Form::Actor);
    Selection selection;
    selection.selected = *keys;
    Gesture gesture;
    REQUIRE(gesture.begin(doc,scene,selection));
    gesture.preview.at(fan.pointer).pivot.x = 2;
    CHECK(!gesture.commit(s));
    selection.selected = {"/layers/0"};
    REQUIRE(Composition(s,doc,selection).apply(s,Operation::Update,{},{{"sprite","Lantern.png"}}));
    CHECK(!Composition(s,doc,selection).apply(s,Operation::Update,{},{{"sprite","missing.png"}}));
    auto animatedLayer = animated;
    animatedLayer.collection = "/layers";
    animatedLayer.value["id"] = "wind";
    REQUIRE(Composition(s,doc,{}).apply(s,Operation::Create,{animatedLayer}));
    CHECK(readRoom(s,start).elements.at(1).form == Form::Animated);
    REQUIRE(s.undo());
    REQUIRE(s.edit(sheet->path,"{}"));
    scene = readRoom(s,start);
    CHECK(!scene.elements.front().placeholder && scene.elements[1].placeholder && scene.elements[2].placeholder);
}

SCHUIMM_TEST(Editor_RoomRigAndText)
{
    using namespace visual;
    auto demo = loadProject(path::join(ACTOR_ROOT,"ActorDemo.schuimm-project.json"));
    REQUIRE(demo);
    Session s(*demo);
    REQUIRE(s.refresh());
    auto scene = readRoom(s,"Rooms/Hall.room.json");
    auto puppet = std::ranges::find(scene.elements,"puppet",&Element::id);
    REQUIRE(puppet != scene.elements.end() && puppet->appearance);
    CHECK(puppet->appearance->parts.size() > 1);
    REQUIRE(restart(*puppet,"walk","west"));
    advance(*puppet,.2);
    CHECK(puppet->appearance->parts.front().transform.has_value());
    CHECK(puppet->size.x > 0 && puppet->size.y > 0);
    const std::string kitchen = "Rooms/Kitchen.room.json";
    auto doc = *s.open(kitchen);
    scene = readRoom(s,kitchen);
    auto label = std::ranges::find(scene.elements,Form::Text,&Element::form);
    REQUIRE(label != scene.elements.end() && label->appearance && label->appearance->text);
    CHECK(label->appearance->pixels > 0 && !label->appearance->font.empty());
    Selection state;
    state.selected = {label->pointer};
    Gesture edit;
    REQUIRE(edit.begin(doc,scene,state));
    edit.preview.at(label->pointer).flipX = true;
    CHECK(!edit.commit(s) && !doc->modified());
    EntryData caption{"/objects",{{"id","caption"},{"text",{{"font","ui"},{"value","Hello"}}},{"position",{5,8}}}};
    REQUIRE(Composition(s,doc,{}).apply(s,Operation::Create,{caption}));
    REQUIRE(s.undo());
    Composition copy(s,doc,state);
    REQUIRE(copy.apply(s,Operation::Paste,copy.copy()));
    REQUIRE(s.undo());
    CHECK(!doc->modified());
}

SCHUIMM_TEST(Editor_RoomLimitsAndIsolation)
{
    using namespace visual;
    Example example;
    auto& s = example.session;
    auto doc = *s.open(start);
    std::string original = R"({"version":1,"id":"start","size":{"width":128,"height":96},
        "objects":[{"depth":1, "id": "tree", "position": [ 5, 6 ], "opacity":0.4,
                    "depth_line": [ [0, 3], [4, 9] ]}]})";
    REQUIRE(s.edit(start,original));
    Selection one;
    one.selected = {"/objects/0"};
    Composition command(s,doc,one);
    s.validate();
    REQUIRE(command.apply(s,Operation::Update,{},{{"depth",nullptr},{"opacity",nullptr},{"name","Tree"}}));
    CHECK(doc->text.contains(R"("position": [ 5, 6 ])"));
    CHECK(doc->text.contains(R"("depth_line": [ [0, 3], [4, 9] ])"));
    CHECK(!doc->text.contains("\"depth\"") && !doc->text.contains("\"opacity\""));
    REQUIRE(s.undo());
    CHECK(doc->text == original);
    Clipboard tooMany(room::maxSceneryLayers+1,{"/layers",{{"id","sky"}}});
    auto failure = Composition(s,doc,{}).apply(s,Operation::Create,std::move(tooMany));
    CHECK(!failure && failure.error().message.contains("limit"));
    CHECK(doc->text == original);
    REQUIRE(Composition(s,doc,one).apply(s,Operation::Erase));
    CHECK(readRoom(s,start).elements.empty());
}

SCHUIMM_TEST(Editor_VirtualRoomNodes)
{
    using namespace visual;
    auto root=roomSource(R"({"objects":[{"id":"lamp","depth_line":[[1,2],[5,4],[9,0]],"speech":{"color":"red"}}],
        "actors":[{"id":"keeper","hit_area":{"type":"rectangle","position":[1,1],"size":[5,6]}}],
        "scale_map":{"type":"linear","points":[{"y":0,"scale":1},{"y":4,"scale":2}]},
        "light_maps":{"day":"day.png","night":"night.png"}})");
    auto tree=roomTree(root);
    for (auto key : {"/environment",cameraNode,perspectiveNode,lightingNode,walks,regions}) {
        auto n=tree.find(key);
        REQUIRE(n);
        CHECK(!n->deletable() && !n->renameable());
    }
    CHECK(!tree.find("/objects/0/speech"));
    CHECK(!tree.find("/actors/0/hit_area/points/0"));
    CHECK(tree.find("/actors/0/hit_area")->deletable());
    CHECK(tree.find(pointKey(mapNode,1))->kind==NodeKind::ScalePoint);
    CHECK(tree.find("/environment/lighting/day")->renameable());
    const std::string line="/objects/0/depth_line";
    auto p=tree.find(pointKey(line,1));
    REQUIRE(p);
    CHECK(p->owner=="/objects/0" && p->deletable() && !p->renameable());
    CHECK(!tree.find(pointKey(line,3)));
    CHECK(tree.afterDelete(*p)==pointKey(line,1));
    root["objects"][0]["depth_line"].erase(0);
    CHECK(tree.reconcile(*p,roomTree(root),p->owner)==pointKey(line,0));
    root["objects"][0]["depth_line"].erase(0);
    CHECK(tree.reconcile(*p,roomTree(root),p->owner)==line);
}

SCHUIMM_TEST(Editor_RoomScaleBounds)
{
    using namespace visual;
    auto project=createProject({temporary(),"Room","demo",640,360,true,true});
    REQUIRE(project);
    Session s(*project);
    REQUIRE(s.refresh());
    auto doc=*s.open(start);
    auto game=roomSource(s.source(project->game));
    game["resolution"]={{"width",320},{"height",200}};
    REQUIRE(s.open(project->game));
    REQUIRE(s.edit(project->game,game.dump()));
    for (int height : {800,128}) {
        auto root=roomSource(doc->text);
        root["size"]={{"width",960},{"height",height}};
        root.erase("scale_map");
        REQUIRE(s.edit(start,root.dump()));
        auto scale=roomSource(R"({"type":"linear","points":[{"y":0,"scale":0.5},{"y":1,"scale":1}]})");
        scale["points"][1]["y"]=height;
        REQUIRE(RoomEdit(doc,{}).setting(s,"scale_map",scale));
        auto env=environment(s,roomSource(doc->text));
        CHECK(env.screen==Extent2D(320,200));
        REQUIRE(env.scale);
        CHECK(env.scale->points.back().y==float(height));
        const auto before=doc->text;
        scale["points"][1]["y"]=height+1;
        CHECK(!RoomEdit(doc,{}).setting(s,"scale_map",scale));
        CHECK(doc->text==before);
        root["scale_map"]=scale;
        CHECK(!environment(s,root).scale);
    }
}

SCHUIMM_TEST(Editor_MalformedCoordinates)
{
    using namespace visual;
    Example example;
    auto& s=example.session;
    auto doc=*s.open(start);
    const std::string source=R"({"version":1,"id":"start","size":{"width":128,"height":120},
        "regions":[{"id":"garden","type":"polygon","points":[ "invalid", [100, 0], [100, 100] ]},
                   {"id":"yard","type":"rectangle","position":[0,0],"size":[5,"bad"]}],
        "navigation":{"walkable_areas":[{"id":"path","points":[[0,0],null,[10,20]]}]},
        "objects":[{"id":"box","position":[10,20],"depth_line":[[0,0],false],"interaction":{"offset":"bad"}}]})";
    REQUIRE(s.edit(start,source));
    auto scene=readRoom(s,start);
    const auto* garden=scene.find("/regions/0");
    REQUIRE(garden && garden->features);
    const auto& shape=garden->features->hit;
    const auto nodes=roomTree(roomSource(source));
    REQUIRE(nodes.find("/regions/0"));
    CHECK(nodes.find("/regions/0")->malformed && !nodes.find("/regions/0/points/0"));
    CHECK(shape.malformed && shape.points.empty() && !shape.defect(scene.size).empty());
    CHECK(scene.find("/regions/1")->features->hit.malformed);
    CHECK(scene.find("/navigation/walkable_areas/0")->features->hit.malformed);
    const auto& box=*scene.find("/objects/0")->features;
    CHECK(box.depth.malformed && box.approach.malformed);
    RoomEdit edit(doc,{});
    CHECK(!edit.area(s,"/regions/0",shape,"renamed"));
    CHECK(!edit.geometry(s,"/objects/0",ShapeKind::Depth,&box.depth));
    CHECK(!edit.renameArea(s,"/regions/0","yard"));
    CHECK(!edit.renameArea(s,"/regions/0","bad id"));
    CHECK(doc->text==source);
    REQUIRE(edit.renameArea(s,"/regions/0","courtyard"));
    auto expected=source;
    expected.replace(expected.find("garden"),6,"courtyard");
    CHECK(doc->text==expected);
    REQUIRE(RoomEdit(doc,{}).renameArea(s,"/navigation/walkable_areas/0","route"));
    expected.replace(expected.find("path"),4,"route");
    CHECK(doc->text==expected);
    REQUIRE(RoomEdit(doc,{}).setting(s,"camera",{{"zoom",2}}));
    CHECK(doc->text.contains(R"([ "invalid", [100, 0], [100, 100] ])"));
    REQUIRE(s.undo());
    REQUIRE(s.undo());
    REQUIRE(s.undo());
    CHECK(doc->text==source);
    auto repaired=shapeOf(roomSource(R"({"type":"polygon","points":[[0,0],[100,0],[100,100]]})"),ShapeKind::Region);
    REQUIRE(!repaired.malformed && repaired.points.front()==Vec2{});
    REQUIRE(RoomEdit(doc,{}).area(s,"/regions/0",repaired,"garden"));
    CHECK(!doc->text.contains("invalid"));
}

SCHUIMM_TEST(Editor_MovedDepth)
{
    using namespace visual;
    auto project=createProject({temporary(),"Room","demo",640,360,true,true});
    REQUIRE(project);
    Session s(*project);
    REQUIRE(s.refresh());
    auto doc=*s.open(start);
    REQUIRE(s.edit(start,R"({"version":1,"id":"start","size":{"width":640,"height":360},
        "objects":[{"id":"box","position":[2,3],"depth":12,"sprite":"Lantern.png","depth_line":[[0,2],[10,6]]},
                   {"id":"tree","position":[2,3],"depth":12,"sprite":"Lantern.png"},
                   {"id":"auto_box","position":[2,3],"sprite":"Lantern.png","depth_line":[[0,2],[10,6]]}]})"));
    Selection sel;
    sel.selected={"/objects/0","/objects/1","/objects/2"};
    auto scene=readRoom(s,start);
    Gesture gesture;
    REQUIRE(gesture.begin(doc,scene,sel));
    gesture.move({4,-6});
    for (auto& e : scene.elements) e.previewPlacement(gesture.preview.at(e.pointer));
    CHECK(scene.elements[0].depth==6 && scene.elements[1].depth==12 && !scene.elements[2].depth);
    REQUIRE(gesture.commit(s));
    auto saved=readRoom(s,start);
    for (const auto& e : scene.elements) CHECK(saved.find(e.pointer)->depth==e.depth);
    REQUIRE(s.undo());
    Composition copy(s,doc,sel);
    REQUIRE(copy.apply(s,Operation::Paste,copy.copy()));
    auto pasted=roomSource(doc->text).at("objects");
    REQUIRE(pasted.size()==6);
    CHECK(pasted[3]["depth"]==28 && pasted[3]["position"][1]==19);
    CHECK(pasted[3]["depth_line"]==pasted[0]["depth_line"]);
    CHECK(pasted[4]["depth"]==12 && !pasted[5].contains("depth"));
}

SCHUIMM_TEST(Editor_RoomGeometry)
{
    using namespace visual;
    auto project=createProject({temporary(),"Room","demo",640,360,true,true});
    REQUIRE(project);
    Session s(*project);
    REQUIRE(s.refresh());
    auto doc=*s.open(start);
    REQUIRE(s.edit(start,R"({"version":1,"id":"start","size":{"width":128,"height":96},
        "objects":[{"id":"box","position":[2,3],"depth":12,"sprite":"Missing.png",
            "speech":{"color":"#FFFF00FF"}}],"extra": [ 5,  1 ]})"));
    auto edit=[&] { return RoomEdit(doc,{}); };
    Shape floor{ShapeKind::Walk,false,false,{{0,0},{80,0},{80,60},{0,60}},{}};
    auto original=doc->text;
    REQUIRE(edit().area(s,walks,floor,"floor"));
    CHECK(doc->text.contains(R"("extra": [ 5,  1 ])"));
    REQUIRE(s.undo());
    CHECK(doc->text==original);
    REQUIRE(s.redo());
    auto obsolete=edit();
    floor.move({15,5});
    REQUIRE(edit().area(s,walks,floor,"overlap"));
    CHECK(!obsolete.area(s,walks,floor,"stale"));
    CHECK(!edit().area(s,walks,floor,"floor"));
    floor.move({60,0});
    CHECK(!edit().area(s,walks,floor,"outside"));
    Shape region{ShapeKind::Region,true,false,{{-10,-20},{10,20}},{}};
    REQUIRE(edit().area(s,regions,region,"outside"));
    region.resize(3,{20,100});
    CHECK(region.points.back()==Vec2(20,20));
    region.resize(0,{1,2});
    REQUIRE(edit().area(s,"/regions/0",region,"renamed"));
    region.resize(0,{30,60});
    CHECK(!edit().area(s,"/regions/0",region,"bad"));
    floor.kind=ShapeKind::Region;
    floor.points.insert(floor.points.begin()+1,{95,2});
    REQUIRE(edit().area(s,regions,floor,"polygon"));
    floor.points.erase(floor.points.begin()+1);
    REQUIRE(edit().area(s,"/regions/1",floor,"polygon"));
    std::swap(floor.points[0],floor.points[1]);
    CHECK(!edit().area(s,regions,floor,"crossed"));
    Selection sel;
    sel.selected={"/regions/0","/regions/1"};
    sel.locked={"/regions/1"};
    CHECK(!RoomEdit(doc,sel).erase(s));
    sel.locked.clear();
    auto before=doc->text;
    REQUIRE(RoomEdit(doc,sel).erase(s));
    CHECK(!doc->text.contains("renamed"));
    REQUIRE(s.undo());
    CHECK(doc->text==before);
    const std::string box="/objects/0";
    Shape boundary{ShapeKind::Depth,false,false,{{0,2},{10,6}},{}};
    REQUIRE(edit().geometry(s,box,boundary.kind,&boundary));
    boundary.points[1].x=0;
    CHECK(!edit().geometry(s,box,boundary.kind,&boundary));
    Shape target{ShapeKind::Approach,false,false,{{3,4}},"north"};
    REQUIRE(edit().geometry(s,box,target.kind,&target));
    target.direction="invalid";
    CHECK(!edit().geometry(s,box,target.kind,&target));
    target.direction.clear();
    target.kind=ShapeKind::Speech;
    REQUIRE(edit().geometry(s,box,target.kind,&target));
    REQUIRE(edit().geometry(s,box,target.kind,nullptr));
    CHECK(doc->text.contains("#FFFF00FF"));
    region.kind=ShapeKind::Hit;
    region.resize(0,{1,2});
    REQUIRE(edit().geometry(s,box,region.kind,&region));
    auto scene=readRoom(s,start);
    sel.selected={box};
    Gesture gesture;
    REQUIRE(gesture.begin(doc,scene,sel));
    gesture.move({4,6});
    REQUIRE(gesture.commit(s));
    scene=readRoom(s,start);
    REQUIRE(scene.find(box));
    CHECK(scene.find(box)->depth==18);
    CHECK(scene.find(box)->features->depth.points[1]==Vec2(10,6));
    REQUIRE(edit().geometry(s,box,ShapeKind::Depth,nullptr));
    REQUIRE(gesture.begin(doc,readRoom(s,start),sel));
    gesture.move({4,6});
    REQUIRE(gesture.commit(s));
    CHECK(readRoom(s,start).find(box)->depth==18);
    doc->conflict=true;
    CHECK(!edit().geometry(s,box,ShapeKind::Hit,nullptr));
    doc->conflict=false;
    REQUIRE(edit().geometry(s,box,ShapeKind::Hit,nullptr));
}

SCHUIMM_TEST(Editor_RoutePreview)
{
    using namespace visual;
    using navigation::DestinationPolicy;
    auto data=roomSource(R"({"size":{"width":100,"height":100},"navigation":{"walkable_areas":[
        {"id":"a","points":[[0,0],[40,0],[40,10],[10,10],[10,40],[0,40]]},
        {"id":"b","points":[[40,0],[50,0],[50,10],[40,10]]},
        {"id":"c","points":[[60,0],[80,0],[80,20],[60,20]]}]}})");
    auto map=navigationMap(data);
    REQUIRE(map);
    auto path=route(*map,{5,35},{48,4},DestinationPolicy::Strict);
    REQUIRE(path);
    CHECK(path->path.waypoints.size()>2);
    CHECK(!route(*map,{5,5},{65,5},DestinationPolicy::Strict));
    auto nearest=route(*map,{5,5},{65,5},DestinationPolicy::NearestReachable);
    REQUIRE(nearest);
    CHECK(nearest->destination==Vec2(50,5));
    CHECK(nearest->path.length==45);
    CHECK(!route(*map,{55,5},{5,5},DestinationPolicy::NearestReachable));
    auto same=route(*map,{5,5},{5,5},DestinationPolicy::Strict);
    REQUIRE(same);
    CHECK(same->path.length==0);
    data["navigation"]["walkable_areas"][0]["points"][0]={1000,20};
    CHECK(!navigationMap(data));
    CHECK(!navigation::NavigationMap::validate(std::vector<std::vector<Vec2>>(33,{{0,0},{1,0},{0,1}})));
}

SCHUIMM_TEST(Editor_EnvironmentPreview)
{
    using namespace visual;
    auto project=createProject({temporary(),"Room","demo",640,360,true,true});
    REQUIRE(project);
    Session s(*project);
    REQUIRE(s.refresh());
    auto doc=*s.open(start);
    auto edit=[&] { return RoomEdit(doc,{}); };
    REQUIRE(edit().setting(s,"camera",{{"zoom",2},{"position",{-100,10}},{"dead_zone",{20,10}},{"smoothing",2}}));
    CHECK(!edit().setting(s,"camera",{{"zoom",0}}));
    auto game=roomSource(s.source(project->game));
    game["resolution"]={{"width",320},{"height",200}};
    REQUIRE(s.open(project->game));
    REQUIRE(s.edit(project->game,game.dump()));
    auto env=environment(s,roomSource(doc->text));
    auto camera=env.camera({640,360});
    CHECK(camera.viewport()==Extent2D(320,200));
    CHECK(camera.requestedPosition()==Vec2(-100,10));
    CHECK(camera.position()==Vec2(80,50));
    camera.follow({440,250},.1,env.initial.smoothing,env.initial.deadZone);
    CHECK(camera.position().x>80 && camera.position().x<440);
    CHECK(env.initial.position==Vec2(-100,10));
    REQUIRE(edit().light(s,"","sun","Harbour.png",false));
    REQUIRE(edit().setting(s,"light_map","sun"));
    REQUIRE(edit().light(s,"sun","night","Lantern.png",false));
    CHECK(environment(s,roomSource(doc->text)).light=="night");
    CHECK(!edit().light(s,"night","","",false));
    CHECK(!edit().light(s,"night","night","Missing.png",false));
    REQUIRE(edit().light(s,"night","","",true));
    CHECK(!roomSource(doc->text).contains("light_map"));
    REQUIRE(s.undo());
    CHECK(environment(s,roomSource(doc->text)).light=="night");
    auto scale=roomSource(R"({"type":"linear","points":[{"y":0,"scale":1},{"y":10,"scale":3},{"y":20,"scale":2}]})");
    REQUIRE(edit().setting(s,"scale_map",scale));
    scale["points"][2]["y"]=10;
    CHECK(!edit().setting(s,"scale_map",scale));
    env=environment(s,roomSource(doc->text));
    REQUIRE(env.scale);
    auto perspective=room::Perspective::linear(*env.scale);
    CHECK(perspective.scale({0,-1})==1 && perspective.scale({0,15})==2.5f && perspective.scale({0,100})==2);
    const auto source=doc->text;
    auto scene=readRoom(s,start);
    auto& e=scene.elements.front();
    e.placement.position={5,5};
    e.placement.scale={2,3};
    e.placement.flipX=true;
    e.placement.rotation=90;
    e.features->perspective=e.features->lit=true;
    e.features->parallax={-1,0};
    e.features->zoomFactor=2;
    e.features->speech.points={{1,1}};
    auto light=room::EnvironmentMap::create({1,1},room::EnvironmentMap::Channels::Rgb,{255,0,128});
    REQUIRE(light);
    evaluate(scene,perspective,&*light,nullptr);
    CHECK(e.light[0]==1 && e.light[1]==0 && e.perspective==2);
    CHECK(e.placement.scale==Vec2(2,3));
    CHECK(length(shapeTransform(e,ShapeKind::Hit).apply({1,0})-Vec2(5,1))<.001);
    CHECK(speechAnchor(e)==Vec2(9,11));
    CHECK(shapeTransform(e,ShapeKind::Approach).apply({3,4})==Vec2(8,9));
    e.form=Form::Actor;
    CHECK(length(shapeTransform(e,ShapeKind::Hit).apply({1,0})-Vec2(5,9))<.001);
    CHECK(shapeTransform(e,ShapeKind::Approach).apply({3,4})==Vec2(17,29));
    evaluate(scene,perspective,nullptr,&camera);
    auto projected=room::sceneProjection({camera.viewport(),camera.position(),camera.zoom(),camera.pixelSnap()},{-1,0},2);
    CHECK(e.projection.apply({20,30})==projected.apply({20,30}));
    CHECK(e.light==room::neutralLight);
    CHECK(doc->text==source);
}

SCHUIMM_TEST(Editor_DepthConstraints)
{
    using namespace visual;
    Scene scene;
    for (int i=0;i<3;++i) {
        auto& e=scene.elements.emplace_back();
        e.id="plane"+std::to_string(i);
        e.artwork="plane.png";
        e.size={120,100};
        e.features=std::make_shared<Features>();
    }
    auto& a=scene.elements[0];
    auto& b=scene.elements[1];
    auto& c=scene.elements[2];
    a.depth=120.f;
    b.depth=100.f;
    c.depth=150.f;
    c.placement.position.x=90;
    a.features->depth.points={{0,0},{100,0}};
    b.features->depth.points={{0,-100},{100,100}};
    std::string warning;
    auto first=scene.order(&warning);
    CHECK(warning.contains(a.id) && warning.contains(b.id) && warning.contains(c.id));
    CHECK(first==scene.order());
    a.visible=false;
    CHECK(scene.order(&warning).back()==&b);
    CHECK(warning.empty());
    c.placement.position.x=10;
    CHECK(scene.order().back()==&c);
    b.depth.reset();
    b.placement.position={0,70};
    CHECK(shapeTransform(b,ShapeKind::Depth).apply({10,5})==Vec2(10,75));
    b.placement.position={15,90};
    CHECK(shapeTransform(b,ShapeKind::Depth).apply({10,5})==Vec2(25,95));
}

SCHUIMM_TEST(Editor_MapSamplingAndInheritance)
{
    using namespace visual;
    auto project=createProject({temporary(),"Maps","maps",640,360,true,true});
    REQUIRE(project);
    Session s(*project);
    REQUIRE(s.refresh());
    auto doc=*s.open(start);
    auto actor=*s.open("Keeper.actor.json");
    auto model=roomSource(actor->text);
    model["hit_area"]={{"type","rectangle"},{"position",{-10,-30}},{"size",{20,30}}};
    model["speech"]={{"offset",{-2,-35}}};
    REQUIRE(s.edit(actor->path,model.dump()));
    auto scene=readRoom(s,start);
    auto* e=scene.find("/actors/0");
    REQUIRE(e && e->features && e->features->hit.inherited && e->features->speech.inherited);
    CHECK(speechAnchor(*e)==e->placement.position+Vec2(-2,-35));
    Shape polygon{ShapeKind::Hit,false,false,{{1,1},{5,1},{1,6}},{}};
    REQUIRE(RoomEdit(doc,{}).geometry(s,e->pointer,polygon.kind,&polygon));
    scene=readRoom(s,start);
    e=scene.find("/actors/0");
    REQUIRE(e && e->features && !e->features->hit.inherited);
    CHECK(e->features->hit.points==polygon.points);
    REQUIRE(RoomEdit(doc,{}).geometry(s,e->pointer,polygon.kind,nullptr));
    CHECK(readRoom(s,start).find("/actors/0")->features->hit.inherited);
    CHECK(actor->text==model.dump());
    json::Json scale={{"type","texture"},{"image","Harbour.png"},{"min_scale",0.5},{"max_scale",1.5}};
    CHECK(!RoomEdit(doc,{}).setting(s,"scale_map",scale));
    for (auto size : {Extent2D{1,2},Extent2D{2,1}}) {
        auto map=room::EnvironmentMap::create(size,room::EnvironmentMap::Channels::Grey,{0,255});
        REQUIRE(map);
        auto p=room::Perspective::texture(std::make_shared<room::EnvironmentMap>(std::move(*map)),{640,360},.5f,1.5f);
        CHECK(p.scale({-1,-1})==.5f);
        CHECK(p.scale({320,180})==1);
        CHECK(p.scale({1000,1000})==1.5f);
        CHECK(p.scale({160,90})==.5f);
        CHECK(p.scale({480,270})==1.5f);
    }
}

SCHUIMM_TEST(Editor_InterfaceComposition)
{
    using namespace visual;
    auto project=createProject({temporary(),"Preview","test",640,360,true,true});
    REQUIRE(project);
    Session s(*project);
    const std::string file="Overlay.interface.json";
    put(s.absolute(file),R"({"version":1,"id":"overlay","position":[-10.5, 16.25],"visible":false,"order":-15})");
    REQUIRE(s.refresh());
    auto doc=*s.open(file);
    const auto source=doc->text;
    auto scene=readScene(s,file);
    CHECK(!doc->modified() && scene.size==Vec2(640,360) && scene.origin()==Vec2(-10.5f,16.25f));
    auto edit=[&]{return RoomEdit(doc,{});};
    CHECK(!edit().setting(s,"camera",{{"zoom",2}}));
    CHECK(!edit().interfaceProperty(s,"order",UINT64_MAX));
    CHECK(!edit().interfaceProperty(s,"order",1.25));
    CHECK(!edit().interfaceProperty(s,"size",{1,2}));
    for (std::int64_t n : {INT64_MIN,INT64_MAX}) {
        REQUIRE(edit().interfaceProperty(s,"order",n));
        CHECK(readScene(s,file).planes.front().order==n);
        REQUIRE(s.undo());
    }
    CHECK(doc->text==source);
    EntryData layer{"/layers",{{"id","panel"},{"position",{0,20}},{"sprite","Lantern.png"}}};
    EntryData animated{"/objects",{{"id","fan"},{"position",{10,30}},
        {"animation_resources",{{"main","Keeper.anim.json"}}},
        {"animations",{{"spin",{{"resource","main"},{"clip","steps"}}}}},{"default_animation","spin"}}};
    auto animatedLayer=animated;
    animatedLayer.collection="/layers";
    animatedLayer.value["id"]="blade";
    auto sprite=layer;
    sprite.collection="/objects";
    sprite.value["id"]="picture";
    EntryData marker{"/objects",{{"id","empty"},{"position",{5,8}}}};
    auto create=[&](Clipboard values){return Composition(s,doc,{}).apply(s,Operation::Create,std::move(values));};
    CHECK(!create({{"/actors",{{"id","actor"},{"position",{1,1}}}}}));
    for (auto key : {"depth","depth_line","perspective_scale","light_map_enabled","zoom_factor","interaction"}) {
        auto wrong=marker;
        wrong.value[key]=1;
        CHECK(!create({wrong}));
    }
    REQUIRE(create({layer,animatedLayer,sprite,animated,marker}));
    auto composed=doc->text;
    REQUIRE(s.undo());
    CHECK(doc->text==source);
    REQUIRE(s.redo());
    CHECK(doc->text==composed);
    scene=readScene(s,file);
    const auto order=scene.order();
    REQUIRE(order.size()==5);
    CHECK(order.front()->id=="empty" && order[1]->id=="panel" && order[2]->id=="picture");
    CHECK(order[3]->id=="blade" && order[4]->id=="fan");
    REQUIRE(order[3]->appearance && order[4]->appearance);
    CHECK(!order[3]->capabilities.pivot && order[4]->capabilities.flip);
    const std::string key="/objects/0";
    Selection sel;
    sel.selected={key};
    CHECK(!Composition(s,doc,sel).apply(s,Operation::Update,{},{{"depth",12}}));
    CHECK(!edit().geometry(s,key,ShapeKind::Depth,nullptr));
    REQUIRE(edit().interfaceSpeech(s,key,"color","#FF00FF"));
    CHECK(!edit().interfaceSpeech(s,key,"outline_width",-1));
    REQUIRE(s.undo());
    Selection animatedSelection;
    animatedSelection.selected={"/layers/1"};
    REQUIRE(Composition(s,doc,animatedSelection).apply(s,Operation::Update,{},{{"channels",{"wave","blink"}}}));
    REQUIRE(s.undo());
    auto stale=edit();
    REQUIRE(edit().interfaceProperty(s,"position",{20.25,-11.5}));
    CHECK(!stale.interfaceProperty(s,"modal",true));
    CHECK(roomSource(doc->text)["objects"]==roomSource(composed)["objects"]);
    scene=readScene(s,file);
    Gesture drag;
    REQUIRE(drag.begin(doc,scene,sel));
    drag.move({-43,5},8);
    auto local=drag.preview.at(key).position;
    CHECK(local+scene.origin()==Vec2(-24,16));
    REQUIRE(drag.commit(s));
    scene=readScene(s,file);
    CHECK(scene.origin()==Vec2(20.25f,-11.5f) && scene.find(key)->placement.position==local);
    Shape hit{ShapeKind::Hit,true,false,{{-1,-1},{3,6}},{}};
    REQUIRE(edit().geometry(s,key,ShapeKind::Hit,&hit));
    hit.rectangle=false;
    hit.points={{0,0},{10,0},{10,10}};
    REQUIRE(edit().geometry(s,key,ShapeKind::Hit,&hit));
    auto tree=roomTree(roomSource(doc->text),true);
    CHECK(tree.find(key+"/hit_area/points/2") && !tree.find("/environment") && !tree.find("/actors"));
    auto copy=Composition(s,doc,sel).copy();
    REQUIRE(Composition(s,doc,{}).apply(s,Operation::Paste,copy));
    REQUIRE(Composition(s,doc,sel).apply(s,Operation::Erase));
    REQUIRE(s.undo());
    REQUIRE(s.undo());
    auto root=roomSource(doc->text);
    root["objects"][0]["hit_area"]["points"][1]="invalid";
    root["objects"][0]["future"]={{"data",17}};
    REQUIRE(s.edit(file,root.dump()));
    REQUIRE(Composition(s,doc,sel).apply(s,Operation::Update,{},{{"id","new_id"}}));
    root["objects"][0]["id"]="new_id";
    CHECK(root==roomSource(doc->text));
    doc->conflict=true;
    CHECK(!edit().interfaceProperty(s,"visible",true));
    doc->conflict=false;
}

SCHUIMM_TEST(Editor_InterfaceContext)
{
    using namespace visual;
    auto demo=loadProject(path::join(ACTOR_ROOT,"ActorDemo.schuimm-project.json"));
    REQUIRE(demo);
    Session s(*demo);
    REQUIRE(s.refresh());
    const std::string file="Interface/Saves.interface.json";
    auto doc=*s.open(file);
    auto source=doc->text;
    auto labelData=roomSource(source)["objects"][2];
    labelData["id"]="preview_label";
    labelData["text"]["value"]="";
    REQUIRE(Composition(s,doc,{}).apply(s,Operation::Create,{{"/objects",labelData}}));
    auto editing=readScene(s,file);
    REQUIRE(editing.elements.back().form==Form::Text && editing.elements.back().capabilities.move);
    Selection selected;
    selected.selected={editing.elements.back().pointer};
    Composition duplicate(s,doc,selected);
    REQUIRE(duplicate.apply(s,Operation::Paste,duplicate.copy()));
    CHECK(roomSource(doc->text)["objects"].back()["id"]=="preview_label_copy");
    REQUIRE(s.undo());
    REQUIRE(s.undo());
    CHECK(doc->text==source);
    InterfacePreview samples;
    samples.background="Rooms/Kitchen.room.json";
    samples.scenes={"Interface/Inventory.interface.json","Interface/Notice.interface.json"};
    samples.text["saves_row_1"]="A sample\nsecond line";
    samples.images["saves_thumb_1"]={"Interface/menu-panel.png",{120,80}};
    samples.items={{"Items/Coins.item.json",{15,32},{}},{"Items/Orb/Orb.item.json",{50,10},"activate"}};
    auto scene=readScene(s,file);
    const auto original=scene.elements.size();
    samples.compose(s,scene);
    REQUIRE(scene.planes.size()==3 && scene.backgroundSize.x>0);
    auto* label=scene.find("/objects/2");
    REQUIRE(label && label->appearance && label->appearance->text);
    CHECK(label->appearance->text->value==samples.text.at(label->id));
    CHECK(!label->capabilities.flip && !label->capabilities.pivot);
    REQUIRE(scene.find("/objects/1"));
    CHECK(scene.find("/objects/1")->size==Vec2(120,80));
    auto* sample=scene.find("/objects/1");
    CHECK(sample->imageSample() && sample->form==Form::Marker);
    auto& orb=scene.elements.at(original+1);
    REQUIRE(orb.sampleItem && orb.appearance && orb.appearance->player);
    advance(orb,0.25);
    CHECK(!orb.appearance->parts.empty());
    auto order=scene.order();
    REQUIRE(!order.empty());
    CHECK(order.front()->plane==-1 && order.back()->plane==2);
    Selection selection;
    selection.marquee(scene,{-10000,-10000},{10000,10000},false);
    for (const auto& key : selection.selected) CHECK(!scene.find(key)->contextual());
    auto inputs=previewInputs(s,file);
    samples.inputs(s,inputs);
    CHECK(inputs.contains(samples.background) && inputs.contains(samples.items[1].file));
    samples.items[0].position={42,46};
    samples.isolated=true;
    scene=readScene(s,file);
    samples.compose(s,scene);
    CHECK(scene.planes.size()==1 && scene.elements.at(original).placement.position==Vec2(42,46));
    samples.clearSamples();
    samples.background.clear();
    scene=readScene(s,file);
    samples.compose(s,scene);
    CHECK(scene.elements.size()==original && !scene.find("/objects/1")->sample);
    CHECK(doc->text==source && !doc->modified() && !s.undo());
    auto game=*s.open(demo->game);
    auto config=roomSource(game->text);
    config["resolution"]={{"width",777},{"height",411}};
    config["pixel_perfect"]=true;
    REQUIRE(s.edit(game->path,config.dump()));
    scene=readScene(s,file);
    CHECK(scene.size==Vec2(777,411) && scene.pixelPerfect);
    auto& e=scene.elements.front();
    e.placement.position={1.25,4.125};
    e.placement.pivot={0.5,1.25};
    scene.projectInterfaces();
    auto textEntry=std::ranges::find(scene.elements,"/objects/2",&Element::pointer);
    REQUIRE(textEntry!=scene.elements.end() && textEntry->appearance && textEntry->appearance->text);
    auto& appearance=*textEntry->appearance;
    appearance.block.emplace();
    appearance.block->size={13.5f,12.25f};
    textEntry->placement.position={-7.35f,22.1f};
    textEntry->placement.scale={2.25f,3};
    textEntry->offset=alignBlock({},appearance.block->size,appearance.text->horizontal,appearance.text->vertical);
    scene.projectInterfaces();
    const auto topLeft=textEntry->projection.apply(textEntry->placement.position+textEntry->offset);
    CHECK(length(topLeft-Vec2{std::round(topLeft.x),std::round(topLeft.y)})<0.001);
    auto corner=e.corners().front();
    CHECK(corner.x==std::round(corner.x) && corner.y==std::round(corner.y));
}

SCHUIMM_TEST(Editor_InterfacePicking)
{
    using namespace visual;
    Example example;
    auto& s=example.session;
    const std::string file="Pick.interface.json";
    put(s.absolute(file),R"({"version":1,"id":"pick","position":[10,20],"order":7,
        "objects":[{"id":"hot","position":[12,15],"scale":[2,3],"rotation":90,
        "hit_area":{"type":"rectangle","position":[0,0],"size":[5,8]}}]})");
    put(s.absolute("Top.interface.json"),R"({"version":1,"id":"top","modal":true,"order":7,
        "layers":[{"id":"block","position":[0,0],"sprite":"Test.png","blocks_picking":true}]})");
    REQUIRE(s.refresh());
    auto scene=readScene(s,file);
    auto pixels=Image::create({32,32});
    REQUIRE(pixels);
    const room::AlphaMask clear(*pixels);
    pixels->pixel(1,2)[3]=255;
    const room::AlphaMask mask(*pixels);
    auto test=[&](const std::string&){return &mask;};
    CHECK(pickInterface(scene,{19,37},{},test).contains("hot"));
    CHECK(pickInterface(scene,{29,37},{},test)=="No interface hit");
    InterfacePreview context;
    context.scenes={"Top.interface.json"};
    context.compose(s,scene);
    CHECK(pickInterface(scene,{1,2},{},test).contains("blocked"));
    CHECK(pickInterface(scene,{19,37},{},test).contains("modal"));
    CHECK(pickInterface(scene,{1,2},{},[&](const std::string&){return &clear;}).contains("modal"));
    CHECK(pickInterface(scene,{1,2},{},[](const std::string&){return nullptr;}).contains("unavailable"));
    scene.planes.front().order=8;
    CHECK(pickInterface(scene,{19,37},{},test).contains("hot"));
}

SCHUIMM_TEST(Editor_InterfaceSpriteCoverage)
{
    using namespace visual;
    Scene scene;
    scene.planes.emplace_back().path="Game.interface.json";
    auto& e=scene.elements.emplace_back();
    e.id="button";
    e.collection="/objects";
    e.form=Form::Animated;
    e.appearance=std::make_shared<Appearance>();
    auto& frame=e.appearance->parts.emplace_back();
    frame.image=*AssetPath::parse("Sheet.png");
    frame.source={1,1,2,2};
    frame.destination={-1,-1,2,2};
    e.size={2,2};
    e.offset={-1,-1};
    e.placement.position={11,11};
    auto image=Image::create({4,4});
    REQUIRE(image);
    image->pixel(1,1)[3]=1;
    image->pixel(3,1)[3]=255; // Adjacent frames must never count.
    image->pixel(1,3)[3]=255;
    const room::AlphaMask mask(*image);
    auto hit=[&](Vec2 p) {
        return pickInterface(scene,p,{},[&](const std::string&){return &mask;}).contains("button");
    };
    CHECK(hit({10,10}) && !hit({11,10}));
    CHECK(!hit({12,10}) && !hit({10,12}));
    e.placement.flipX=true;
    CHECK(!hit({10,10}) && hit({11,10}) && !hit({12,10}));
    frame.flipX=true;
    CHECK(hit({10,10}) && !hit({11,10}));
    e.placement.flipY=true;
    CHECK(!hit({10,10}) && hit({10,11}) && !hit({10,12}));

    e.sampleSize={200,200};
    e.samplePixels={4,4};
    e.artwork="Sample.png";
    e.placement.position={250,200};
    e.placement.rotation=90;
    scene.projectInterfaces();
    const RectF animated{-100,-100,200,200};
    CHECK(e.artworkRect()==animated);
    const auto corners=e.corners();
    CHECK(length(corners.front()-Vec2{150,300})<0.001);
    CHECK(hit({225,225}) && !hit({275,275}));
    e.form=Form::Sprite;
    e.appearance.reset();
    e.authoredSize={100,100};
    e.placement.pivot={50,50};
    scene.projectInterfaces();
    const RectF resized{-50,-50,200,200};
    CHECK(e.artworkRect()==resized);
    CHECK(length(e.corners().front()-corners.front())<0.001);
    CHECK(hit({225,225}) && !hit({275,275}));
}

SCHUIMM_TEST(Editor_MissingInterfaceContext)
{
    using namespace visual;
    Example example;
    auto& s=example.session;
    const std::string file="Overlay.interface.json";
    put(s.absolute(file),R"({"version":1,"id":"overlay","objects":[{"id":"label","position":[2,3]}]})");
    REQUIRE(s.refresh());
    auto doc=*s.open(file);
    InterfacePreview context;
    context.background="Missing.room.json";
    context.scenes={"Missing.interface.json"};
    context.images["label"]={"Missing.png",{100,80}};
    auto scene=readScene(s,file);
    context.compose(s,scene);
    REQUIRE(scene.previewWarnings.size()==3);
    for (const auto* name : {"Missing.room.json","Missing.interface.json","Missing.png"})
        CHECK(std::ranges::any_of(scene.previewWarnings,[&](const auto& issue){return issue.contains(name);}));
    CHECK(!scene.elements.front().placeholder && !doc->modified() && !s.undo());
    context.isolated=true;
    context.clearSamples();
    context.background.clear();
    scene=readScene(s,file);
    context.compose(s,scene);
    CHECK(scene.previewWarnings.empty());
}

SCHUIMM_TEST(Editor_DefinitionActors)
{
    using namespace visual;
    auto demo=loadProject(path::join(ACTOR_ROOT,"ActorDemo.schuimm-project.json"));
    REQUIRE(demo);
    Session s(*demo);
    REQUIRE(s.refresh());
    auto actor=*s.open("Actors/Strider/strider.actor.json");
    auto rig=*s.open("Actors/Puppet/puppet.actor.json");
    auto hall=*s.open("Rooms/Hall.room.json");
    DefinitionView preview;
    auto scene=preview.read(s,actor->path);
    auto& e=scene.elements.front();
    REQUIRE(!e.placeholder && e.appearance);
    REQUIRE(resolvedDirection(e,"walk","west")=="Explicit (mirrored)");
    REQUIRE(channelAction(e,"base","walk","west",false));
    advance(e,.15);
    REQUIRE(channelInfo(e).contains("walk"));
    REQUIRE(behaviourIndex(inspectScript("a.sch",s.source("Actors/Strider/strider.sch")),Kind::Actor,""));
    auto puppet=preview.read(s,rig->path);
    auto& p=puppet.elements.front();
    REQUIRE(!p.placeholder && resolvedDirection(p,"walk","south")=="Fallback");
    REQUIRE(resolvedDirection(p,"wave","west")=="Any");
    REQUIRE(channelAction(p,"gesture","wave","",false));
    REQUIRE(channelAction(p,"face","sad","",false));
    REQUIRE(channelInfo(p).contains("gesture = wave") && channelInfo(p).contains("*face = sad"));
    REQUIRE(channelAction(p,"gesture","","",false));
    REQUIRE(channelInfo(p).contains("*gesture = wave"));
    REQUIRE(channelAction(p,"face","","",true));
    REQUIRE(!actor->modified() && !rig->modified() && s.historyLabel(false).empty());
    DefinitionEdit bad(s,rig);
    bad.root["animations"]["wave"]["any"]["clip"]="Missing.clip.json";
    REQUIRE(!bad.commit(s));
    auto broken=roomSource(actor->text);
    broken["animation_resources"]={{"main","lost.anim.json"},{"other","also_lost.anim.json"}};
    REQUIRE(s.edit(actor->path,broken.dump()));
    DefinitionEdit repair(s,actor);
    repair.root["animation_resources"]["main"]="Items/Orb/orb.anim.json";
    REQUIRE(!repair.commit(s));
    repair.root["animation_resources"]["main"]="Actors/Strider/strider.anim.json";
    REQUIRE(repair.commit(s));
    REQUIRE(s.undo() && s.undo() && !actor->modified());
    REQUIRE(DefinitionEdit(s,actor).rename(s,"/animation_resources/main","extra",true));
    REQUIRE(DefinitionEdit(s,actor).rename(s,"/animation_resources/extra",""));
    REQUIRE(!DefinitionEdit(s,actor).rename(s,"/animation_resources/main",""));
    REQUIRE(DefinitionEdit(s,actor).rename(s,"/animation_resources/main","body"));
    REQUIRE(roomSource(actor->text)["animations"]["walk"]["east"]["resource"]=="body");
    REQUIRE(DefinitionEdit(s,actor).rename(s,"/animations/walk","run",true));
    REQUIRE(DefinitionEdit(s,actor).rename(s,"/animations/run",""));
    auto room=roomSource(hall->text);
    room["actors"][4]["animation"]="idle";
    REQUIRE(s.edit(hall->path,room.dump()));
    auto original=hall->text;
    REQUIRE(DefinitionEdit(s,actor).rename(s,"/animations/idle","rest"));
    REQUIRE(roomSource(hall->text)["actors"][4]["animation"]=="rest");
    REQUIRE(roomSource(actor->text)["movement"]["idle_animation"]=="rest");
    REQUIRE(roomSource(actor->text)["default_animation"]=="rest");
    REQUIRE(s.undo() && hall->text==original && s.redo());
    DefinitionEdit edit(s,actor);
    edit.root["default_scale"]={2,1};
    edit.root["channels"]={"gesture"};
    edit.root["movement"]["speed"]=88;
    edit.root["animations"]["walk"]["preserve_phase"]=false;
    edit.root["animations"]["walk"]["on_finish"]="hold";
    edit.root["interaction"]["south"]={{"direction","north"},{"offset",{3,5}}};
    edit.root["speech"]={{"color","#FFFFFF"},{"offset",{0,-30}}};
    edit.root["hit_area"]={{"type","polygon"},{"points",{{0,0},{10,0},{10,12}}}};
    REQUIRE(edit.commit(s));
    preview.speaking=true;
    scene=preview.read(s,actor->path);
    REQUIRE(scene.elements.size()==2 && !scene.elements[0].placeholder && !scene.elements[1].placeholder);
    REQUIRE(scene.elements[0].features->hit.points.size()==3 && !scene.elements[0].features->hit.inherited);
    REQUIRE(!scene.elements[0].features->approach.inherited && !scene.elements[0].features->speech.inherited);
    REQUIRE(s.undo() && s.redo());
}

SCHUIMM_TEST(Editor_DefinitionMedia)
{
    using namespace visual;
    auto demo=loadProject(path::join(ACTOR_ROOT,"ActorDemo.schuimm-project.json"));
    REQUIRE(demo);
    Session s(*demo);
    REQUIRE(s.refresh());
    auto coins=*s.open("Items/Coins.item.json");
    auto orb=*s.open("Items/Orb/Orb.item.json");
    auto game=*s.open(demo->game);
    DefinitionView preview;
    preview.cursor=true;
    preview.pointer={1.6f,12.2f};
    auto e=preview.read(s,coins->path).elements.front();
    REQUIRE((e.placement.position==Vec2{2,12} && e.placement.pivot==Vec2{12,12}));
    auto a=preview.read(s,orb->path).elements.front();
    REQUIRE(a.appearance && !a.placeholder && channelAction(a,"base","activate","",false));
    REQUIRE(!orb->modified() && s.historyLabel(false).empty());
    DefinitionEdit item(s,coins);
    item.root["hotspot"]={1,2};
    item.root["scale"]={1,3};
    item.root["speech"]={{"color","#FFAAAA"}};
    REQUIRE(item.commit(s));
    REQUIRE((preview.read(s,coins->path).elements.front().placement.scale==Vec2{1,3}));
    for (auto k : {"rotation","flip_x","flip_y"}) {
        DefinitionEdit unsupported(s,coins);
        unsupported.root[k]=true;
        REQUIRE(!unsupported.commit(s));
    }
    DefinitionEdit reset(s,coins);
    reset.root.erase("hotspot");
    REQUIRE(reset.commit(s) && s.undo() && s.redo());
    preview={};
    for (auto key : {"/fonts/0/id","/cursors/0/id","/cursors/2/id"}) {
        preview.node=key;
        auto value=preview.read(s,game->path).elements.front();
        REQUIRE(!value.placeholder && (value.appearance || !value.artwork.empty()));
    }
    preview.raw="Items/coins.png";
    REQUIRE(preview.read(s,game->path).size==e.size);
    preview.raw="missing.png";
    REQUIRE(preview.read(s,game->path).elements.front().placeholder);
    DefinitionEdit bad(s,game);
    bad.root["cursors"][0]["hotspot"]={10000,1};
    REQUIRE(!bad.commit(s));
    bad.root["cursors"][0]["hotspot"]={1,2};
    bad.root["cursors"][2]["clip"]="missing";
    REQUIRE(!bad.commit(s));
    bad.root["cursors"][2]["clip"]="spin";
    REQUIRE(bad.commit(s));
    REQUIRE(!DefinitionEdit(s,game).rename(s,"/cursors/0/id",""));
    REQUIRE(DefinitionEdit(s,game).rename(s,"/cursors/0/id","normal"));
    REQUIRE(roomSource(game->text)["default_cursor"]=="normal");
    REQUIRE(DefinitionEdit(s,game).rename(s,"/fonts/0/id","menu"));
    REQUIRE(s.undo() && s.redo());
    REQUIRE(DefinitionEdit(s,game).rename(s,"/audio/0/id","alternative",true));
    auto record=roomSource(game->text)["audio"];
    REQUIRE(DefinitionEdit(s,game).rename(s,"/audio/"+std::to_string(record.size()-1)+"/id",""));
    REQUIRE(s.index().contains("Audio/Voices/hero_hello.wav"));
}

SCHUIMM_TEST(Editor_CloseGroupedHistory)
{
    using namespace visual;
    for (bool redo : {false,true}) {
        Example ex;
        auto& s=ex.session;
        auto room=*s.open(start);
        auto game=*s.open(s.project().game);
        auto other=roomSource(R"({"version":1,"id":"hud"})");
        REQUIRE(s.create("Hud.interface.json",other.dump(),false));
        auto hud=*s.open("Hud.interface.json");
        auto text=[](const auto& doc,const char* tail) { return doc->text+tail; };
        const auto initial=game->text;
        REQUIRE(s.edit(hud->path,text(hud," ")));
        REQUIRE(s.edit(game->path,text(game," ")));
        const auto edited=game->text;
        REQUIRE(s.editTogether({{game->path,text(game,"\n")},{room->path,text(room,"\n")}}));
        const auto grouped=game->text;
        REQUIRE(s.edit(game->path,text(game," ")));
        if (redo) {
            REQUIRE(s.undo() && s.undo() && game->text==edited);
            REQUIRE(s.close(room->path));
            // Everything after the dropped group depended on it.
            CHECK(s.historyLabel(true).empty());
            REQUIRE(s.undo() && game->text==initial);
            REQUIRE(s.redo() && game->text==edited);
        } else {
            REQUIRE(s.close(room->path,true));
            REQUIRE(s.undo() && game->text==grouped);
            // The older game edit is gone. Other documents keep their history.
            CHECK(s.historyLabel(false)=="Edit "+hud->path);
            REQUIRE(s.undo() && !hud->modified());
            REQUIRE(s.redo() && s.redo());
        }
    }
}

SCHUIMM_TEST(Editor_DefinitionScripts)
{
    using namespace visual;
    Example ex;
    auto& s=ex.session;
    const std::string file="Hud.interface.json",script="Hud.sch";
    REQUIRE(s.create(file,initialSource(Kind::Interface,"hud"),true));
    auto doc=*s.open(file);
    auto before=doc->text;
    REQUIRE(!DefinitionEdit(s,doc).script(s,"../Hud.sch","","custom"));
    REQUIRE(DefinitionEdit(s,doc).script(s,script,"","custom"));
    REQUIRE(roomSource(doc->text)["script"]==script);
    REQUIRE(behaviourIndex(inspectScript(script,s.source(script)),Kind::Interface,""));
    REQUIRE(!DefinitionEdit(s,doc).script(s,script,"","other"));
    REQUIRE(s.undo() && doc->text==before && !s.index().contains(script));
    REQUIRE(s.redo() && s.index().contains(script));
    auto src=*s.open(script);
    auto first=src->text;
    REQUIRE(DefinitionEdit(s,doc).script(s,script,"icon","choose"));
    REQUIRE(src->text.starts_with(first));
    REQUIRE(behaviourIndex(inspectScript(script,src->text),Kind::Interface,"icon"));
    REQUIRE(s.undo() && src->text==first && s.redo());
}

SCHUIMM_TEST(Editor_DefinitionProgressiveRepair)
{
    using namespace visual;
    auto demo=loadProject(path::join(ACTOR_ROOT,"ActorDemo.schuimm-project.json"));
    REQUIRE(demo);
    Session s(*demo);
    REQUIRE(s.refresh());
    for (auto file : {"Actors/Puppet/puppet.actor.json","Actors/Strider/strider.actor.json","Items/Orb/Orb.item.json"}) {
        auto doc=*s.open(file);
        auto original=roomSource(doc->text);
        bool rig=original.contains("rig"),actor=classify(file)==Kind::Actor;
        auto art=rig?"rig":"animation_resources";
        auto scale=actor?"default_scale":"scale";
        json::Json draft={{"version",1},{"id",original.at("id")},{"animations",json::Json::object()}};
        draft[art]=rig?json::Json(""):json::Json::object();
        if (actor) draft["default_facing"]="south";
        REQUIRE(s.edit(file,draft.dump()));
        DefinitionEdit edit(s,doc);
        edit.root[scale]={0,1};
        REQUIRE(!edit.commit(s));
        edit.root=draft;
        if (rig) edit.root["rig"]="missing.rig.json";
        else edit.root[art]["main"]="missing.anim.json";
        REQUIRE(!edit.commit(s));
        edit.root[art]=original.at(art);
        edit.root[scale]={-1,1};
        REQUIRE(!edit.commit(s));
        edit.root.erase(scale);
        REQUIRE(edit.commit(s));
        REQUIRE(!checkDefinition(s,file,edit.root));
        REQUIRE(s.undo() && roomSource(doc->text)==draft && s.redo());
        DefinitionEdit map(s,doc);
        auto id=actor?"idle":"glow";
        map.root["animations"][id]=original["animations"][id];
        REQUIRE(map.commit(s));
        REQUIRE(!roomSource(doc->text).contains("default_animation"));
        DefinitionEdit choose(s,doc);
        choose.root["default_animation"]="unknown";
        REQUIRE(!choose.commit(s));
        choose.root["default_animation"]=id;
        REQUIRE(choose.commit(s));
        REQUIRE(checkDefinition(s,file,roomSource(doc->text)));
        REQUIRE(!DefinitionView{}.read(s,file).elements.front().placeholder);
    }
}

SCHUIMM_TEST(Editor_DefinitionSpeechAndFontSamples)
{
    using namespace visual;
    auto demo=loadProject(path::join(ACTOR_ROOT,"ActorDemo.schuimm-project.json"));
    REQUIRE(demo);
    Session s(*demo);
    REQUIRE(s.refresh());
    auto game=*s.open(demo->game);
    auto config=roomSource(game->text);
    config.erase("speech");
    config["fonts"][0]["id"]="z_first";
    config["fonts"][0]["size"]=24;
    config["resolution"]["width"]=800;
    REQUIRE(s.edit(game->path,config.dump()));
    DefinitionView preview;
    preview.speaking=true;
    for (auto file : {"Actors/Strider/strider.actor.json","Items/Coins.item.json"}) {
        auto doc=*s.open(file);
        auto caption=[&] {
            auto scene=preview.read(s,file);
            REQUIRE(scene.elements.size()==2);
            const auto& line=scene.elements.back();
            REQUIRE(!line.placeholder && line.appearance && line.appearance->text);
            return *line.appearance->text;
        };
        auto line=caption();
        REQUIRE(line.font=="z_first" && line.outlineWidth==2 && line.maxWidth==600);
        config["speech"]={{"font","speech"},{"outline_width",4},{"color","#123456"},{"max_width",900},{"margin",50}};
        REQUIRE(s.edit(game->path,config.dump()));
        line=caption();
        REQUIRE(line.font=="speech" && line.outlineWidth==4 && line.maxWidth==700 && line.color==0x123456FFu);
        DefinitionEdit edit(s,doc);
        edit.root["speech"]={{"font","z_first"},{"outline_width",0},{"outline_color","#102030"}};
        REQUIRE(edit.commit(s));
        line=caption();
        REQUIRE(line.font=="z_first" && line.outlineWidth==0 && line.outlineColor==0x102030FFu);
        REQUIRE(line.maxWidth==700 && line.color==0x123456FFu);
        config.erase("speech");
        REQUIRE(s.edit(game->path,config.dump()));
    }
    preview.node="/fonts/0/id";
    preview.colour="#ABCDEF";
    preview.outline="#112233";
    preview.width=3;
    preview.sample="Two\nlines";
    auto named=preview.read(s,game->path).elements.front();
    REQUIRE(named.appearance && named.appearance->text);
    preview.raw=config["fonts"][0]["file"].get<std::string>();
    preview.node.clear();
    config.erase("fonts");
    REQUIRE(s.edit(game->path,config.dump()));
    auto raw=preview.read(s,game->path).elements.front();
    REQUIRE(!raw.placeholder && raw.appearance && raw.appearance->text);
    REQUIRE(raw.appearance->font==preview.raw && raw.appearance->pixels==named.appearance->pixels);
    auto sample=*raw.appearance->text;
    REQUIRE(sample.color==0xABCDEFFFu && sample.outlineColor==0x112233FFu && sample.outlineWidth==3);
    sample.font=named.appearance->text->font;
    REQUIRE(sample==*named.appearance->text && named.placement.position==raw.placement.position);
    REQUIRE(roomSource(game->text)==config);
}
