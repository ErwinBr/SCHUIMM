#include "Editor/Sheets.h"
#include "Animation/SpriteSheetLoader.h"
#include <algorithm>
#include <charconv>
#include <cmath>

namespace schuimm::editor::visual {
using json::Json;
using Ptr=Json::json_pointer;
namespace {
constexpr int maxCells=int(animation::maxSpritesPerSheet);
auto reject(std::string why) { return makeError(ErrorCode::InvalidArgument,std::move(why)); }

const Json* member(const Json& object,const char* key)
{
    return object.is_object() && object.contains(key) && !object.at(key).is_null() ? &object.at(key) : nullptr;
}
std::string escaped(const std::string& key)
{
    std::string out;
    for (char c : key) {
        if (c=='~') out+="~0";
        else if (c=='/') out+="~1";
        else out+=c;
    }
    return out;
}
std::string key(const char* group,const std::string& name) { return std::string(group)+"/"+escaped(name); }
std::string gridKey(int index) { return std::string(sheetGrids)+"/"+std::to_string(index); }

// Whole pixels are written without a fraction, others with the shortest decimal that reads back
// as the same float.
Json coordinate(float value)
{
    double scale=1;
    for (int digits=0;digits<=6;++digits,scale*=10) {
        const double rounded=std::round(double(value)*scale)/scale;
        if (float(rounded)!=value) continue;
        return digits ? Json(rounded) : Json(std::int64_t(rounded));
    }
    return double(value);
}
Json pointOf(Vec2 p) { return Json::array({coordinate(p.x),coordinate(p.y)}); }
Json rectOf(RectI r) { return Json::array({r.x,r.y,r.width,r.height}); }

const json::Decoder plain("Spritesheet");
std::optional<Vec2> point(const Json* value)
{
    Vec2 out;
    if (!value || !plain.readPoint(*value,"",out)) return {};
    return out;
}
// The readable coordinate of a possibly malformed point.
float coordinateAt(const Json* value,std::size_t i,float fallback)
{
    float out=0;
    if (!value || !value->is_array() || value->size()!=2 || !plain.readCoordinate((*value)[i],"",out)) return fallback;
    return out;
}
std::optional<int> integer(const Json* value,int minimum,int maximum=Image::maxDimension)
{
    int out=0;
    if (!value || !plain.readInteger(*value,"",minimum,maximum,out)) return {};
    return out;
}
std::optional<std::array<int,2>> pair(const Json* value,int minimum)
{
    if (!value || !value->is_array() || value->size()!=2) return {};
    auto a=integer(&(*value)[0],minimum),b=integer(&(*value)[1],minimum);
    if (!a || !b) return {};
    return std::array{*a,*b};
}
std::optional<RectI> rectangle(const Json* value)
{
    if (!value || !value->is_array() || value->size()!=4) return {};
    std::array<int,4> n{};
    for (std::size_t i=0;i<4;++i) {
        auto part=integer(&(*value)[i],i<2?0:1);
        if (!part) return {};
        n[i]=*part;
    }
    return RectI{n[0],n[1],n[2],n[3]};
}

// --- Validation ---------------------------------------------------------------------------
// The runtime decoder reports its first error only. Each entry is therefore decoded on its own, in
// a sheet with one page of the actual size, and the parts of an entry one at a time. An issue's id
// says what is wrong, so that an edit may leave what was already broken, but add nothing.
struct Checker {
    std::map<std::string,Extent2D> sizes; // Page name -> size, the largest image when unreadable.
    std::vector<SheetIssue>& out;

    static constexpr auto prefix="Entry.sprites.json: ";
    // Empty when the entry is valid, otherwise "<path>: <reason>".
    static std::string decode(const Json& sheet,const std::vector<Extent2D>& pages)
    {
        const auto text=sheet.dump();
        auto result=animation::decodeSpriteSheet(std::as_bytes(std::span(text)),"Entry.sprites.json",
            [&](const AssetPath& p)->Result<Extent2D> {
                std::size_t i=0;
                const std::string name(p.view());
                std::from_chars(name.data()+1,name.data()+name.size(),i);
                return pages.at(i);
            });
        if (result) return {};
        auto why=result.error().message;
        if (why.starts_with(prefix)) why.erase(0,std::char_traits<char>::length(prefix));
        return why;
    }
    std::string decode(Json grids,Json sprites,bool largest) const
    {
        Json sheet{{"version",1},{"pages",Json::object()},{"grids",std::move(grids)},{"sprites",std::move(sprites)}};
        std::vector<Extent2D> list;
        auto page=[&](const std::string& name,Extent2D size) {
            sheet["pages"][name]="p"+std::to_string(list.size())+".png";
            list.push_back(size);
        };
        constexpr Extent2D most{Image::maxDimension,Image::maxDimension};
        for (const auto& [name,size] : sizes) {
            if (list.size()+1>=animation::maxSpriteSheetPages) break;
            page(name,largest ? most : size);
        }
        // A page name no other entry has: the anchor of fields that are checked on their own.
        page(anchor(),most);
        sheet["sprites"][anchor()]={{"page",anchor()},{"source",{0,0,1,1}}};
        return decode(sheet,list);
    }
    std::string anchor_="_";
    const std::string& anchor() const { return anchor_; }

