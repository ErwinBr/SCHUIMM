#include "Editor/Starter.h"
#include "Resource/Image/ImageEncoder.h"
#include <algorithm>
#include <cmath>

namespace schuimm::editor {
namespace {
// Original pixel artwork for the lighthouse keeper. Generate the editable PNGs
// locally so creating a project never needs the repository or a network.
struct Canvas {
    Image image;
    void box(int x, int y, int w, int h, unsigned rgb)
    {
        for (int j=std::max(y,0); j<std::min(image.height(),y+h); ++j) {
            for (int i=std::max(x,0); i<std::min(image.width(),x+w); ++i) {
                auto p = image.pixels().subspan(j*image.rowStride()+4*i,4);
                for (int c=0;c<3;++c) p[c] = static_cast<std::uint8_t>(rgb >> (16-8*c));
                p[3] = 255;
            }
        }
    }
    void disc(int x,int y,int r,unsigned colour)
    {
        for (int j=-r;j<=r;++j) {
            const int dx = static_cast<int>(std::sqrt(r*r-j*j));
            box(x-dx,y+j,2*dx+1,1,colour);
        }
    }
};
}

Status starter(const NewProject& options, json::Json& game, json::Json& room, std::map<std::string,std::string>& files)
{
    if (options.width != 640 || options.height != 360)
        return makeError(ErrorCode::InvalidArgument, "Starter Adventure uses a 640 × 360 scene.");
    auto stem = "Game"+options.id.substr(0,60);
    auto label = options.id;
    std::replace(label.begin(),label.end(),'_','-');
    game["export"] = {{"name",options.name},{"identifier","org.example.game-"+label.substr(0,52)},
                       {"icon","Beacon.png"},{"file",stem}};
    room["layers"] = {{{"id","harbour"},{"sprite","Harbour.png"},{"position",{0,0}}}};
    room["objects"] = {{{"id","lantern"},{"sprite","Lantern.png"},{"position",{482,206}},
                         {"pivot",{32,80}},{"interactive",true}}};
    room["actors"] = {{{"id","keeper"},{"actor","Keeper.actor.json"},{"position",{188,294}}}};
    room["navigation"]["walkable_areas"] = {{{"id","pier"},{"points",{{32,255},{608,255},{608,338},{32,338}}}}};
    files["Keeper.actor.json"] = R"({
    "version": 1, "id": "keeper_model",
    "animation_resources": {"main":"Keeper.anim.json"},
    "animations": {
        "idle":{"south":{"resource":"main","clip":"rest"},"fallback":"south"},
        "walk":{"south":{"resource":"main","clip":"steps"},"fallback":"south"}
    },
    "default_animation":"idle", "default_facing":"south",
    "movement":{"speed":110,"walk_animation":"walk","idle_animation":"idle"}
})";
    files["Keeper.sprites.json"] = R"({
    "version":1, "pages":{"main":"Keeper.png"},
    "sprites":{
        "still":{"page":"main","source":[0,0,44,68],"pivot":[22,68]},
        "step":{"page":"main","source":[44,0,44,68],"pivot":[22,68]}
    }
})";
    files["Keeper.anim.json"] = R"({
    "version":1, "spritesheets":{"keeper":"Keeper.sprites.json"},
    "clips":{
        "rest":{"fps":1,"loop":true,"frames":[{"sheet":"keeper","sprite":"still"}]},
        "steps":{"fps":6,"loop":true,"frames":[{"sheet":"keeper","sprite":"step"},{"sheet":"keeper","sprite":"still"}]}
    }
})";
    files["Scripts/Game.sch"] = R"(# Click the pier to walk. Click the lantern to collect it.
func start_game():
	change_room(start)

