#include "Editor/Composition.h"
#include "Editor/Geometry.h"
#include "Editor/InterfacePreview.h"
#include "GamePlayer.h"
#include "Editor/Resources.h"
#include <cstdio>

int main(int argc, char** argv)
{
    const bool compose = argc == 3 && std::string_view(argv[1]) == "--compose";
    if (compose || (argc == 3 && std::string_view(argv[1]) == "--create")) {
        auto project = schuimm::editor::createProject({argv[2], "Bare", "bare",640,360,true,compose});
        if (project) {
            schuimm::editor::Session session(*project);
            if (!session.refresh() || !session.open(project->game)) return 1;
            if (compose) {
                using namespace schuimm::editor::visual;
                const std::string path = "Rooms/Start.room.json";
                auto room = session.open(path);
                Clipboard entries{
                    {"/layers",{{"id","glow"},{"position",{80,90}},{"sprite","Lantern.png"},{"opacity",0.5}}},
                    {"/objects",{{"id","marker"},{"position",{8,16}},{"depth",42}}},
                    {"/objects",{{"id","reflection"},{"position",{160,300}},{"scale",{2,1}},{"flip_x",true},
                        {"animation_resources",{{"main","Keeper.anim.json"}}},{"default_animation","idle"},
                        {"animations",{{"idle",{{"resource","main"},{"clip","steps"}}}}}}},
                    {"/actors",{{"id","visitor"},{"actor","Keeper.actor.json"},{"position",{280,290}},{"rotation",15}}}
                };
                if (!room || !Composition(session,*room,{}).apply(session,Operation::Create,entries) ||
                    !RoomEdit(*room,{}).area(session,regions,{ShapeKind::Region,true,false,{{2,3},{40,60}},{}},"entry") ||
                    !RoomEdit(*room,{}).setting(session,"camera",{{"zoom",1.25},{"position",{320,180}}}) ||
                    !RoomEdit(*room,{}).light(session,"","sun","Harbour.png",false) ||
                    !RoomEdit(*room,{}).setting(session,"light_map","sun") ||
                    !RoomEdit(*room,{}).setting(session,"scale_map",{{"type","linear"},{"points",{
                        {{"y",0},{"scale",0.7}},{{"y",360},{"scale",1.1}}}}}) ||
                    !session.saveAll() || !session.close(path) || !session.open(path)) return 1;
                const std::string ui="Overlay.interface.json";
                if (!session.create(ui,R"({"version":1,"id":"overlay","visible":false})",true)) return 1;
                auto overlay=session.open(ui);
                entries[0].value["id"]="overlay_glow";
                entries[2].value["id"]="overlay_reflection";
                entries[1].value.erase("depth");
                entries[1].value["id"]="thumbnail";
                if (!overlay || !Composition(session,*overlay,{}).apply(session,Operation::Create,{entries[0],entries[2],entries[1]}) ||
                    !RoomEdit(*overlay,{}).interfaceProperty(session,"position",{-2.5,20}) ||
                    !RoomEdit(*overlay,{}).geometry(session,"/objects/0",ShapeKind::Hit,nullptr)) return 1;
                InterfacePreview samples;
                samples.background=path;
                samples.images["thumbnail"]={"Harbour.png",{60,30}};
                auto projection=readScene(session,ui);
                samples.compose(session,projection);
                auto* thumb=projection.find("/objects/1");
                if (!thumb || !thumb->sample || !session.saveAll() || !session.close(ui) || !session.open(ui) ||
                    session.source(ui).contains("Harbour.png") || readScene(session,ui).origin()!=schuimm::Vec2(-2.5f,20)) return 1;
                auto scene = readRoom(session,path);
                auto* actor = scene.find("/actors/1");
                auto* animation = scene.find("/objects/2");
                return actor && actor->appearance && actor->placement.rotation == 15 &&
                       animation && animation->appearance && animation->placement.flipX &&
                       animation->placement.scale.x == 2 ? 0 : 1;
            }
            const auto& fields = session.model(project->game).fields;
            for (std::size_t n = 0; n < fields.size(); ++n) {
                if (fields[n].pointer == "/resolution/width")
                    return session.property(project->game, n, schuimm::editor::Change::Set, "800") &&
                           session.saveAll() ? 0 : 1;
            }
            return 1;
        }
        std::fprintf(stderr, "%s\n", project.error().message.c_str());
        return 1;
    }
    return schuimm::player::runGamePlayer(argc, argv, {"Bare", "org.schuimm.bare", "Bare", "Bare.game.json"});
}