    void add(const std::string& key,const std::string& id,std::string message)
    {
        out.push_back({key,key+":"+id,std::move(message)});
    }
    static std::string reason(const std::string& why,const std::string& path)
    {
        auto text=why.starts_with(path) ? why.substr(path.size()) : why;
        while (!text.empty() && (text.front()=='.' || text.front()==':' || text.front()==' ')) text.erase(0,1);
        return text;
    }
    // Checks every field of `entry` within a valid entry. `wrap` places it in a sheet.
    template<class Wrap> void fields(const std::string& key,const std::string& where,const Json& entry,const Json& valid,
                                     std::initializer_list<const char*> needed,const std::set<std::string>& skip,Wrap wrap)
    {
        auto check=[&](const std::string& name,const Json& candidate,const std::string& value) {
            const auto path=json::member(where,name);
            const auto why=wrap(candidate);
            if (why.starts_with(path) && (why.size()==path.size() || why[path.size()]==':' || why[path.size()]=='['))
                add(key,name+"="+value,reason(why,where));
        };
        for (const char* name : needed) if (!member(entry,name) && !skip.contains(name)) {
            auto candidate=valid;
            candidate.erase(name);
            check(name,candidate,"");
        }
        for (const auto& [name,value] : entry.items()) {
            if (skip.contains(name)) continue;
            auto candidate=valid;
            candidate[name]=value;
            check(name,candidate,value.dump());
        }
    }
    void grid(const Json& entry,int index,std::map<std::string,std::string>& names)
    {
        const auto key=gridKey(index);
        const std::string at="grids[0]";
        if (!entry.is_object()) { add(key,"type="+entry.dump(),"A grid must be an object."); return; }
        const Json valid{{"page",anchor()},{"origin",{0,0}},{"cell_size",{1,1}},{"columns",1},{"rows",1},{"names",{nullptr}}};
        auto wrap=[&](const Json& candidate){return decode(Json::array({candidate}),Json::object(),true);};
        const auto start=out.size();
        fields(key,at,entry,valid,{"page","origin","cell_size","columns","rows"},{"names","pivots"},wrap);
        const bool readable=out.size()==start;
        const Json* list=member(entry,"names");
        if (!list || !list->is_array()) add(key,"names="+(list ? list->dump() : ""),"names: expected an array.");
        std::set<std::string> cells;
        if (list && list->is_array()) for (std::size_t i=0;i<list->size();++i) {
            const auto& name=(*list)[i];
            if (name.is_null()) continue;
            const auto cell=cellKey(index,int(i));
            if (!name.is_string() || !json::isValidIdentifier(name.get<std::string>())) {
                // Identified by its text, not its place: a resize may move the cell.
                out.push_back({cell,key+":name="+name.dump(),"Invalid sprite name "+name.dump()+
                    ". Use letters, digits and '_', not starting with a digit."});
                continue;
            }
            const auto text=name.get<std::string>();
            cells.insert(text);
            unique(text,cell,names);
        }
        if (const Json* own=member(entry,"pivots")) {
            if (!own->is_object()) add(key,"pivots="+own->dump(),"pivots: expected an object of sprite names.");
            else for (const auto& [name,value] : own->items()) {
                if (!cells.contains(name)) {
                    add(key,"pivots."+name,"pivots."+name+": no cell of this grid is named '"+name+"'.");
                    continue;
                }
                Vec2 pivot;
                if (auto status=plain.readPoint(value,"pivots."+name,pivot); !status)
                    add(key,"pivots."+name+"="+value.dump(),reason(status.error().message,"Spritesheet: "));
            }
        }
        if (!readable) return;
        // The geometry as a whole, on the actual page. The names only count.
        auto shape=entry;
        shape.erase("pivots");
        shape["names"]=Json::array({nullptr});
        auto why=decode(Json::array({shape}),Json::object(),false);
        if (why.starts_with(at+":")) add(key,"extent:"+stringAt(entry,"page"),reason(why,at));
        else if (list && list->is_array()) {
            const auto count=std::int64_t(entry.at("columns").get<int>())*entry.at("rows").get<int>();
            if (count!=std::int64_t(list->size()))
                add(key,"count","names: expected "+std::to_string(count)+" names (columns × rows, null for an unused cell), found "+
                    std::to_string(list->size())+".");
        }
    }
    void unique(const std::string& name,const std::string& key,std::map<std::string,std::string>& names)
    {
        auto [first,added]=names.emplace(name,key);
        if (!added) out.push_back({key,"duplicate="+name,"Duplicate sprite name '"+name+"'."});
    }
    void sprite(const std::string& name,const Json& entry)
    {
        const auto key=visual::key(sheetSprites,name);
        if (!json::isValidIdentifier(name)) {
            add(key,"name","Invalid sprite name '"+name+"'. Use letters, digits and '_', not starting with a digit.");
            return;
        }
        if (!entry.is_object()) { add(key,"type="+entry.dump(),"A sprite must be an object."); return; }
        const auto at="sprites."+name;
        const Json valid{{"page",anchor()},{"source",{0,0,1,1}}};
        const auto start=out.size();
        fields(key,at,entry,valid,{"page","source"},{},
               [&](const Json& candidate){return decode(Json::array(),Json{{name,candidate}},true);});
        if (out.size()!=start) return;
        const auto why=decode(Json::array(),Json{{name,entry}},false);
        if (!why.empty()) add(key,"bounds:"+stringAt(entry,"page"),reason(why,at));
    }
    // Finds the broken sprites with few decodes: one pass over small blocks, most of which are
    // sound. Halving the whole list instead would decode it again for every level.
    void sprites(const std::vector<std::pair<std::string,const Json*>>& list,std::size_t begin,std::size_t end)
    {
        if (begin==end) return;
        if (end-begin==1) { sprite(list[begin].first,*list[begin].second); return; }
        constexpr std::size_t block=32;
        if (end-begin>block) {
            for (auto i=begin;i<end;i+=block) sprites(list,i,std::min(i+block,end));
            return;
        }
        Json group=Json::object();
        for (auto i=begin;i<end;++i) group[list[i].first]=*list[i].second;
        if (decode(Json::array(),std::move(group),false).empty()) return;
        const auto middle=begin+(end-begin)/2;
        sprites(list,begin,middle);
        sprites(list,middle,end);
    }
};

std::vector<SheetIssue> issuesOf(const Json& root,const std::map<std::string,Extent2D>& images)
{
    std::vector<SheetIssue> out;
    Checker check{{},out};
    if (!root.is_object()) return {{"","root","The spritesheet is not a readable JSON object."}};
    auto general=[&](const std::string& id,std::string message){out.push_back({"",id,std::move(message)});};
    int version=0;
    if (auto status=plain.readVersion(root,"spritesheet",1,1,version); !status) general("version",status.error().message);
    for (const auto& [name,value] : root.items())
        if (name!="version" && name!="pages" && name!="grids" && name!="sprites") general("unknown:"+name,name+": unknown property");
    const Json* pages=member(root,"pages");
    const Json* grids=member(root,"grids");
    const Json* sprites=member(root,"sprites");
    if (pages && !pages->is_object()) general("pages","pages: expected an object.");
    if (grids && !grids->is_array()) general("grids","grids: expected an array.");
    if (sprites && !sprites->is_object()) general("sprites","sprites: expected an object.");
    std::size_t cells=0;
    if (pages && pages->is_object()) {
        if (pages->size()>animation::maxSpriteSheetPages)
            general("pages:count","A spritesheet has at most "+std::to_string(animation::maxSpriteSheetPages)+" pages.");
        for (const auto& [name,value] : pages->items()) {
            const auto key=visual::key(sheetPages,name);
            const auto image=value.is_string() ? value.get<std::string>() : "";
            const auto found=images.find(image);
            if (!json::isValidIdentifier(name)) {
                out.push_back({key,"page:"+name,"Invalid page name '"+name+"'. Use letters, digits and '_', not starting with a digit."});
                continue;
            }
            const bool readable=found!=images.end() && !found->second.isEmpty();
            check.sizes[name]=readable ? found->second : Extent2D{Image::maxDimension,Image::maxDimension};
            std::optional<AssetPath> asset;
            if (auto status=plain.readAssetPath(value,"image",asset); !status)
                out.push_back({key,"image="+value.dump(),Checker::reason(status.error().message,"Spritesheet: ")});
            else if (!readable) out.push_back({key,"image="+value.dump(),
                found==images.end() ? "Missing image "+image+"." : "Unreadable image "+image+"."});
        }
    }
    while (check.sizes.contains(check.anchor_) || (sprites && sprites->is_object() && sprites->contains(check.anchor_)))
        check.anchor_+="_";
    std::map<std::string,std::string> names;
    if (grids && grids->is_array()) {
        if (grids->size()>animation::maxSpriteSheetGrids)
            general("grids:count","A spritesheet has at most "+std::to_string(animation::maxSpriteSheetGrids)+" grids.");
        for (std::size_t i=0;i<grids->size() && i<animation::maxSpriteSheetGrids;++i) check.grid((*grids)[i],int(i),names);
    }
    cells=names.size();
    if (sprites && sprites->is_object()) {
        cells+=sprites->size();
        std::vector<std::pair<std::string,const Json*>> list;
        for (const auto& [name,value] : sprites->items()) {
            check.unique(name,visual::key(sheetSprites,name),names);
            list.emplace_back(name,&value);
        }
        if (list.size()<animation::maxSpritesPerSheet) check.sprites(list,0,list.size());
    }
    if (cells>animation::maxSpritesPerSheet)
        general("sprites:count","A spritesheet has at most "+std::to_string(animation::maxSpritesPerSheet)+" sprites.");
    return out;
}

std::map<std::string,Extent2D> imageSizes(const Session& owner)
{
    std::map<std::string,Extent2D> out;
    for (const auto& [name,entry] : owner.index()) if (entry.kind==Kind::Image) out.emplace(name,entry.dimensions);
    return out;
}
// What a sheet that is merely unfinished still needs. The runtime refuses it, the editor does not.
std::string missingParts(const Json& root)
{
    const Json* pages=member(root,"pages");
    if (!pages || pages->empty()) return "Add a texture page to start this spritesheet.";
    const Json* sprites=member(root,"sprites");
    if (sprites && !sprites->empty()) return {};
    if (const Json* grids=member(root,"grids"); grids && grids->is_array())
        for (const auto& grid : *grids) if (const Json* names=member(grid,"names"); names && names->is_array())
            for (const auto& name : *names) if (!name.is_null()) return {};
    return "Add a sprite, or name a grid cell, to finish this spritesheet.";
}
void eachName(const Json& root,const std::function<void(const std::string&,const std::string&)>& use)
{
    if (const Json* grids=member(root,"grids"); grids && grids->is_array())
        for (std::size_t g=0;g<grids->size();++g) if (const Json* names=member((*grids)[g],"names"); names && names->is_array())
            for (std::size_t i=0;i<names->size();++i)
                if ((*names)[i].is_string()) use((*names)[i].get<std::string>(),cellKey(int(g),int(i)));
    if (const Json* sprites=member(root,"sprites"); sprites && sprites->is_object())
        for (const auto& entry : sprites->items()) use(entry.key(),key(sheetSprites,entry.key()));
}
std::map<std::string,int> nameCounts(const Json& root)
{
    std::map<std::string,int> out;
    eachName(root,[&](const auto& name,const auto&){++out[name];});
    return out;
}
int gridIndex(std::string_view key)
{
    if (!key.starts_with(std::string(sheetGrids)+"/")) return -1;
    key.remove_prefix(std::char_traits<char>::length(sheetGrids)+1);
    int index=-1;
    auto end=key.data()+key.size();
    auto parsed=std::from_chars(key.data(),end,index);
    return parsed.ec==std::errc{} && (parsed.ptr==end || *parsed.ptr=='/') ? index : -1;
}
Json* gridAt(Json& root,int index)
{
    if (!root.is_object() || !root.contains("grids") || !root["grids"].is_array() || index<0 ||
        std::size_t(index)>=root["grids"].size() || !root["grids"][std::size_t(index)].is_object()) return nullptr;
    return &root["grids"][std::size_t(index)];
}
std::string nameOf(std::string_view key,const char* group)
{
    const auto start=std::string(group)+"/";
    if (!key.starts_with(start)) return {};
    std::string out;
    for (std::size_t i=start.size();i<key.size();++i) {
        if (key[i]=='~' && i+1<key.size()) out+=key[++i]=='1' ? '/' : '~';
        else out+=key[i];
    }
    return out;
}
Json* spriteAt(Json& root,const std::string& key)
{
    const auto name=nameOf(key,sheetSprites);
    if (name.empty() || !root.is_object() || !root.contains("sprites") || !root["sprites"].is_object() ||
        !root["sprites"].contains(name) || !root["sprites"][name].is_object()) return nullptr;
    return &root["sprites"][name];
}
void dropPivot(Json& grid,const std::string& name)
{
    if (!member(grid,"pivots") || !grid["pivots"].is_object()) return;
    grid["pivots"].erase(name);
    if (grid["pivots"].empty()) grid.erase("pivots");
}
// The sprite reference objects ({"sheet","sprite"}) of an animation, rig or clip.
void eachReference(Json& root,Kind kind,const std::function<void(Json&,const std::string&)>& use)
{
    auto visit=[&](Json& entry,const std::string& pointer) {
        if (entry.is_object() && entry.contains("sheet") && entry.contains("sprite") &&
            entry["sheet"].is_string() && entry["sprite"].is_string()) use(entry,pointer);
    };
    auto list=[](Json& owner,const char* name)->Json* {
        return owner.is_object() && owner.contains(name) && owner[name].is_array() ? &owner[name] : nullptr;
    };
    if (kind==Kind::Animation && root.contains("clips") && root["clips"].is_object()) {
        for (auto& [name,clip] : root["clips"].items()) if (Json* frames=list(clip,"frames"))
            for (std::size_t i=0;i<frames->size();++i) visit((*frames)[i],"/clips/"+escaped(name)+"/frames/"+std::to_string(i));
    } else if (kind==Kind::Rig) {
        if (Json* nodes=list(root,"nodes")) for (std::size_t i=0;i<nodes->size();++i)
            if ((*nodes)[i].is_object() && (*nodes)[i].contains("sprite")) visit((*nodes)[i]["sprite"],"/nodes/"+std::to_string(i)+"/sprite");
    } else if (kind==Kind::Clip) {
        if (Json* tracks=list(root,"tracks")) for (std::size_t t=0;t<tracks->size();++t) {
            if (stringAt((*tracks)[t].is_object() ? (*tracks)[t] : Json::object(),"property")!="sprite") continue;
            if (Json* keys=list((*tracks)[t],"keyframes")) for (std::size_t i=0;i<keys->size();++i)
                if ((*keys)[i].is_object() && (*keys)[i].contains("value"))
                    visit((*keys)[i]["value"],"/tracks/"+std::to_string(t)+"/keyframes/"+std::to_string(i)+"/value");
        }
    }
}
Keys aliasesOf(const Json& root,const std::string& sheet)
{
    Keys out;
    if (const Json* sheets=member(root,"spritesheets"); sheets && sheets->is_object())
        for (const auto& [alias,file] : sheets->items()) if (file==sheet) out.insert(alias);
    return out;
}
std::string joined(const std::vector<std::string>& list,std::size_t most=4)
{
    std::string out;
    for (std::size_t i=0;i<list.size() && i<most;++i) out+=(i ? ", " : "")+list[i];
    if (list.size()>most) out+=" and "+std::to_string(list.size()-most)+" more";
    return out;
}
} // namespace

std::string cellKey(int grid,int cell) { return gridKey(grid)+"/names/"+std::to_string(cell); }
int cellIndex(std::string_view key)
{
    const auto at=key.find("/names/");
    if (gridIndex(key)<0 || at==key.npos) return -1;
    int cell=-1;
    const auto end=key.data()+key.size();
    const auto parsed=std::from_chars(key.data()+at+7,end,cell);
    return parsed.ec==std::errc{} && parsed.ptr==end ? cell : -1;
}
RectI SheetGrid::cellRect(int i) const
{
    const int column=i%columns,row=i/columns;
    return {origin[0]+column*(cell[0]+spacing[0]),origin[1]+row*(cell[1]+spacing[1]),cell[0],cell[1]};
}
RectI SheetGrid::extent() const
{
    return {origin[0],origin[1],columns*(cell[0]+spacing[0])-spacing[0],rows*(cell[1]+spacing[1])-spacing[1]};
}
std::string SheetGrid::title() const
{
    return "Grid "+std::to_string(index+1)+(placed ? " ("+std::to_string(columns)+" × "+std::to_string(rows)+")" : "");
}
const SheetPage* Sheet::page(std::string_view name) const
{
    auto it=std::ranges::find(pages,name,&SheetPage::name);
    return it==pages.end() ? nullptr : &*it;
}
const SheetGrid* Sheet::grid(std::string_view key) const
{
    const int index=gridIndex(key);
    return index>=0 && std::size_t(index)<grids.size() ? &grids[std::size_t(index)] : nullptr;
}
const SheetSprite* Sheet::sprite(std::string_view key) const
{
    auto it=std::ranges::find(sprites,key,&SheetSprite::key);
    return it==sprites.end() ? nullptr : &*it;
}
const SheetSprite* Sheet::named(std::string_view name) const
{
    auto it=std::ranges::find(sprites,name,&SheetSprite::name);
    return it==sprites.end() ? nullptr : &*it;
}
std::optional<SheetSprite> Sheet::entry(std::string_view key) const
{
    if (auto* found=sprite(key)) return *found;
    const int cell=cellIndex(key);
    const auto* owner=grid(key);
    if (cell<0 || !owner || std::size_t(cell)>=owner->names.size()) return {};
    SheetSprite out;
    out.key=key;
    out.page=owner->page;
    out.pivot=owner->pivot;
    out.grid=owner->index;
    out.cell=cell;
    if (owner->placed) out.source=owner->cellRect(cell);
    return out;
}

Sheet readSheet(const Session& owner,const std::string& path)
{
    Sheet out;
    const auto root=roomSource(owner.source(path));
    if (!root.is_object()) return out;
    out.readable=true;
    const auto images=imageSizes(owner);
    // The common case needs one decode. Only a sheet the runtime refuses is taken apart.
    const auto text=std::as_bytes(std::span(owner.source(path)));
    if (!animation::decodeSpriteSheet(text,path,[&](const AssetPath& p)->Result<Extent2D> {
            auto found=images.find(p.string());
            if (found==images.end() || found->second.isEmpty()) return makeError(ErrorCode::NotFound,"Missing image");
            return found->second;
        })) out.issues=issuesOf(root,images);
    out.incomplete=missingParts(root);
    std::map<std::string,std::string> defects;
    for (const auto& issue : out.issues) defects.try_emplace(issue.key,issue.message);
    auto defect=[&](const std::string& key){auto it=defects.find(key); return it==defects.end() ? std::string{} : it->second;};
    if (const Json* pages=member(root,"pages"); pages && pages->is_object())
        for (const auto& [name,value] : pages->items()) {
            SheetPage page{key(sheetPages,name),name,value.is_string() ? value.get<std::string>() : "",{},{}};
            if (auto found=images.find(page.image); found!=images.end()) page.size=found->second;
            page.defect=defect(page.key);
            out.pages.push_back(std::move(page));
        }
    if (const Json* grids=member(root,"grids"); grids && grids->is_array())
        for (std::size_t i=0;i<grids->size() && i<animation::maxSpriteSheetGrids;++i) {
            const auto& entry=(*grids)[i];
            SheetGrid grid;
            grid.index=int(i);
            grid.key=gridKey(grid.index);
            grid.defect=defect(grid.key);
            grid.page=stringAt(entry.is_object() ? entry : Json::object(),"page");
            auto origin=pair(member(entry,"origin"),0),cell=pair(member(entry,"cell_size"),1),spacing=pair(member(entry,"spacing"),0);
            auto columns=integer(member(entry,"columns"),1,maxCells),rows=integer(member(entry,"rows"),1,maxCells);
            grid.placed=origin && cell && columns && rows && (spacing || !member(entry,"spacing")) &&
                std::int64_t(*columns)*(*rows)<=maxCells;
            if (origin) grid.origin=*origin;
            if (cell) grid.cell=*cell;
            if (spacing) grid.spacing=*spacing;
            if (columns) grid.columns=*columns;
            if (rows) grid.rows=*rows;
            grid.pivot=point(member(entry,"pivot")).value_or(Vec2{});
            const Json* names=member(entry,"names");
            const Json* own=member(entry,"pivots");
            if (names && names->is_array()) for (std::size_t n=0;n<names->size() && n<std::size_t(maxCells);++n) {
                const auto& name=(*names)[n];
                grid.names.push_back(name.is_null() ? "" : name.is_string() ? name.get<std::string>() : name.dump());
                if (name.is_null()) continue;
                SheetSprite sprite;
                sprite.key=cellKey(grid.index,int(n));
                sprite.name=grid.names.back();
                sprite.page=grid.page;
                sprite.grid=grid.index;
                sprite.cell=int(n);
                if (grid.placed && std::int64_t(n)<std::int64_t(grid.columns)*grid.rows) sprite.source=grid.cellRect(int(n));
                sprite.ownPivot=own && own->is_object() && own->contains(sprite.name);
                sprite.pivot=sprite.ownPivot ? point(&own->at(sprite.name)).value_or(grid.pivot) : grid.pivot;
                sprite.defect=defect(sprite.key);
                out.sprites.push_back(std::move(sprite));
            }
            if (own && own->is_object()) for (const auto& [name,value] : own->items())
                if (!std::ranges::contains(grid.names,name)) grid.strayPivots.push_back(name);
            // Every cell of a readable grid can be selected, also when names are missing.
            if (grid.placed && grid.names.size()<std::size_t(grid.columns)*std::size_t(grid.rows))
                grid.names.resize(std::size_t(grid.columns)*std::size_t(grid.rows));
            out.grids.push_back(std::move(grid));
        }
    if (const Json* sprites=member(root,"sprites"); sprites && sprites->is_object())
        for (const auto& [name,value] : sprites->items()) {
            SheetSprite sprite;
            sprite.key=key(sheetSprites,name);
            sprite.name=name;
            sprite.page=stringAt(value.is_object() ? value : Json::object(),"page");
            sprite.source=rectangle(member(value,"source"));
            sprite.pivot=point(member(value,"pivot")).value_or(Vec2{});
            sprite.defect=defect(sprite.key);
            out.sprites.push_back(std::move(sprite));
        }
    return out;
}

bool hasChildren(Kind kind) { return kind==Kind::Sheet || definition(kind) || visualDocument(kind); }
RoomTree sheetTree(const Sheet& sheet)
{
    RoomTree tree;
    auto add=[&](NodeKind kind,const std::string& key,const std::string& parent,const std::string& label,bool bad) {
        tree.lookup.emplace(key,tree.rows.size());
        RoomNode node{kind,key,parent,key,label};
        node.malformed=bad;
        tree.rows.push_back(std::move(node));
    };
    std::map<int,std::vector<const SheetSprite*>> cells;
    std::map<std::string,std::vector<const SheetSprite*>> manual;
    for (const auto& sprite : sheet.sprites) {
        if (sprite.grid>=0) cells[sprite.grid].push_back(&sprite);
        else manual[sheet.page(sprite.page) ? sprite.page : ""].push_back(&sprite);
    }
    auto contents=[&](const std::string& page,const std::string& parent) {
        for (const auto& grid : sheet.grids) {
            if ((sheet.page(grid.page) ? grid.page : "")!=page) continue;
            add(NodeKind::SheetGrid,grid.key,parent,grid.title(),!grid.defect.empty());
            for (const auto* cell : cells[grid.index])
                add(NodeKind::SheetCell,cell->key,grid.key,cell->name,!cell->defect.empty());
        }
        for (const auto* sprite : manual[page])
            add(NodeKind::SheetSprite,sprite->key,parent,sprite->name,!sprite->defect.empty());
    };
    for (const auto& page : sheet.pages) {
        add(NodeKind::SheetPage,page.key,"",page.name.empty() ? "Unnamed Page" : page.name,!page.defect.empty());
        contents(page.name,page.key);
    }
    const bool orphans=!manual[""].empty() || std::ranges::any_of(sheet.grids,[&](const auto& g){return !sheet.page(g.page);});
    if (orphans) {
        add(NodeKind::Collection,sheetOrphans,"","Missing Page",true);
        contents("",sheetOrphans);
    }
    return tree;
}

SpriteUses spriteUses(const Session& owner,const std::string& sheet,const std::set<std::string>& names)
{
    SpriteUses out;
    if (names.empty()) return out;
    const auto file=sheet.substr(sheet.rfind('/')==sheet.npos ? 0 : sheet.rfind('/')+1);
    for (const auto& [path,entry] : owner.index()) {
        const auto& text=owner.source(path);
        if (entry.kind==Kind::Script) {
            for (const auto& name : names) if (text.contains("\""+name+"\"")) out.scripts.push_back({path,"",name});
            continue;
        }
        if (entry.kind!=Kind::Animation && entry.kind!=Kind::Rig && entry.kind!=Kind::Clip) continue;
        auto root=roomSource(text);
        const auto aliases=root.is_object() ? aliasesOf(root,sheet) : Keys{};
        if (auto doc=owner.documents().find(path); doc!=owner.documents().end() && (doc->second->conflict || doc->second->missing) &&
            (!aliases.empty() || entry.disk.contains(file) || text.contains(file))) out.conflicts.push_back(path);
        if (!root.is_object()) {
            // Its references cannot be read. It matters only if it may use this sheet.
            if (text.contains(file) || (text.empty() && !entry.issue.empty())) out.unreadable.push_back(path);
            continue;
        }
        if (aliases.empty()) continue;
        eachReference(root,entry.kind,[&](Json& reference,const std::string& pointer) {
            const auto name=reference["sprite"].get<std::string>();
            if (aliases.contains(reference["sheet"].get<std::string>()) && names.contains(name))
                out.uses.push_back({path,pointer,name});
        });
    }
    return out;
}

std::string freeSpriteName(const Sheet& sheet,const std::string& base)
{
    for (int i=2;;++i) {
        auto name=i==2 && !sheet.named(base) ? base : base+"_"+std::to_string(i);
        if (!sheet.named(name)) return name;
    }
}
std::vector<CellName> sequentialNames(const Sheet& sheet,int grid,std::set<int> cells,const std::string& prefix,int first,int digits)
{
    std::vector<CellName> out;
    std::map<std::string,std::string> taken;
    for (const auto& sprite : sheet.sprites)
        if (sprite.grid!=grid || !cells.contains(sprite.cell)) taken.emplace(sprite.name,sprite.grid<0 ? "a manual sprite" :
            sprite.grid==grid ? "another cell" : "grid "+std::to_string(sprite.grid+1));
    std::int64_t number=first;
    for (int cell : cells) {
        auto text=std::to_string(number++);
        if (digits>int(text.size()) && digits<=9) text.insert(0,std::size_t(digits)-text.size(),'0');
        CellName name{cell,prefix+text,{}};
        if (!json::isValidIdentifier(name.name)) name.issue="Use letters, digits and '_', not starting with a digit.";
        else if (auto it=taken.find(name.name); it!=taken.end()) name.issue="Already used by "+it->second+".";
        out.push_back(std::move(name));
    }
    return out;
}
std::array<int,2> dividedCell(Extent2D image,const std::array<int,2>& origin,const std::array<int,2>& count,const std::array<int,2>& spacing)
{
    auto divide=[](int size,int start,int cells,int gap) {
        if (cells<1 || gap<0 || start<0) return 0;
        const auto room=std::int64_t(size)-start-(std::int64_t(cells)-1)*gap;
        return room<cells ? 0 : int(room/cells);
    };
    const std::array out{divide(image.width,origin[0],count[0],spacing[0]),divide(image.height,origin[1],count[1],spacing[1])};
    return out[0] && out[1] ? out : std::array{0,0};
}
std::array<int,2> fittingCells(Extent2D image,const std::array<int,2>& origin,const std::array<int,2>& cell,const std::array<int,2>& spacing)
{
    auto fit=[](int size,int start,int width,int gap) {
        return width<1 || gap<0 || start<0 || start+width>size ? 0 : (size-start-width)/(width+gap)+1;
    };
    std::array out{fit(image.width,origin[0],cell[0],spacing[0]),fit(image.height,origin[1],cell[1],spacing[1])};
    if (!out[0] || !out[1]) return {0,0};
    out[0]=std::min(out[0],maxCells);
    out[1]=std::min(out[1],maxCells/out[0]);
    return out;
}

// --- Editing --------------------------------------------------------------------------------
SheetEdit::SheetEdit(const Session& s,std::shared_ptr<Document> d)
    : root(roomSource(d->text)),doc(std::move(d)),path(doc->path),revision(s.revision()),images(imageSizes(s)),before(root),expected(root) {}

std::optional<Extent2D> SheetEdit::sizeOf(const std::string& page) const
{
    const Json* pages=member(root,"pages");
    if (!pages || !pages->is_object()) return {};
    auto it=images.find(stringAt(*pages,page));
    if (it==images.end() || it->second.isEmpty()) return {};
    return it->second;
}
Status SheetEdit::checkPage(const std::string& page) const
{
    const Json* pages=member(root,"pages");
    if (!pages || !pages->is_object() || !pages->contains(page)) return reject("Select a texture page of this spritesheet.");
    return {};
}
Status SheetEdit::freshName(const std::string& name) const
{
    if (!json::isValidIdentifier(name)) return reject("Use letters, digits and '_' for a name, not starting with a digit.");
    if (nameCounts(root).contains(name)) return reject("This spritesheet already has a sprite named '"+name+"'.");
    return {};
}
Status SheetEdit::addPage(const std::string& name,const std::string& image)
{
    if (!root.is_object()) return reject("Repair the JSON first.");
    if (root.contains("pages") && !root["pages"].is_object() && !root["pages"].is_null()) return reject("Repair the pages in JSON first.");
    if (!json::isValidIdentifier(name)) return reject("Use letters, digits and '_' for a page name, not starting with a digit.");
    if (const Json* pages=member(root,"pages")) {
        if (pages->contains(name)) return reject("This spritesheet already has a page named '"+name+"'.");
        if (pages->size()>=animation::maxSpriteSheetPages)
            return reject("A spritesheet has at most "+std::to_string(animation::maxSpriteSheetPages)+" pages.");
    } else root["pages"]=Json::object();
    auto found=images.find(image);
    if (found==images.end()) return reject("Choose a PNG image of this project.");
    if (found->second.isEmpty()) return reject("This image cannot be read. Repair or replace the file first.");
    root["pages"][name]=image;
    return {};
}
Status SheetEdit::renamePage(const std::string& name,const std::string& next)
{
    if (auto known=checkPage(name); !known) return known;
    if (name==next) return {};
    if (!json::isValidIdentifier(next)) return reject("Use letters, digits and '_' for a page name, not starting with a digit.");
    if (root["pages"].contains(next)) return reject("This spritesheet already has a page named '"+next+"'.");
    for (Json* value : {&root,&expected}) {
        auto& pages=(*value)["pages"];
        if (!pages.is_object() || !pages.contains(name)) continue;
        pages[next]=pages[name];
        pages.erase(name);
        if (member(*value,"grids") && (*value)["grids"].is_array())
            for (auto& grid : (*value)["grids"]) if (grid.is_object() && stringAt(grid,"page")==name) grid["page"]=next;
        if (member(*value,"sprites") && (*value)["sprites"].is_object())
            for (auto& sprite : (*value)["sprites"]) if (sprite.is_object() && stringAt(sprite,"page")==name) sprite["page"]=next;
    }
    return {};
}
Status SheetEdit::setImage(const std::string& page,const std::string& image)
{
    if (auto known=checkPage(page); !known) return known;
    auto found=images.find(image);
    if (found==images.end()) return reject("Choose a PNG image of this project.");
    if (found->second.isEmpty()) return reject("This image cannot be read. Repair or replace the file first.");
    root["pages"][page]=image;
    // A smaller image may put existing entries outside the page. They stay, to be repaired.
    if (member(expected,"pages") && expected["pages"].is_object()) expected["pages"][page]=image;
    return {};
}
Status SheetEdit::removePage(const std::string& page)
{
    if (auto known=checkPage(page); !known) return known;
    for (Json* value : {&root,&expected}) {
        if (member(*value,"pages") && (*value)["pages"].is_object()) (*value)["pages"].erase(page);
        if (member(*value,"grids") && (*value)["grids"].is_array())
            for (std::size_t i=(*value)["grids"].size();i-->0;) {
                const auto& grid=(*value)["grids"][i];
                if (grid.is_object() && stringAt(grid,"page")==page) (*value)["grids"].erase(i);
            }
        if (member(*value,"sprites") && (*value)["sprites"].is_object()) {
            Keys names;
            for (const auto& [name,sprite] : (*value)["sprites"].items())
                if (sprite.is_object() && stringAt(sprite,"page")==page) names.insert(name);
            for (const auto& name : names) (*value)["sprites"].erase(name);
        }
    }
    return {};
}
Status SheetEdit::addSprite(const std::string& name,const std::string& page,RectI source,Vec2 pivot)
{
    if (auto known=checkPage(page); !known) return known;
    if (auto fresh=freshName(name); !fresh) return fresh;
    if (!member(root,"sprites")) root["sprites"]=Json::object();
    if (!root["sprites"].is_object()) return reject("Repair the sprites in JSON first.");
    Json entry{{"page",page},{"source",rectOf(source)}};
    if (!(pivot==Vec2{})) entry["pivot"]=pointOf(pivot);
    root["sprites"][name]=std::move(entry);
    return {};
}
Status SheetEdit::duplicateSprite(const std::string& name,const std::string& next)
{
    const auto from=key(sheetSprites,name);
    if (!spriteAt(root,from)) return reject("Select a manually defined sprite.");
    if (auto fresh=freshName(next); !fresh) return fresh;
    root["sprites"][next]=*spriteAt(root,from);
    return {};
}
Status SheetEdit::setSource(const std::string& sprite,RectI source)
{
    Json* entry=spriteAt(root,sprite);
    if (!entry) return reject("Select a manually defined sprite.");
    (*entry)["source"]=rectOf(source);
    return {};
}
Status SheetEdit::setPage(const std::string& key,const std::string& page)
{
    if (auto known=checkPage(page); !known) return known;
    Json* entry=cellIndex(key)<0 ? gridAt(root,gridIndex(key)) : nullptr;
    RectI bounds;
    if (entry) {
        const auto cell=pair(member(*entry,"cell_size"),1),origin=pair(member(*entry,"origin"),0);
        const auto spacing=pair(member(*entry,"spacing"),0).value_or(std::array{0,0});
        const auto columns=integer(member(*entry,"columns"),1,maxCells),rows=integer(member(*entry,"rows"),1,maxCells);
        if (origin && cell && columns && rows) {
            SheetGrid shape;
            shape.origin=*origin; shape.cell=*cell; shape.spacing=spacing; shape.columns=*columns; shape.rows=*rows;
            bounds=shape.extent();
        }
    } else {
        entry=spriteAt(root,key);
        if (!entry) return reject("Select a manually defined sprite or a grid.");
        bounds=rectangle(member(*entry,"source")).value_or(RectI{});
    }
    if (auto size=sizeOf(page); size && (std::int64_t(bounds.x)+bounds.width>size->width || std::int64_t(bounds.y)+bounds.height>size->height))
        return reject("It does not fit page '"+page+"' ("+std::to_string(size->width)+" × "+std::to_string(size->height)+").");
    (*entry)["page"]=page;
    return {};
}
Status SheetEdit::rename(const std::string& old,const std::string& next)
{
    // Another entry with the old name keeps its references.
    if (nameCounts(before)[old]==1) moved[old]=next;
    return {};
}
Status SheetEdit::renameSprite(const std::string& target,const std::string& next)
{
    if (cellIndex(target)>=0) return nameCells(gridIndex(target),{{cellIndex(target),next}});
    if (!spriteAt(root,target)) return reject("Select a sprite.");
    const auto old=nameOf(target,sheetSprites);
    if (old==next) return {};
    if (auto fresh=freshName(next); !fresh) return fresh;
    for (Json* value : {&root,&expected}) if (Json* entry=spriteAt(*value,target)) {
        auto copy=*entry;
        (*value)["sprites"].erase(old);
        (*value)["sprites"][next]=std::move(copy);
    }
    return rename(old,next);
}
Result<std::string> SheetEdit::addGrid(const std::string& page,const GridPatch& shape,Vec2 pivot)
{
    if (auto known=checkPage(page); !known) return std::unexpected(known.error());
    if (!shape.origin || !shape.cell || !shape.columns || !shape.rows) return reject("Enter the grid's origin, cell size, columns and rows.");
    if (*shape.columns<1 || *shape.rows<1 || std::int64_t(*shape.columns)*(*shape.rows)>maxCells)
        return reject("A grid has 1 to "+std::to_string(maxCells)+" cells.");
    if (!member(root,"grids")) root["grids"]=Json::array();
    if (!root["grids"].is_array()) return reject("Repair the grids in JSON first.");
    if (root["grids"].size()>=animation::maxSpriteSheetGrids)
        return reject("A spritesheet has at most "+std::to_string(animation::maxSpriteSheetGrids)+" grids.");
    Json grid{{"page",page},{"origin",*shape.origin},{"cell_size",*shape.cell},{"columns",*shape.columns},{"rows",*shape.rows}};
    if (shape.spacing && *shape.spacing!=std::array{0,0}) grid["spacing"]=*shape.spacing;
    if (!(pivot==Vec2{})) grid["pivot"]=pointOf(pivot);
    grid["names"]=Json::array();
    for (int i=0;i<*shape.columns * *shape.rows;++i) grid["names"].push_back(nullptr);
    root["grids"].push_back(std::move(grid));
    return gridKey(int(root["grids"].size())-1);
}
Result<std::vector<std::string>> SheetEdit::setGrid(int index,const GridPatch& shape)
{
    Json* grid=gridAt(root,index);
    if (!grid) return reject("Select a grid.");
    const auto oldColumns=integer(member(*grid,"columns"),1,maxCells);
    if (shape.origin) (*grid)["origin"]=*shape.origin;
    if (shape.cell) (*grid)["cell_size"]=*shape.cell;
    if (shape.spacing) (*grid)["spacing"]=*shape.spacing;
    if (shape.columns) (*grid)["columns"]=*shape.columns;
    if (shape.rows) (*grid)["rows"]=*shape.rows;
    std::vector<std::string> dropped;
    if (!shape.columns && !shape.rows) return dropped;
    const auto columns=integer(member(*grid,"columns"),1,maxCells),rows=integer(member(*grid,"rows"),1,maxCells);
    if (!columns || !rows) {
        // The other dimension still needs a repair. A value entered now has to be usable.
        if ((shape.columns && !columns) || (shape.rows && !rows)) return reject("A grid has 1 to "+std::to_string(maxCells)+" cells.");
        return dropped;
    }
    if (std::int64_t(*columns)*(*rows)>maxCells) return reject("A grid has 1 to "+std::to_string(maxCells)+" cells.");
    if (grid->contains("names") && !(*grid)["names"].is_array() && !(*grid)["names"].is_null())
        return reject("Repair the grid's names in JSON first.");
    const auto names=member(*grid,"names") ? (*grid)["names"] : Json::array();
    const auto width=std::size_t(oldColumns.value_or(*columns));
    Json next=Json::array();
    for (int i=0;i<*columns * *rows;++i) next.push_back(nullptr);
    for (std::size_t i=0;i<names.size();++i) {
        if (names[i].is_null()) continue;
        const auto column=i%width,row=i/width;
        if (column<std::size_t(*columns) && row<std::size_t(*rows)) next[row*std::size_t(*columns)+column]=names[i];
        else {
            dropped.push_back(names[i].is_string() ? names[i].get<std::string>() : names[i].dump());
            dropPivot(*grid,dropped.back());
        }
    }
    (*grid)["names"]=std::move(next);
    std::ranges::sort(dropped);
    return dropped;
}
Status SheetEdit::nameCells(int index,const std::map<int,std::string>& cells)
{
    Json* grid=gridAt(root,index);
    if (!grid || !grid->contains("names") || !(*grid)["names"].is_array()) return reject("Select grid cells.");
    auto& names=(*grid)["names"];
    Keys given;
    for (const auto& [cell,name] : cells) {
        if (cell<0 || std::size_t(cell)>=names.size()) return reject("Select grid cells. Repair the grid's number of names first.");
        if (name.empty()) continue;
        if (!json::isValidIdentifier(name)) return reject("'"+name+"' is not a sprite name. Use letters, digits and '_', not starting with a digit.");
        if (!given.insert(name).second) return reject("'"+name+"' is used for two cells.");
    }
    std::string clash;
    eachName(root,[&](const auto& name,const auto& key) {
        if (given.contains(name) && (gridIndex(key)!=index || !cells.contains(cellIndex(key)))) clash=name;
    });
    if (!clash.empty()) return reject("This spritesheet already has a sprite named '"+clash+"'.");
    for (Json* value : {&root,&expected}) {
        Json* target=gridAt(*value,index);
        if (!target || !target->contains("names") || !(*target)["names"].is_array()) continue;
        // Overrides move with their names, all at once: cells may exchange names.
        std::map<std::string,Json> pivots;
        for (const auto& [cell,name] : cells) {
            if (std::size_t(cell)>=(*target)["names"].size()) continue;
            auto& slot=(*target)["names"][std::size_t(cell)];
            const auto old=slot.is_string() ? slot.template get<std::string>() : "";
            if (old==name && !old.empty()) { continue; }
            if (!old.empty() && member(*target,"pivots") && (*target)["pivots"].is_object() && (*target)["pivots"].contains(old)) {
                if (!name.empty()) pivots[name]=(*target)["pivots"][old];
                dropPivot(*target,old);
            }
            if (value==&root && !old.empty() && !name.empty()) if (auto done=rename(old,name); !done) return done;
            slot=name.empty() ? Json() : Json(name);
        }
        for (auto& [name,pivot] : pivots) (*target)["pivots"][name]=std::move(pivot);
    }
    return {};
}
Status SheetEdit::remove(const Keys& keys)
{
    std::map<int,std::map<int,std::string>> cells;
    std::vector<int> grids;
    for (const auto& key : keys) {
        if (const auto page=nameOf(key,sheetPages); !page.empty()) continue;
        if (const int cell=cellIndex(key); cell>=0) cells[gridIndex(key)][cell]={};
        else if (const int grid=gridIndex(key); grid>=0) grids.push_back(grid);
        else if (const auto name=nameOf(key,sheetSprites); !name.empty() && member(root,"sprites") && root["sprites"].contains(name)) {
            root["sprites"].erase(name);
            if (member(expected,"sprites") && expected["sprites"].is_object()) expected["sprites"].erase(name);
        } else return reject("Select pages, grids or sprites.");
    }
    for (const auto& [grid,list] : cells) {
        if (std::ranges::contains(grids,grid)) continue;
        if (auto done=nameCells(grid,list); !done) return done;
    }
    std::ranges::sort(grids,std::greater{});
    for (int grid : grids) for (Json* value : {&root,&expected}) {
        if (!member(*value,"grids") || !(*value)["grids"].is_array() || std::size_t(grid)>=(*value)["grids"].size()) return reject("Select a grid.");
        (*value)["grids"].erase(std::size_t(grid));
    }
    for (const auto& key : keys) if (const auto page=nameOf(key,sheetPages); !page.empty())
        if (auto done=removePage(page); !done) return done;
    return {};
}
Status SheetEdit::setPivot(const Keys& keys,std::optional<float> x,std::optional<float> y)
{
    for (auto value : {x,y}) if (value && (!std::isfinite(*value) || std::abs(double(*value))>json::maxCoordinate))
        return reject("Enter pivot coordinates within ±1048576.");
    auto next=[&](const Json* old,Vec2 fallback) {
        return Vec2{x.value_or(coordinateAt(old,0,fallback.x)),y.value_or(coordinateAt(old,1,fallback.y))};
    };
    for (const auto& key : keys) {
        if (const int cell=cellIndex(key); cell>=0) {
            Json* grid=gridAt(root,gridIndex(key));
            const Json* names=grid ? member(*grid,"names") : nullptr;
            if (!names || !names->is_array() || std::size_t(cell)>=names->size() || !(*names)[std::size_t(cell)].is_string())
                return reject("Name the cell before giving it a pivot.");
            const auto name=(*names)[std::size_t(cell)].get<std::string>();
            if (member(*grid,"pivots") && !(*grid)["pivots"].is_object()) return reject("Repair the grid's pivots in JSON first.");
            const Json* own=member(*grid,"pivots");
            const Vec2 shared{coordinateAt(member(*grid,"pivot"),0,0),coordinateAt(member(*grid,"pivot"),1,0)};
            const auto value=next(own && own->contains(name) ? &own->at(name) : nullptr,shared);
            if (!own) (*grid)["pivots"]=Json::object();
            (*grid)["pivots"][name]=pointOf(value);
        } else {
            Json* entry=gridAt(root,gridIndex(key));
            if (!entry) entry=spriteAt(root,key);
            if (!entry) return reject("Select sprites or a grid.");
            (*entry)["pivot"]=pointOf(next(member(*entry,"pivot"),{}));
        }
    }
    return {};
}
Status SheetEdit::presetPivot(const Keys& keys,Vec2 fraction)
{
    for (const auto& key : keys) {
        Vec2 size;
        if (const Json* grid=gridAt(root,gridIndex(key))) {
            const auto cell=pair(member(*grid,"cell_size"),1);
            if (!cell) return reject("Repair the cell size first.");
            size={float((*cell)[0]),float((*cell)[1])};
        } else if (const Json* sprite=spriteAt(root,key)) {
            const auto source=rectangle(member(*sprite,"source"));
            if (!source) return reject("Repair the sprite's rectangle first.");
            size={float(source->width),float(source->height)};
        }
        if (auto done=setPivot({key},size.x*fraction.x,size.y*fraction.y); !done) return done;
    }
    return {};
}
Status SheetEdit::resetPivot(const Keys& keys)
{
    bool any=false;
    for (const auto& key : keys) {
        const int cell=cellIndex(key);
        Json* grid=cell<0 ? nullptr : gridAt(root,gridIndex(key));
        const Json* names=grid ? member(*grid,"names") : nullptr;
        if (!names || !names->is_array() || std::size_t(cell)>=names->size() || !(*names)[std::size_t(cell)].is_string()) continue;
        const auto name=(*names)[std::size_t(cell)].get<std::string>();
        if (const Json* own=member(*grid,"pivots"); !own || !own->is_object() || !own->contains(name)) continue;
        dropPivot(*grid,name);
        any=true;
    }
    return any ? Status{} : Status(reject("Select grid sprites that have their own pivot."));
}
Status SheetEdit::dropStrayPivots(int index)
{
    Json* grid=gridAt(root,index);
    const Json* own=grid ? member(*grid,"pivots") : nullptr;
    if (!own) return reject("This grid has no individual pivots.");
    if (!own->is_object()) { grid->erase("pivots"); return {}; }
    Keys cells,stray;
    if (const Json* names=member(*grid,"names"); names && names->is_array())
        for (const auto& name : *names) if (name.is_string()) cells.insert(name.get<std::string>());
    for (const auto& entry : own->items()) if (!cells.contains(entry.key())) stray.insert(entry.key());
    if (stray.empty()) return reject("Every individual pivot belongs to a sprite of this grid.");
    for (const auto& name : stray) dropPivot(*grid,name);
    return {};
}
std::vector<std::string> SheetEdit::removed() const
{
    const auto after=nameCounts(root);
    std::vector<std::string> out;
    for (const auto& [name,count] : nameCounts(before)) if (!after.contains(name) && !moved.contains(name)) out.push_back(name);
    return out;
}
SpriteUses SheetEdit::affected(const Session& owner) const
{
    std::set<std::string> names;
    for (auto& name : removed()) names.insert(name);
    for (const auto& [name,next] : moved) names.insert(name);
    return spriteUses(owner,path,names);
}
Status SheetEdit::commit(Session& owner,const SheetResolution& how) const
{
    if (revision!=owner.revision() || doc->path!=path || !owner.documents().contains(path) ||
        owner.documents().at(path)!=doc || !doc->model.supported || doc->missing || doc->conflict ||
        !root.is_object() || roomSource(doc->text)!=before)
        return reject("The spritesheet changed. Refresh and retry.");
    const auto known=imageSizes(owner);
    std::multiset<std::string> old;
    for (const auto& issue : issuesOf(expected,known)) old.insert(issue.id);
    const auto left=issuesOf(root,known);
    for (const auto& issue : left) {
        if (auto it=old.find(issue.id); it!=old.end()) old.erase(it);
        else return reject(issue.message);
    }
    auto edited=editedSource(*doc,root);
    if (!edited) return std::unexpected(edited.error());
    // Nothing is known to be wrong, so the runtime has to agree once the sheet has content.
    if (left.empty() && missingParts(root).empty()) {
        auto sheet=animation::decodeSpriteSheet(std::as_bytes(std::span(*edited)),path,[&](const AssetPath& p)->Result<Extent2D> {
            return known.at(p.string());
        });
        if (!sheet) return std::unexpected(sheet.error());
    }

    const auto gone=removed();
    if (!gone.empty() && !how.remove) return reject("This removes "+joined(gone)+". Confirm the removal first.");
    auto next=moved;
    const auto after=nameCounts(root);
    for (const auto& name : gone) if (auto it=how.replace.find(name); it!=how.replace.end()) {
        if (!after.contains(it->second)) return reject("Choose a sprite that stays in the spritesheet instead of '"+it->second+"'.");
        next[name]=it->second;
    }
    std::erase_if(next,[](const auto& entry){return entry.first==entry.second;});
    std::set<std::string> names(gone.begin(),gone.end());
    for (const auto& entry : next) names.insert(entry.first);
    const auto uses=spriteUses(owner,path,names);
    if (!uses.conflicts.empty()) return reject("Resolve the changes on disk to "+joined(uses.conflicts)+" first. Nothing was changed.");
    if (!uses.unreadable.empty() && !how.ignoreUnreadable)
        return reject("References in "+joined(uses.unreadable)+" cannot be checked. Repair its JSON first.");
    std::map<std::string,Json> related;
    for (const auto& use : uses.uses) {
        auto it=next.find(use.sprite);
        if (it==next.end()) return reject("'"+use.sprite+"' is still used by "+use.path+". Choose a replacement first.");
        auto& target=related.try_emplace(use.path,roomSource(owner.source(use.path))).first->second;
        target[Ptr(use.pointer)]["sprite"]=it->second;
    }
    if (related.empty()) return owner.edit(path,std::move(*edited));
    std::map<std::string,std::string> changes{{path,*edited}};
    for (const auto& [file,value] : related) {
        Document snapshot;
        snapshot.path=file;
        snapshot.text=owner.source(file);
        snapshot.model=owner.model(file);
        auto result=editedSource(snapshot,value);
        if (!result) return makeError(result.error().code,file+": "+result.error().message);
        changes[file]=std::move(*result);
    }
    return owner.editTogether(changes);
}
} // namespace schuimm::editor::visual
