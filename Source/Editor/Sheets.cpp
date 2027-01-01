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
std::string key(const char* group,const std::string& name) { return std::string(group)+"/"+pointerToken(name); }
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
// The readable coordinate of a possibly malformed point.
float coordinateAt(const Json* value,std::size_t i,float fallback)
{
    float out=0;
    if (!value || !value->is_array() || i>=value->size() || !plain.readCoordinate((*value)[i],"",out)) return fallback;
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

// --- Composite values ---------------------------------------------------------------------
// The arrays of an entry. Each component is read, checked and edited on its own.
struct Composite {
    const char* name;
    std::size_t size;
    bool required;
    bool whole;                      // Whole pixels, otherwise coordinates.
    std::array<int,4> minimum;
    std::array<const char*,4> parts;
};
constexpr Composite gridValues[]{{"origin",2,true,true,{0,0,0,0},{"x","y"}},{"cell_size",2,true,true,{1,1,0,0},{"width","height"}},
                                 {"spacing",2,false,true,{0,0,0,0},{"x","y"}}};
constexpr Composite sourceValue{"source",4,true,true,{0,0,1,1},{"x","y","width","height"}};
constexpr Composite pivotValue{"pivot",2,false,false,{0,0,0,0},{"x","y"}};
const Composite* composite(std::string_view field)
{
    for (const auto& c : gridValues) if (c.name==field) return &c;
    return field==sourceValue.name ? &sourceValue : field==pivotValue.name ? &pivotValue : nullptr;
}
std::optional<double> component(const Composite& c,const Json& value,std::size_t i)
{
    if (c.whole) { const auto n=integer(&value,c.minimum[i]); return n ? std::optional<double>(*n) : std::nullopt; }
    float n=0;
    return plain.readCoordinate(value,"",n) ? std::optional<double>(n) : std::nullopt;
}
SheetPart scalarPart(const Json* value,int minimum,int maximum)
{
    if (!value) return {};
    return {integer(value,minimum,maximum) ? SheetPart::Valid : SheetPart::Invalid,value->is_string() ? value->get<std::string>() : value->dump()};
}
std::vector<SheetPart> partsOf(const Json* value,const Composite& c)
{
    std::vector<SheetPart> out(c.size);
    for (std::size_t i=0;i<c.size;++i) {
        if (!value && !c.required) { out[i]={SheetPart::Valid,"0"}; continue; }
        if (!value || !value->is_array() || i>=value->size() || (*value)[i].is_null()) continue;
        const auto& part=(*value)[i];
        out[i]={component(c,part,i) ? SheetPart::Valid : SheetPart::Invalid,part.is_string() ? part.get<std::string>() : part.dump()};
    }
    return out;
}
bool sound(const Json* value,const Composite& c)
{
    if (!value) return !c.required;
    if (!value->is_array() || value->size()!=c.size) return false;
    for (std::size_t i=0;i<c.size;++i) if (!component(c,(*value)[i],i)) return false;
    return true;
}
// Changes one component and keeps the others as they were written, also when they are wrong.
// Components that do not exist yet become null, which reads as missing.
void patch(Json& value,std::size_t size,std::size_t i,Json part)
{
    if (!value.is_array()) value=Json::array();
    while (value.size()<size) value.push_back(nullptr);
    value[i]=std::move(part);
}

// --- Validation ---------------------------------------------------------------------------
// The runtime decoder reports its first error only. Here every property, and every component of an
// array, is checked on its own with the same readers. Geometry uses the components that can be
// read, and the smallest allowed value for the others: a repair of one property then never
// reveals a problem that could have been reported before. An issue's id says what is wrong, so that
// an edit may leave what was already broken, but add nothing.
// How far an entry reaches along one axis. Absent values cannot be read.
struct Reach {
    std::optional<double> start, size, gap=0, count=1;
    std::int64_t end() const
    {
        const auto cell=std::int64_t(size.value_or(1));
        return std::int64_t(start.value_or(0))+(std::int64_t(count.value_or(1))-1)*(cell+std::int64_t(gap.value_or(0)))+cell;
    }
};
using Reaches=std::map<std::string,std::pair<Reach,int>>; // By issue id, with the page's size.
struct Checker {
    std::map<std::string,Extent2D> sizes; // Page name -> size, the largest image when unreadable.
    std::vector<SheetIssue>& out;
    Reaches* reaches=nullptr;
    using Parts=std::array<std::optional<double>,4>;

    static std::string reason(const Error& error)
    {
        constexpr std::string_view prefix="Spritesheet: ";
        return error.message.starts_with(prefix) ? error.message.substr(prefix.size()) : error.message;
    }
    void add(const std::string& key,const std::string& id,std::string message)
    {
        out.push_back({key,key+":"+id,std::move(message)});
    }
    void known(const std::string& key,const Json& entry,std::initializer_list<std::string_view> names)
    {
        for (const auto& item : entry.items())
            if (std::ranges::find(names,std::string_view(item.key()))==names.end()) add(key,"unknown:"+item.key(),item.key()+": unknown property");
    }
    Parts values(const std::string& key,const std::string& field,const Json* value,const Composite& c)
    {
        Parts read;
        if (!value && !c.required) { read.fill(0); return read; }
        if (!value) { add(key,field,field+": missing required property"); return read; }
        if (auto array=plain.readArray(*value,field); !array) { add(key,field,reason(array.error())); return read; }
        for (std::size_t i=0;i<c.size;++i) {
            const Json* part=i<value->size() && !(*value)[i].is_null() ? &(*value)[i] : nullptr;
            if (part) read[i]=component(c,*part,i);
            if (read[i]) continue;
            const auto at=json::element(field,i);
            if (!part) { add(key,at,field+": the "+c.parts[i]+" is missing"); continue; }
            int whole=0;
            float number=0;
            auto status=c.whole ? plain.readInteger(*part,at,c.minimum[i],Image::maxDimension,whole) : plain.readCoordinate(*part,at,number);
            if (!status) add(key,at+"="+part->dump(),reason(status.error()));
        }
        if (value->size()>c.size)
            add(key,field+":extra",field+": expected "+std::to_string(c.size)+" values, found "+std::to_string(value->size())+". Remove the others in JSON.");
        return read;
    }
    std::optional<int> count(const std::string& key,const char* field,const Json* value)
    {
        int n=0;
        if (!value) { add(key,std::string(field)+"=",std::string(field)+": missing required property"); return {}; }
        if (auto status=plain.readInteger(*value,field,1,maxCells,n); !status) { add(key,std::string(field)+"="+value->dump(),reason(status.error())); return {}; }
        return n;
    }
    // The size of the entry's page, when that page exists.
    std::optional<Extent2D> page(const std::string& key,const Json& entry)
    {
        const Json* value=member(entry,"page");
        std::string name;
        if (!value) add(key,"page=","page: missing required property");
        else if (auto status=plain.readString(*value,"page",name); !status) add(key,"page="+value->dump(),reason(status.error()));
        else if (const auto it=sizes.find(name); it!=sizes.end()) return it->second;
        else add(key,"page="+value->dump(),"page: unknown page '"+name+"'");
        return {};
    }
    void reach(const std::string& key,const Json& entry,Extent2D size,int axis,const Reach& reached,const char* what)
    {
        const int limit=axis ? size.height : size.width;
        const auto end=reached.end();
        const auto name=stringAt(entry,"page");
        const auto id=std::string("extent-")+(axis ? "y:" : "x:")+name;
        if (reaches) reaches->emplace(key+":"+id,std::pair{reached,limit});
        if (end>limit) add(key,id,std::string(what)+(axis ? " y " : " x ")+std::to_string(end)+
            ", outside page '"+name+"' ("+std::to_string(size.width)+"x"+std::to_string(size.height)+")");
    }
    void grid(const Json& entry,int index,std::map<std::string,std::string>& names)
    {
        const auto key=gridKey(index);
        if (!entry.is_object()) { add(key,"type="+entry.dump(),"A grid must be an object."); return; }
        known(key,entry,{"page","origin","cell_size","columns","rows","spacing","pivot","pivots","names"});
        const auto size=page(key,entry);
        std::array<Parts,3> shape;
        for (std::size_t i=0;i<3;++i) shape[i]=values(key,gridValues[i].name,member(entry,gridValues[i].name),gridValues[i]);
        const std::array counts{count(key,"columns",member(entry,"columns")),count(key,"rows",member(entry,"rows"))};
        values(key,"pivot",member(entry,"pivot"),pivotValue);
        if (size) for (int axis=0;axis<2;++axis) {
            const auto i=std::size_t(axis);
            reach(key,entry,*size,axis,{shape[0][i],shape[1][i],shape[2][i],counts[i]},"the grid's cells reach");
        }
        const Json* list=member(entry,"names");
        if (!list) add(key,"names=","names: missing required property");
        else if (!list->is_array()) add(key,"names="+list->dump(),"names: expected an array.");
        if (counts[0] && counts[1]) {
            const auto cells=std::int64_t(*counts[0])*(*counts[1]);
            if (cells>maxCells) add(key,"cells","a grid has at most "+std::to_string(maxCells)+" cells, found "+std::to_string(cells));
            else if (list && list->is_array() && cells!=std::int64_t(list->size()))
                add(key,"count","names: expected "+std::to_string(cells)+" names (columns × rows, null for an unused cell), found "+
                    std::to_string(list->size())+".");
        }
        std::set<std::string> cells;
        if (list && list->is_array()) for (std::size_t i=0;i<list->size();++i) {
            const auto& name=(*list)[i];
            if (name.is_null()) continue;
            const auto cell=cellKey(index,int(i));
            if (!name.is_string() || !json::isValidIdentifier(name.get_ref<const std::string&>())) {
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
                auto required=pivotValue;
                required.required=true;
                if (!cells.contains(name)) add(key,"pivots."+name+":stray","pivots."+name+": no cell of this grid is named '"+name+"'.");
                values(key,"pivots."+name,value.is_null() ? nullptr : &value,required);
            }
        }
    }
    void unique(const std::string& name,const std::string& key,std::map<std::string,std::string>& names)
    {
        auto [first,added]=names.emplace(name,key);
        if (added) return;
        out.push_back({key,"duplicate="+name,"Duplicate sprite name '"+name+"'."});
    }
    void sprite(const std::string& name,const Json& entry)
    {
        const auto key=visual::key(sheetSprites,name);
        if (!json::isValidIdentifier(name))
            add(key,"name","Invalid sprite name '"+name+"'. Use letters, digits and '_', not starting with a digit.");
        if (!entry.is_object()) { add(key,"type="+entry.dump(),"A sprite must be an object."); return; }
        known(key,entry,{"page","source","pivot"});
        const auto size=page(key,entry);
        const auto r=values(key,"source",member(entry,"source"),sourceValue);
        values(key,"pivot",member(entry,"pivot"),pivotValue);
        if (size) for (int axis=0;axis<2;++axis)
            reach(key,entry,*size,axis,{r[std::size_t(axis)],r[std::size_t(axis)+2]},"source: the rectangle reaches");
    }
};
// Whether an issue that was not reported before belongs to what was already broken.
// A missing array covers its missing components, so that it can be filled in one value at a time.
// A repaired value may also reveal that the others do not fit the page, as long as it fits itself.
bool covered(const std::set<std::string>& before,const Reaches& old,const Reaches& now,const std::string& id)
{
    if (id.ends_with(']') && before.contains(id.substr(0,id.rfind('[')))) return true;
    const auto was=old.find(id),is=now.find(id);
    if (was==old.end() || is==now.end()) return false;
    const auto& a=was->second.first;
    Reach repaired;
    bool any=false;
    for (auto part : {&Reach::start,&Reach::size,&Reach::gap,&Reach::count})
        if (!(a.*part)) { repaired.*part=is->second.first.*part; any=true; }
    return any && repaired.end()<=is->second.second;
}

std::vector<SheetIssue> issuesOf(const Json& root,const std::map<std::string,Extent2D>& images,Reaches* reaches=nullptr)
{
    std::vector<SheetIssue> out;
    Checker check{{},out,reaches};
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
            if (!json::isValidIdentifier(name))
                out.push_back({key,"page:"+name,"Invalid page name '"+name+"'. Use letters, digits and '_', not starting with a digit."});
            const bool readable=found!=images.end() && !found->second.isEmpty();
            check.sizes[name]=readable ? found->second : Extent2D{Image::maxDimension,Image::maxDimension};
            std::optional<AssetPath> asset;
            if (auto status=plain.readAssetPath(value,"image",asset); !status)
                out.push_back({key,"image="+value.dump(),Checker::reason(status.error())});
            else if (!readable) out.push_back({key,"image="+value.dump(),
                found==images.end() ? "Missing image "+image+"." : "Unreadable image "+image+"."});
        }
    }
    std::map<std::string,std::string> names;
    if (grids && grids->is_array()) {
        if (grids->size()>animation::maxSpriteSheetGrids)
            general("grids:count","A spritesheet has at most "+std::to_string(animation::maxSpriteSheetGrids)+" grids.");
        for (std::size_t i=0;i<grids->size() && i<animation::maxSpriteSheetGrids;++i) check.grid((*grids)[i],int(i),names);
    }
    cells=names.size();
    if (sprites && sprites->is_object()) {
        cells+=sprites->size();
        for (const auto& [name,value] : sprites->items()) {
            check.unique(name,visual::key(sheetSprites,name),names);
            check.sprite(name,value);
        }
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
// The sprite references ({"sheet", "sprite"}) of an animation, rig or clip.
void readReferences(ReferenceReader& in)
{
    auto reference=[&](const Json& entry,const std::string& pointer) {
        if (!entry.is_object()) { in.unchecked(pointer,entry); return; }
        if (!member(entry,"sprite")) return; // An image, or unfinished.
        const auto& sprite=entry.at("sprite");
        const auto sheet=member(entry,"sheet") ? in.alias("spritesheets",entry.at("sheet")) : ReferenceReader::Alias::Unknown;
        if (sheet==ReferenceReader::Alias::Other) in.known(pointer);
        else if (sheet==ReferenceReader::Alias::Unknown || !sprite.is_string()) in.unchecked(pointer,entry);
        else in.use(pointer,sprite.get<std::string>());
    };
    // The items of a list, or nothing when it has another type.
    auto list=[&](const Json& owner,const char* name,const std::string& pointer)->const Json* {
        const Json* value=member(owner,name);
        if (value && !value->is_array()) { in.unchecked(pointer+"/"+name,*value); return nullptr; }
        return value;
    };
    auto item=[](const std::string& pointer,std::size_t i) { return pointer+"/"+std::to_string(i); };
    if (in.kind==Kind::Animation) {
        const Json* clips=member(in.root,"clips");
        if (clips && !clips->is_object()) in.unchecked("/clips",*clips);
        else if (clips) for (const auto& [name,clip] : clips->items()) {
            const auto at="/clips/"+pointerToken(name);
            if (!clip.is_object()) { in.unchecked(at,clip); continue; }
            if (const Json* frames=list(clip,"frames",at)) for (std::size_t i=0;i<frames->size();++i) reference((*frames)[i],item(at+"/frames",i));
        }
    } else if (in.kind==Kind::Rig) {
        if (const Json* nodes=list(in.root,"nodes","")) for (std::size_t i=0;i<nodes->size();++i) {
            const auto& node=(*nodes)[i];
            if (!node.is_object()) in.unchecked(item("/nodes",i),node);
            else if (const Json* sprite=member(node,"sprite")) reference(*sprite,item("/nodes",i)+"/sprite");
        }
    } else if (const Json* tracks=list(in.root,"tracks","")) for (std::size_t t=0;t<tracks->size();++t) {
        const auto& track=(*tracks)[t];
        const auto at=item("/tracks",t);
        const Json* property=member(track,"property");
        if (!property || !property->is_string()) { in.unchecked(at,track); continue; }
        if (*property!="sprite") continue;
        if (const Json* keys=list(track,"keyframes",at)) for (std::size_t i=0;i<keys->size();++i) {
            const auto& key=(*keys)[i];
            if (!key.is_object()) in.unchecked(item(at+"/keyframes",i),key);
            else if (const Json* value=member(key,"value")) reference(*value,item(at+"/keyframes",i)+"/value");
        }
    }
    // References under a misspelled or misplaced property.
    in.stray("sprite");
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
    const auto it=byKey.find(key);
    return it==byKey.end() ? nullptr : &sprites[it->second];
}
const SheetSprite* Sheet::named(std::string_view name) const
{
    const auto it=byName.find(name);
    return it==byName.end() ? nullptr : &sprites[it->second];
}
const SheetPart* Sheet::part(const std::string& pointer,std::size_t i) const
{
    const auto it=malformed.find(pointer);
    return it==malformed.end() || i>=it->second.size() ? nullptr : &it->second[i];
}
void Sheet::index()
{
    byKey.clear();
    byName.clear();
    byKey.reserve(sprites.size());
    byName.reserve(sprites.size());
    for (std::size_t i=0;i<sprites.size();++i) {
        byKey.emplace(sprites[i].key,i);
        byName.emplace(sprites[i].name,i);
    }
}
SheetGrid::Range SheetGrid::cellsWithin(Vec2 low,Vec2 high) const
{
    // Cell i covers [start + i * step, start + i * step + size].
    auto within=[](double a,double b,int start,int size,int gap,int count) {
        const double step=double(size)+gap;
        const double first=std::ceil((a-start-size)/step),last=std::floor((b-start)/step);
        const int begin=int(std::clamp(first,0.,double(count)));
        return std::pair{begin,int(std::clamp(last+1,double(begin),double(count)))};
    };
    const auto x=within(double(low.x),double(high.x),origin[0],cell[0],spacing[0],columns);
    const auto y=within(double(low.y),double(high.y),origin[1],cell[1],spacing[1],rows);
    return {x.first,x.second,y.first,y.second};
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
    auto pivotOf=[](const Json* value,Vec2 fallback) { return Vec2{coordinateAt(value,0,fallback.x),coordinateAt(value,1,fallback.y)}; };
    auto broken=[&](const std::string& key,const Json* value,const Composite& c) {
        if (!sound(value,c)) out.malformed[key+"/"+c.name]=partsOf(value,c);
    };
    // The common case needs one decode. Only a sheet the runtime refuses is taken apart.
    const auto text=std::as_bytes(std::span(owner.source(path)));
    const auto decoded=animation::decodeSpriteSheet(text,path,[&](const AssetPath& p)->Result<Extent2D> {
        auto found=images.find(p.string());
        if (found==images.end() || found->second.isEmpty()) return makeError(ErrorCode::NotFound,"Missing image");
        return found->second;
    });
    out.incomplete=missingParts(root);
    if (!decoded) {
        out.issues=issuesOf(root,images);
        // The runtime has the last word.
        if (out.issues.empty() && out.incomplete.empty()) out.issues.push_back({"","runtime",decoded.error().message});
    }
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
            grid.pivot=pivotOf(member(entry,"pivot"),{});
            for (const auto& c : gridValues) broken(grid.key,member(entry,c.name),c);
            broken(grid.key,member(entry,"pivot"),pivotValue);
            for (const char* field : {"columns","rows"})
                if (auto part=scalarPart(member(entry,field),1,maxCells); part.state!=SheetPart::Valid) out.malformed[grid.key+"/"+field]={std::move(part)};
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
                sprite.pivot=sprite.ownPivot ? pivotOf(&own->at(sprite.name),grid.pivot) : grid.pivot;
                sprite.defect=defect(sprite.key);
                out.sprites.push_back(std::move(sprite));
            }
            if (own && own->is_object()) {
                const std::set<std::string_view> cells(grid.names.begin(),grid.names.end());
                for (const auto& [name,value] : own->items()) {
                    if (!cells.contains(name)) grid.strayPivots.push_back(name);
                    if (!sound(&value,pivotValue)) out.malformed[grid.key+"/pivots/"+pointerToken(name)]=partsOf(&value,pivotValue);
                }
            }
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
            sprite.pivot=pivotOf(member(value,"pivot"),{});
            broken(sprite.key,member(value,"source"),sourceValue);
            broken(sprite.key,member(value,"pivot"),pivotValue);
            sprite.defect=defect(sprite.key);
            out.sprites.push_back(std::move(sprite));
        }
    out.index();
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