func mouse_pressed(button: MouseButton, position: vec2, target: entity):
	if button != MouseButton.LEFT:
		return
	if is_valid(target) and target == lantern:
		walk_to(keeper, vec2(482, 262))
		set_visible(lantern, False)
		print("The keeper has the lantern.")
	else:
		walk_to(keeper, position)
)";
    files["Artwork.txt"] = "Original SCHUIMM Starter Adventure artwork and example scripts. CC0 1.0 Universal.\nhttps://creativecommons.org/publicdomain/zero/1.0/\n";
    auto draw = [&](std::string name,int width,int height,auto paint) -> Status {
        auto image = Image::create({width,height});
        if (!image) return std::unexpected(image.error());
        Canvas canvas{std::move(*image)};
        paint(canvas);
        auto png = encodePng(canvas.image);
        if (!png) return std::unexpected(png.error());
        files[name].assign(reinterpret_cast<const char*>(png->data()),png->size());
        return {};
    };
    if (auto s=draw("Harbour.png",640,360,[](Canvas& c) {
        for (int y=0;y<180;y+=4)
            c.box(0,y,640,4,0x362b60u+unsigned(y)*0x10000u+unsigned(y/2)*0x100u);
        c.disc(350,131,45,0xffdb9a);
        for (int i=0;i<50;++i) c.box((i*137)%640,(i*71)%98,2,2,0xffedcc);
        c.box(0,160,640,90,0x23627b);
        for (int i=0;i<130;++i) c.box((i*163)%640,162+(i*29)%80,12+i%21,2,0x39899b);
        for (int i=0;i<13;++i) c.box(310+(i*23)%40,162+i*6,56-i*3,3,0xffb67d);
        for (int x : {0,530}) for (int i=0;i<126;i+=12)
            c.box(x+i,100+(i*19)%54,16,70-(i*19)%54,0x272645);
        c.box(0,244,640,116,0x251d31);
        for (int y=248;y<360;y+=16) for (int x=-y%91;x<640;x+=116) {
            c.box(x,y,114,14,0x623f4e); c.box(x,y,114,2,0x976054); c.box(x+6,y+5,3,3,0x322438);
        }
        for (int x : {36,118,478,584}) {
            c.box(x-6,202,20,50,0x39263b); c.box(x-8,198,24,6,0xc17a57);
        }
    }); !s) return s;
    if (auto s=draw("Keeper.png",88,68,[](Canvas& c) {
        for (int x : {0,44}) {
            c.box(x+9,50,10,18,0x14162e); c.box(x+25,50,10,x ? 12 : 18,0x14162e);
            c.box(x+5,28,34,29,0xf79039); c.box(x+2,33,6,18,0xffc253);
            c.box(x+20,29,3,28,0x984147); c.box(x+10,9,24,22,0xffd697);
            c.box(x+14,16,4,5,0x26223e); c.box(x+26,16,4,5,0x26223e);
            c.box(x+8,22,28,9,0xf3ebce); c.box(x+9,2,26,10,0x27758a);
            c.box(x+4,9,36,5,0x1e455d); c.box(x+7,30,30,5,0x49b6a8);
        }
    }); !s) return s;
    auto lamp = [](Canvas& c,int scale) {
        auto box = [&](int x,int y,int w,int h,unsigned colour) { c.box(x*scale,y*scale,w*scale,h*scale,colour); };
        const int offset = scale == 1 ? 14 : 0;
        box(21,offset+4,22,17,0x231e35); box(24,offset+7,16,12,0xffb452);
        box(11,offset+16,42,43,0x32213a); box(15,offset+22,34,31,0xff8938);
        box(21,offset+25,22,25,0xffdd66); box(27,offset+30,10,17,0xffffbf);
        box(7,offset+16,50,4,0x432741); box(7,offset+56,50,5,0x432741);
    };
    if (auto s=draw("Lantern.png",64,80,[&](Canvas& c){ lamp(c,1); }); !s) return s;
    return draw("Beacon.png",512,512,[&](Canvas& c){
        c.box(0,0,512,512,0x21395e); c.disc(256,256,236,0x46aaae); lamp(c,8);
    });
}
} // namespace schuimm::editor
