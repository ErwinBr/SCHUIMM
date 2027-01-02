#include "Editor/Artwork.h"
#include "Animation/SpriteSheetLoader.h"
#include "Resource/ResourceName.h"
#include <algorithm>

namespace schuimm::editor::visual {
using json::Json;
using namespace values;
namespace {
std::string at(const std::string& parent,const std::string& name) { return parent+"/"+pointerToken(name); }
const Entry* imageEntry(const Session& owner,const std::string& path)
{
    const auto it=owner.index().find(assetPath(path));
    return it==owner.index().end() || it->second.kind!=Kind::Image ? nullptr : &it->second;
}
std::string lowered(std::string word) { word[0]=char(word[0]+32); return word; }
std::unexpected<Error> hidden(const char* users,const std::string& place,const std::string& name)
{
    return reject(std::string(users)+" in "+place+" may use '"+name+"', but cannot be read. Repair them in JSON first.");
}
} // namespace
Extent2D imageSize(const Session& owner,const std::string& path)
{
    const auto* entry=imageEntry(owner,path);
    return entry && entry->issue.empty() ? entry->dimensions : Extent2D{};
}
std::function<Result<Extent2D>(const AssetPath&)> imageSource(const Session& owner)
{
    return [&owner](const AssetPath& p)->Result<Extent2D> {
        const auto size=imageSize(owner,p.string());
        if (size.isEmpty()) return makeError(ErrorCode::InvalidData,"Missing or unreadable image "+p.string());
        return size;
    };
}
SheetSource sheetSource(const Session& owner)
{
    return [&owner](const AssetPath& p)->Result<std::shared_ptr<const animation::SpriteSheet>> {
        auto sheet=animation::decodeSpriteSheet(std::as_bytes(std::span(owner.source(p.string()))),p.view(),imageSource(owner));
        if (!sheet) return std::unexpected(sheet.error());
        return std::make_shared<const animation::SpriteSheet>(std::move(*sheet));
    };
}

std::shared_ptr<const Sheet> SheetStore::find(const Session& owner,const std::string& path)
{
    const auto entry=owner.index().find(path);
    if (entry==owner.index().end() || entry->second.kind!=Kind::Sheet) return {};
    auto& kept=sheets[path];
    const auto revision=sourceRevision(owner.source(path));
    const auto current=[&] {
        if (!kept.sheet || kept.revision!=revision) return false;
        return std::ranges::all_of(kept.sheet->pages,[&](const SheetPage& page) {
            const auto* image=imageEntry(owner,page.image);
            return page.size==(image ? image->dimensions : Extent2D{});
        });
    };
    if (!current()) kept={revision,std::make_shared<const Sheet>(readSheet(owner,path))};
    return kept.sheet;
}
namespace {
// "walk_2" before "walk_10".
bool counts(std::string_view a,std::string_view b)
{
    auto digit=[](char c) { return c>='0' && c<='9'; };
    std::size_t i=0,j=0;
    while (i<a.size() && j<b.size()) {
        if (!digit(a[i]) || !digit(b[j])) {
            if (a[i]!=b[j]) return static_cast<unsigned char>(a[i])<static_cast<unsigned char>(b[j]);
            ++i;
            ++j;
            continue;
        }
        auto number=[&](std::string_view text,std::size_t& at) {
            while (at<text.size() && text[at]=='0') ++at;
            const auto from=at;
            while (at<text.size() && digit(text[at])) ++at;
            return text.substr(from,at-from);
        };
        const auto n=number(a,i),m=number(b,j);
        if (n.size()!=m.size()) return n.size()<m.size();
        if (n!=m) return n<m;
    }
    if (a.size()-i!=b.size()-j) return a.size()-i<b.size()-j;
    return a<b; // Only leading zeros differ.
}
} // namespace
std::vector<ArtworkChoice> artworkChoices(const Session& owner,SheetStore& store,const std::string& sheet)
{
    std::vector<ArtworkChoice> out;
    if (sheet.empty()) {
        auto images=owner.choices(Kind::Image);
        std::ranges::sort(images,counts);
        for (auto& image : images) {
            ArtworkChoice choice{image,wholeImage(owner,image,{}),{}};
            const auto size=imageSize(owner,image);
            if (auto asset=AssetPath::parse(image); asset && !size.isEmpty())
                choice.drawing=animation::SpriteDefinition{std::move(*asset),{0,0,size.width,size.height},{}};
            out.push_back(std::move(choice));
        }
        return out;
    }
    const auto view=store.find(owner,sheet);
    if (!view) return out;
    auto sprites=view->sprites; // Cells in grid order, then the sprites that were drawn by hand.
    const auto manual=std::ranges::find_if(sprites,[](const auto& s){return s.grid<0;});
    std::stable_sort(manual,sprites.end(),[](const auto& a,const auto& b){return counts(a.name,b.name);});
    for (const auto& sprite : sprites) {
        ArtworkChoice choice{sprite.name,{},{}};
        choice.art.sheet=sheet;
        choice.art.sprite=sprite.name;
        const auto* page=view->page(sprite.page);
        if (sprite.source && sprite.defect.empty() && page && !page->size.isEmpty())
            if (auto asset=AssetPath::parse(page->image)) choice.drawing=animation::SpriteDefinition{std::move(*asset),*sprite.source,sprite.pivot};
        out.push_back(std::move(choice));
    }
    return out;
}
Artwork2D wholeImage(const Session& owner,const std::string& image,Vec2 fraction)
{
    const auto size=imageSize(owner,image);
    Artwork2D out;
    out.image=image;
    out.pivot={float(size.width)*fraction.x,float(size.height)*fraction.y};
    return out;
}
std::string ArtworkView::title() const
{
    return !sprite.empty() ? sprite : image.substr(image.rfind('/')+1);
}
std::string freeName(const std::string& base,const std::function<bool(const std::string&)>& taken)
{
    if (!taken(base)) return base;
    for (int i=2;;++i) if (auto name=base+"_"+std::to_string(i); !taken(name)) return name;
}
std::string aliasFrom(const std::string& sheet)
{
    auto name=sheet.substr(sheet.rfind('/')+1);
    name=name.substr(0,name.find('.'));
    for (char& c : name) if (!json::isValidIdentifier("_"+std::string(1,c))) c='_';
    return name.empty() ? "sheet" : json::isValidIdentifier(name) ? name : "_"+name;
}
std::string freeAlias(const std::vector<ArtworkAlias>& taken,const std::string& sheet)
{
    return freeName(aliasFrom(sheet),[&](const auto& name){return std::ranges::contains(taken,name,&ArtworkAlias::name);});
}

// --- Projection -----------------------------------------------------------------------------
void ArtworkProjector::add(const std::string& key,const std::string& scope,const std::string& id,std::string message,bool artwork)
{
    Trace::Issue issue{scope+":"+id,key+":"+id.substr(0,id.find('=')),key,artwork,message};
    trace.ids.insert(issue.id);
    trace.slots.insert(issue.slot);
    trace.issues.push_back(std::move(issue));
    issues.push_back({key,scope+":"+id,std::move(message)});
}
void ArtworkProjector::limit(const std::string& key,const std::string& id,std::uint64_t amount,std::uint64_t most,std::string message)
{
    if (amount<=most) return;
    trace.amounts[key+":"+id]=amount;
    add(key,key,id,std::move(message));
}
void ArtworkProjector::known(const std::string& key,const std::string& scope,const Json& entry,std::initializer_list<std::string_view> names)
{
    for (const auto& item : entry.items())
        if (std::ranges::find(names,std::string_view(item.key()))==names.end())
            add(key,scope,"unknown-"+item.key(),item.key()+": unknown property");
}
void ArtworkProjector::unusable(const std::string& pointer,const Json* value)
{
    malformed[pointer]={value ? ValuePart{ValuePart::Invalid,value->is_string() ? value->get<std::string>() : value->dump()} : ValuePart{}};
}
void ArtworkProjector::readAliases(const Json& root)
{
    const Json* table=member(root,"spritesheets");
    if (!table) return;
    if (!table->is_object()) { add("","","spritesheets","spritesheets: expected an object."); return; }
    for (const auto& [name,value] : table->items()) {
        ArtworkAlias alias{at(artworkAliases,name),name,value.is_string() ? assetPath(value.get<std::string>()) : "",{},0};
        auto issue=[&](const std::string& id,const std::string& message) {
            add(alias.key,alias.key,id,message);
            if (alias.defect.empty()) alias.defect=message;
        };
        if (!json::isValidIdentifier(name)) issue("name","Invalid spritesheet name '"+name+"'. "+identifierHint);
        std::shared_ptr<const Sheet> sheet;
        std::optional<AssetPath> asset;
        if (auto status=reader().readAssetPath(value,"spritesheet",asset); !status) issue("path="+value.dump(),reason(status.error()));
        else if (classify(alias.path)!=Kind::Sheet) issue("path="+value.dump(),"Expected a file ending in .sprites.json, found "+alias.path+".");
        else if (sheet=store.find(owner,alias.path); !sheet) issue("path="+value.dump(),"Missing spritesheet "+alias.path+".");
        else if (!sheet->readable) { issue("path="+value.dump(),"Spritesheet "+alias.path+" cannot be read. Repair its JSON first."); sheet=nullptr; }
        else if (!sheet->issues.empty()) issue("sheet="+value.dump(),"Spritesheet "+alias.path+" has problems: "+sheet->issues.front().message);
        else if (!sheet->incomplete.empty()) issue("sheet="+value.dump(),"Spritesheet "+alias.path+" is unfinished.");
        aliasIndex.emplace(name,aliasList.size());
        aliases.emplace(name,std::pair{alias.path,std::move(sheet)});
        aliasList.push_back(std::move(alias));
    }
}
void ArtworkProjector::sheetSprite(const Json& entry,const std::string& key,ArtworkView& e,const Report& issue)
{
    const Json* alias=member(entry,"sheet");
    const Json* sprite=member(entry,"sprite");
    std::string name;
    const Sheet* sheet=nullptr;
    if (!alias) issue("sheet=","sheet: missing required property");
    else if (auto status=reader().readString(*alias,"sheet",name); !status) issue("sheet="+alias->dump(),reason(status.error()));
    else {
        e.alias=name;
        if (const auto it=aliases.find(name); it==aliases.end()) issue("sheet="+alias->dump(),"Unknown spritesheet '"+name+"'.");
        else {
            e.sheet=it->second.first;
            sheet=it->second.second.get();
            ++aliasList[aliasIndex.find(name)->second].uses;
        }
    }
    if (!sheet) trace.unresolved.insert(key);
    if (!sprite) { issue("sprite=","sprite: missing required property"); return; }
    if (auto status=reader().readString(*sprite,"sprite",e.sprite); !status) { issue("sprite="+sprite->dump(),reason(status.error())); return; }
    if (!sheet) return;
    const auto* found=sheet->named(e.sprite);
    if (!found) {
        issue("missing="+e.alias+"/"+e.sprite,"Spritesheet '"+e.alias+"' ("+e.sheet+") has no sprite '"+e.sprite+"'.");
        return;
    }
    const auto* page=sheet->page(found->page);
    auto asset=page ? AssetPath::parse(page->image) : Result<AssetPath>(makeError(ErrorCode::NotFound,""));
    if (found->source && asset && !page->size.isEmpty() && found->defect.empty())
        e.drawing=animation::SpriteDefinition{std::move(*asset),*found->source,found->pivot};
}
void ArtworkProjector::imageSprite(const Json& entry,const std::string& key,const std::string& place,ArtworkView& e,const Report& issue)
{
    const Json* image=member(entry,"image");
    std::optional<AssetPath> asset;
    Extent2D size;
    if (!image) issue("image=","image: missing required property");
    else {
        if (image->is_string()) e.image=assetPath(image->get<std::string>());
        if (auto status=reader().readAssetPath(*image,"image",asset); !status) issue("image="+image->dump(),reason(status.error()));
        else if (size=imageSize(owner,e.image); size.isEmpty())
            issue("image="+image->dump(),(imageEntry(owner,e.image) ? "Unreadable image " : "Missing image ")+e.image+".");
    }
    const Json* source=member(entry,"source");
    const Json* pivot=member(entry,"pivot");
    e.source=rectangle(source);
    e.pivot=pointAt(pivot,{});
    check("pivot",pivot,pivotValue,issue);
    if (!sound(pivot,pivotValue)) malformed[place+"/pivot"]=partsOf(pivot,pivotValue);
    RectI area{0,0,size.width,size.height};
    bool fits=true;
    if (source) {
        const auto r=check("source",source,sourceValue,issue);
        if (!sound(source,sourceValue)) malformed[place+"/source"]=partsOf(source,sourceValue);
        for (int axis=0;axis<2 && !size.isEmpty();++axis) {
            const int most=axis ? size.height : size.width;
            const Reach reach{r[std::size_t(axis)],r[std::size_t(axis)+2]};
            const std::string id=axis ? "extent-y" : "extent-x";
            trace.extents[key+":"+id]={reach,most};
            if (reach.end()<=most) continue;
            issue(id+"="+source->dump()+e.image,std::string("source: the rectangle reaches ")+(axis ? "y " : "x ")+std::to_string(reach.end())+
                ", outside "+e.image+" ("+std::to_string(size.width)+"x"+std::to_string(size.height)+")");
            fits=false;
        }
        const auto whole=rectangle(source);
        fits=fits && whole;
        if (whole) area=*whole;
    }
    if (asset && !size.isEmpty() && fits) e.drawing=animation::SpriteDefinition{std::move(*asset),area,e.pivot};
}
std::string ArtworkProjector::artwork(const Json& entry,const std::string& key,const std::string& place,ArtworkView& out)
{
    std::string first;
    const Report issue=[&](const std::string& id,std::string message) {
        if (first.empty()) first=message;
        add(key,key,id,std::move(message),id.starts_with("missing="));
    };
    const bool named=entry.contains("sheet") || entry.contains("sprite");
    const bool direct=entry.contains("image") || entry.contains("source") || entry.contains("pivot");
    if (named==direct) issue("artwork="+std::string(named ? "both" : "none"),named ?
        "Artwork is either a spritesheet sprite or an image, not both." : "The artwork is missing.");
    if (named) sheetSprite(entry,key,out,issue);
    else if (direct) imageSprite(entry,key,place,out,issue);
    if (named && direct) out.drawing.reset();
    return first;
}
Trace::Issue Trace::Issue::under(const std::string& old) const
{
    auto out=*this;
    out.key=old;
    for (auto* text : {&out.id,&out.slot}) text->replace(0,key.size(),old);
    return out;
}
// Whether an edit may leave this problem: it was there, or a repair made it visible. `old` is the same
// problem under the key that its entry had before the edit.
bool tolerated(const Trace& before,const Trace::Issue& old,const Trace& now,const Trace::Issue& issue)
{
    if (before.ids.contains(old.id)) {
        const auto was=before.amounts.find(old.id),is=now.amounts.find(issue.id);
        return was==before.amounts.end() || is==now.amounts.end() || is->second<=was->second;
    }
    // Components of an array that was unusable as a whole.
    if (old.slot.ends_with(']') && before.slots.contains(old.slot.substr(0,old.slot.rfind('[')))) return true;
    if (issue.artwork) return before.unresolved.contains(old.key);
    const auto was=before.extents.find(old.slot),is=now.extents.find(issue.slot);
    if (was==before.extents.end() || is==now.extents.end()) return false;
    if (was->second.reach.end()>was->second.limit && is->second.reach.end()<=was->second.reach.end()) return true;
    return was->second.reach.reveals(is->second.reach,is->second.limit);
}

// --- Editing --------------------------------------------------------------------------------
bool usesSheet(const Json& entry,const std::string& name)
{
    const Json* sheet=member(entry,"sheet");
    return sheet && sheet->is_string() && sheet->get_ref<const std::string&>()==name;
}
bool mayUseSheet(const Json& part,const std::string& name)
{
    const std::function<bool(const Json&)> spells=[&](const Json& value)->bool {
        if (value.is_string()) return value.get_ref<const std::string&>()==name;
        return value.is_structured() && std::ranges::any_of(value,[&](const auto& entry) { return spells(entry); });
    };
    if (const auto* sheet=member(part,"sheet"); sheet && spells(*sheet)) return true;
    return part.is_structured() && std::ranges::any_of(part,[&](const auto& entry) { return mayUseSheet(entry,name); });
}
ArtworkEdit::ArtworkEdit(const Session& s,std::shared_ptr<Document> d,std::shared_ptr<SheetStore> sheets,const char* who)
    : root(roomSource(d->text)),doc(std::move(d)),store(sheets ? std::move(sheets) : std::make_shared<SheetStore>()),path(doc->path),
      revision(s.revision()),owner(&s),users(who),before(root),expected(root) {}
bool ArtworkEdit::current(const Session& s) const
{
    return revision==s.revision() && doc->path==path && s.documents().contains(path) && s.documents().at(path)==doc &&
        doc->model.supported && !doc->missing && !doc->conflict && root.is_object() && roomSource(doc->text)==before;
}
Status ArtworkEdit::checkSheet(const std::string& sheet) const
{
    if (!store->find(*owner,sheet)) return reject("Choose a spritesheet of this project.");
    return {};
}
Status ArtworkEdit::checkImage(const std::string& image) const
{
    if (!imageEntry(*owner,image)) return reject("Choose a PNG image of this project.");
    if (imageSize(*owner,image).isEmpty()) return reject("This image cannot be read. Repair or replace the file first.");
    return {};
}
Result<std::string> ArtworkEdit::alias(const std::string& sheet,const std::string& preferred)
{
    const Json* table=member(root,"spritesheets");
    if (table && !table->is_object()) return reject("Repair the spritesheets in JSON first.");
    if (table) {
        const auto names=[&](const Json& value) { return value.is_string() && assetPath(value.get<std::string>())==sheet; };
        if (!preferred.empty() && table->contains(preferred) && names(table->at(preferred))) return preferred;
        for (const auto& [name,value] : table->items()) if (names(value)) return name;
    }
    const auto base=json::isValidIdentifier(preferred) ? preferred : aliasFrom(sheet);
    const auto name=freeName(base,[&](const auto& n){return table && table->contains(n);});
    if (auto done=addAlias(name,sheet); !done) return std::unexpected(done.error());
    return name;
}
Status ArtworkEdit::addAlias(const std::string& name,const std::string& sheet)
{
    if (!root.is_object()) return reject("Repair the JSON first.");
    if (member(root,"spritesheets") && !root["spritesheets"].is_object()) return reject("Repair the spritesheets in JSON first.");
    if (!json::isValidIdentifier(name)) return reject(std::string("Choose a spritesheet name. ")+identifierHint);
    if (const Json* table=member(root,"spritesheets"); table && table->contains(name)) return reject("This animation already has a spritesheet named '"+name+"'.");
    if (auto known=checkSheet(sheet); !known) return known;
    if (!member(root,"spritesheets")) root["spritesheets"]=Json::object();
    root["spritesheets"][name]=sheet;
    return {};
}
Status ArtworkEdit::renameAlias(const std::string& name,const std::string& next)
{
    const Json* table=member(root,"spritesheets");
    if (!table || !table->is_object() || !table->contains(name)) return reject("Select a spritesheet of this animation.");
    if (name==next) return {};
    if (!json::isValidIdentifier(next)) return reject(std::string("Choose a spritesheet name. ")+identifierHint);
    if (table->contains(next)) return reject("This animation already has a spritesheet named '"+next+"'.");
    for (const auto& changed : {name,next}) if (const auto place=hiddenUse(changed); !place.empty()) return hidden(users,place,changed);
    for (Json* value : {&root,&expected}) {
        if (!member(*value,"spritesheets") || !(*value)["spritesheets"].is_object() || !(*value)["spritesheets"].contains(name)) continue;
        // A reference to the new name had no spritesheet. It would silently get this one.
        bool clash=false;
        eachArtwork(*value,[&](Json& entry){clash=clash || usesSheet(entry,next);});
        if (clash) return reject(std::string(users)+" already refer to '"+next+"', which does not exist. Choose another name, or repair them first.");
        auto sheet=(*value)["spritesheets"][name];
        (*value)["spritesheets"].erase(name);
        (*value)["spritesheets"][next]=std::move(sheet);
        eachArtwork(*value,[&](Json& entry){if (usesSheet(entry,name)) entry["sheet"]=next;});
    }
    return {};
}
Status ArtworkEdit::setAlias(const std::string& name,const std::string& sheet)
{
    const Json* table=member(root,"spritesheets");
    if (!table || !table->is_object() || !table->contains(name)) return reject("Select a spritesheet of this animation.");
    if (auto known=checkSheet(sheet); !known) return known;
    // A name without an existing spritesheet has nothing to lose: this repairs it. Otherwise nobody
    // would see that exposures which cannot be read get other artwork.
    const Json& old=table->at(name);
    const auto current=old.is_string() ? assetPath(old.get<std::string>()) : std::string{};
    if (current!=assetPath(sheet) && store->find(*owner,current))
        if (const auto place=hiddenUse(name); !place.empty()) return hidden(users,place,name);
    root["spritesheets"][name]=sheet;
    return {};
}
Status ArtworkEdit::removeAlias(const std::string& name,const std::string& replacement)
{
    const Json* table=member(root,"spritesheets");
    if (!table || !table->is_object() || !table->contains(name)) return reject("Select a spritesheet of this animation.");
    if (!replacement.empty() && (replacement==name || !table->contains(replacement))) return reject("Choose another spritesheet of this animation.");
    if (const auto place=hiddenUse(name); !place.empty()) return hidden(users,place,name);
    std::size_t uses=0;
    eachArtwork(root,[&](Json& entry) {
        if (!usesSheet(entry,name)) return;
        ++uses;
        if (!replacement.empty()) entry["sheet"]=replacement;
    });
    if (uses && replacement.empty()) return reject(std::to_string(uses)+" "+lowered(users)+" use '"+name+"'. Choose a replacement first.");
    root["spritesheets"].erase(name);
    if (root["spritesheets"].empty()) root.erase("spritesheets");
    return {};
}

Status ArtworkEdit::writeArtwork(Json& entry,const Artwork2D& art)
{
    const auto old=entry.is_object() ? stringAt(entry,"sheet") : std::string{};
    if (!entry.is_object()) entry=Json::object();
    std::string name;
    if (art.image.empty()) {
        auto found=alias(art.sheet,old);
        if (!found) return std::unexpected(found.error());
        name=std::move(*found);
        const auto sheet=store->find(*owner,art.sheet);
        if (!sheet || !sheet->named(art.sprite)) return reject("Choose a sprite of "+art.sheet+".");
    } else if (auto known=checkImage(art.image); !known) return known;
    for (const char* field : {"sheet","sprite","image","source","pivot"}) entry.erase(field);
    if (art.image.empty()) { entry["sheet"]=name; entry["sprite"]=art.sprite; return {}; }
    entry["image"]=art.image;
    if (art.source) entry["source"]=rectOf(*art.source);
    if (!(art.pivot==Vec2{})) return setPoint(entry["pivot"],art.pivot.x,art.pivot.y);
    return {};
}
Status ArtworkEdit::writeComponent(Json& entry,std::size_t i,int value) const
{
    if (i>=sourceValue.size || value<sourceValue.minimum[i] || value>Image::maxDimension)
        return reject("Enter a whole number of pixels from "+std::to_string(i<sourceValue.size ? sourceValue.minimum[i] : 0)+" to "+std::to_string(Image::maxDimension)+".");
    if (!member(entry,"source")) {
        const auto size=imageSize(*owner,stringAt(entry,"image"));
        if (size.isEmpty()) return reject("Choose a readable image first.");
        entry["source"]=rectOf({0,0,size.width,size.height});
    }
    patch(entry["source"],sourceValue.size,i,value);
    return {};
}
Status setPivot(Json& entry,std::optional<float> x,std::optional<float> y)
{
    if (!member(entry,"pivot")) entry["pivot"]=Json::array({0,0});
    return setPoint(entry["pivot"],x,y);
}
Status ArtworkEdit::presetPivot(Json& entry,Vec2 fraction) const
{
    auto size=imageSize(*owner,stringAt(entry,"image"));
    if (const Json* source=member(entry,"source")) {
        const auto area=rectangle(source);
        if (!area) return reject("Repair the rectangle first.");
        size={area->width,area->height};
    }
    if (size.isEmpty()) return reject("Choose a readable image first.");
    return setPivot(entry,float(size.width)*fraction.x,float(size.height)*fraction.y);
}
} // namespace schuimm::editor::visual