SpriteUses spriteUses(const Session& owner,const std::string& sheet,const Names& names)
{
    return {findReferences(owner,sheet,names,{Kind::Animation,Kind::Rig,Kind::Clip},readReferences),spelledInScripts(owner,names)};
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
    : root(roomSource(d->text)),doc(std::move(d)),path(doc->path),revision(s.revision()),images(imageSizes(s)),before(root),expected(root),counts(nameCounts(root)) {}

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
Status SheetEdit::setComponent(const std::string& key,std::string_view field,std::size_t index,int value)
{
    const auto* c=composite(field);
    const bool sprite=field==sourceValue.name;
    Json* entry=sprite ? spriteAt(root,key) : cellIndex(key)<0 ? gridAt(root,gridIndex(key)) : nullptr;
    if (!c || !c->whole || !entry) return reject("Select a manually defined sprite or a grid.");
    if (index>=c->size || value<c->minimum[index] || value>Image::maxDimension)
        return reject("Enter a whole number of pixels from "+std::to_string(index<c->size ? c->minimum[index] : 0)+" to "+std::to_string(Image::maxDimension)+".");
    if (!member(*entry,c->name)) {
        if (!c->required) (*entry)[c->name]=Json::array({0,0});
        else (*entry)[c->name]=Json::array();
    }
    patch((*entry)[c->name],c->size,index,value);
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
    if (const auto it=counts.find(old); it!=counts.end() && it->second==1) moved[old]=next;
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
    auto set=[&](Json& value) {
        if (x && y) { value=pointOf({*x,*y}); return; }
        if (x) patch(value,2,0,coordinate(*x));
        if (y) patch(value,2,1,coordinate(*y));
    };
    for (const auto& key : keys) {
        if (const int cell=cellIndex(key); cell>=0) {
            Json* grid=gridAt(root,gridIndex(key));
            const Json* names=grid ? member(*grid,"names") : nullptr;
            if (!names || !names->is_array() || std::size_t(cell)>=names->size() || !(*names)[std::size_t(cell)].is_string())
                return reject("Name the cell before giving it a pivot.");
            const auto name=(*names)[std::size_t(cell)].get<std::string>();
            if (member(*grid,"pivots") && !(*grid)["pivots"].is_object()) return reject("Repair the grid's pivots in JSON first.");
            if (!member(*grid,"pivots")) (*grid)["pivots"]=Json::object();
            auto& own=(*grid)["pivots"];
            if (!own.contains(name)) {
                // It starts from the pivot the cell has now.
                const Json* shared=member(*grid,"pivot");
                if (!(x && y) && !sound(shared,pivotValue)) return reject("Repair the grid's default pivot first.");
                own[name]=shared ? *shared : Json::array({0,0});
            }
            set(own[name]);
        } else {
            Json* entry=gridAt(root,gridIndex(key));
            if (!entry) entry=spriteAt(root,key);
            if (!entry) return reject("Select sprites or a grid.");
            if (!member(*entry,"pivot")) (*entry)["pivot"]=Json::array({0,0});
            set((*entry)["pivot"]);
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
    for (const auto& [name,count] : counts) if (!after.contains(name) && !moved.contains(name)) out.push_back(name);
    return out;
}
SpriteUses SheetEdit::affected(const Session& owner) const
{
    Names names;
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
    Reaches was,is;
    for (const auto& issue : issuesOf(expected,known,&was)) old.insert(issue.id);
    const std::set<std::string> broken(old.begin(),old.end());
    const auto left=issuesOf(root,known,&is);
    for (const auto& issue : left) {
        if (auto it=old.find(issue.id); it!=old.end()) old.erase(it);
        else if (!covered(broken,was,is,issue.id)) return reject(issue.message);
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
    Names names(gone.begin(),gone.end());
    for (const auto& entry : next) names.insert(entry.first);
    const auto uses=spriteUses(owner,path,names);
    if (!uses.conflicts.empty()) return reject("Resolve the changes on disk to "+joined(uses.conflicts)+" first. Nothing was changed.");
    if (!uses.unreadable.empty() && !how.ignoreUnreadable)
        return reject("References in "+describe(uses.unreadable)+" cannot be checked. Repair them first.");
    std::map<std::string,Json> related;
    for (const auto& use : uses.uses) {
        auto it=next.find(use.name);
        if (it==next.end()) return reject("'"+use.name+"' is still used by "+use.path+". Choose a replacement first.");
        auto target=related.find(use.path);
        if (target==related.end()) target=related.emplace(use.path,roomSource(owner.source(use.path))).first;
        target->second[Ptr(use.pointer)]["sprite"]=it->second;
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
