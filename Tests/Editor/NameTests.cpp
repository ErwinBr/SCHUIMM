// The names the editor suggests and refuses for entities, compared with the game compiler.
#include "Adventure/AdventureInterface.h"
#include "Adventure/GameBuild.h"
#include "Editor/Composition.h"
#include "Editor/Definitions.h"
#include "Editor/Geometry.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Resource/AssetLocator.h"
#include "Script/Compiler/Compiler.h"
#include "Script/Compiler/Lexer.h"
#include "TestFramework.h"

#include <chrono>
#include <cstdio>

using namespace schuimm;
using namespace schuimm::editor;
using json::Json;

namespace {
Project adventureProject()
{
    const auto dir = path::join(EDITOR_TEST_ROOT,"names-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    REQUIRE(fs::createDirectory(dir,true));
    auto project = createProject({dir,"Names","names",640,360,true,true});
    REQUIRE(project);
    return *project;
}

void copy(const Session& session, const std::string& from, const std::string& to)
{
    auto data = fs::readFile(session.absolute(from));
    REQUIRE(data && fs::writeFileAtomically(session.absolute(to),*data));
}

void write(const Session& session, const std::string& file, const Json& root)
{
    const auto text = root.dump();
    REQUIRE(fs::writeFileAtomically(session.absolute(file),std::as_bytes(std::span(text))));
}

bool compiles(const std::string& name)
{
    script::SourceFile source("Main.sch","func main():\n\tpass\n");
    script::CompileOptions options;
    options.interfaces = {&adventure::adventureInterface()};
    options.externals = {{name,script::ScriptType::Object,{}}};
    return script::compile(source,options).success;
}

bool builds(const Session& session)
{
    const auto game = AssetPath::parse(session.project().game);
    auto locator = AssetLocator::create(session.project().assetRoot());
    REQUIRE(game && locator);
    auto build = adventure::compileGame(*locator,*game,true,nullptr);
    if (!build) std::fprintf(stderr,"%s\n",build.error().message.c_str());
    else for (const auto& entry : (*build)->result.diagnostics.all()) std::fprintf(stderr,"%s\n",entry.message.c_str());
    return build && (*build)->result.success;
}
const std::string start = "Rooms/Start.room.json";
} // namespace

SCHUIMM_TEST(Names_MatchTheCompiler)
{
    std::vector<std::string> names{"","2nd","two words","caf\xc3\xa9","str","len","append","insert","remove_at","clear","copy",
                                   "range","array","self","main","dummy","lamp","_2nd","Actor","actor_2","new_object","new_layer"};
    for (const auto& [word,kind] : script::keywords()) names.emplace_back(word);
    for (int i = 0; i <= static_cast<int>(script::ScriptType::Layer); ++i)
        names.emplace_back(script::toString(static_cast<script::ScriptType>(i)));
    for (const auto* api : {&script::coreInterface(),&adventure::adventureInterface()}) {
        for (const auto& function : api->functions) names.push_back(function.name);
        for (const auto& declaration : api->enums) names.push_back(declaration.name);
    }
    for (const auto& name : names) {
        // The script above declares main itself, which is no property of the name.
        const bool accepted = name == "main" || compiles(name);
        if (entityNameProblem(name).empty() != accepted) std::fprintf(stderr,"Name '%s'\n",name.c_str());
        CHECK(entityNameProblem(name).empty() == accepted);
    }
    for (const auto* name : {"actor","object","layer","room","item","interface"}) CHECK(!entityNameProblem(name).empty());
}

SCHUIMM_TEST(Names_SuggestionsBuild)
{
    using namespace visual;
    Session session(adventureProject());
    for (const auto* image : {"lamp","object","layer","start","start_game","room hall","2nd"})
        copy(session,"Lantern.png",std::string(image) + ".png");
    for (const auto* actor : {"dummy","actor"}) copy(session,"Keeper.actor.json",std::string(actor) + ".actor.json");
    write(session,"Overlay.interface.json",{{"version",1},{"id","overlay"}});
    REQUIRE(session.refresh());
    REQUIRE(session.enrol("Overlay.interface.json",true));
    REQUIRE(builds(session));

    const auto place = [&](const std::string& file, const std::string& group, Form form, const std::string& source,
                           const std::string& expected) {
        session.validate();
        auto doc = *session.open(file);
        Composition transaction(session,doc,{});
        const auto id = transaction.suggest(session,group,form,source);
        if (id != expected) std::fprintf(stderr,"%s suggested for %s\n",id.c_str(),source.c_str());
        CHECK(id == expected);
        Json value{{"id",id},{"position",{10,20}}};
        if (form == Form::Actor) value["actor"] = source;
        else if (form == Form::Sprite) value["sprite"] = source;
        else if (form == Form::Animated) {
            value["animation_resources"] = {{"main",source}};
            value["animations"] = {{"idle",{{"resource","main"},{"clip","steps"}}}};
            value["default_animation"] = "idle";
        }
        REQUIRE(transaction.apply(session,visual::Operation::Create,{{group,value}}));
    };
    // The first of each kind, from files named after it and without artwork.
    place(start,"/actors",Form::Actor,"dummy.actor.json","dummy");
    place(start,"/actors",Form::Actor,"dummy.actor.json","dummy_2");
    place(start,"/actors",Form::Actor,"actor.actor.json","actor_2");
    place(start,"/layers",Form::Sprite,"lamp.png","lamp");
    place(start,"/objects",Form::Sprite,"lamp.png","lamp_2");
    place(start,"/objects",Form::Sprite,"object.png","object_2");
    place(start,"/layers",Form::Sprite,"layer.png","layer_2");
    place(start,"/objects",Form::Animated,"Keeper.anim.json","Keeper");
    place(start,"/objects",Form::Marker,{},"new_object");
    place(start,"/objects",Form::Marker,{},"new_object_2");
    // Names of the room, of a script function, and that are no identifiers as they are.
    place(start,"/layers",Form::Sprite,"start.png","start_2");
    place(start,"/layers",Form::Sprite,"start_game.png","start_game_2");
    place(start,"/layers",Form::Sprite,"room hall.png","room_hall");
    place(start,"/layers",Form::Sprite,"2nd.png","_2nd");
    // An interface shares the names of the rooms.
    place("Overlay.interface.json","/layers",Form::Sprite,"lamp.png","lamp_3");
    place("Overlay.interface.json","/objects",Form::Marker,{},"new_object_3");
    place("Overlay.interface.json","/objects",Form::Sprite,"object.png","object_3");
    REQUIRE(session.saveAll());
    CHECK(builds(session));
}

SCHUIMM_TEST(Names_ReservedAreRefused)
{
    using namespace visual;
    Session session(adventureProject());
    write(session,"Overlay.interface.json",{{"version",1},{"id","overlay"}});
    write(session,"Coin.item.json",{{"version",1},{"id","coin"},{"sprite","Lantern.png"}});
    REQUIRE(session.refresh());
    const auto refused = [](const auto& result) {
        return !result && result.error().message.contains("reserved word");
    };
    auto room = *session.open(start);
    const auto original = room->text;
    for (const auto* group : {"/layers","/objects","/actors"}) {
        Json value{{"id","actor"},{"position",{0,0}}};
        if (group == std::string("/actors")) value["actor"] = "Keeper.actor.json";
        else value["sprite"] = "Lantern.png";
        CHECK(refused(Composition(session,room,{}).apply(session,visual::Operation::Create,{{group,value}})));
        Selection first;
        first.selected = {std::string(group) + "/0"};
        CHECK(refused(Composition(session,room,first).apply(session,visual::Operation::Update,{},{{"id","object"}})));
        CHECK(Composition(session,room,first).apply(session,visual::Operation::Update,{},{{"id","object_7"}}));
        REQUIRE(session.undo());
    }
    CHECK(room->text == original);

    // Any other edit still works on an element that has such a name already.
    auto broken = roomSource(original);
    broken["objects"][0]["id"] = "object";
    REQUIRE(session.edit(start,broken.dump()));
    Selection lantern;
    lantern.selected = {"/objects/0"};
    CHECK(Composition(session,room,lantern).apply(session,visual::Operation::Update,{},{{"opacity",0.5}}));
    REQUIRE(session.undo() && session.undo());

    auto overlay = *session.open("Overlay.interface.json");
    CHECK(refused(RoomEdit(overlay,{}).interfaceProperty(session,"id","interface")));
    CHECK(RoomEdit(overlay,{}).interfaceProperty(session,"id","panel"));

    auto coin = *session.open("Coin.item.json");
    DefinitionEdit item(session,coin);
    item.root["id"] = "item";
    CHECK(refused(item.commit(session)));
    item.root["id"] = "gold";
    CHECK(item.commit(session));

    const auto set = [&](const std::string& file, const std::string& pointer, const std::string& id) {
        const auto& fields = session.model(file).fields;
        const auto at = std::ranges::find(fields,pointer,&Field::pointer);
        REQUIRE(at != fields.end());
        return session.property(file,static_cast<std::size_t>(at - fields.begin()),Change::Set,quote(id));
    };
    CHECK(refused(set(start,"/id","room")));
    CHECK(refused(set(start,"/objects/0/id","object")));
    CHECK(refused(session.duplicate(start,"Rooms/Other.room.json","room")));
    CHECK(session.duplicate(start,"Rooms/Other.room.json","other"));

    // Scripts never name areas and actor resources.
    CHECK(set(start,"/navigation/walkable_areas/0/id","object"));
    REQUIRE(session.open("Keeper.actor.json"));
    CHECK(set("Keeper.actor.json","/id","actor"));
    REQUIRE(session.saveAll());
    CHECK(builds(session));
}
