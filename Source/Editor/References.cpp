#include "Editor/References.h"
#include <algorithm>
#include <cctype>

namespace schuimm::editor::visual {
using json::Json;

std::string pointerToken(const std::string& key)
{
    std::string out;
    for (char c : key) {
        if (c=='~') out+="~0";
        else if (c=='/') out+="~1";
        else out+=c;
    }
    return out;
}

ReferenceReader::ReferenceReader(const std::string& p,Kind k,const Json& value,const std::string& target,const Names& names,ReferenceReport& out)
    : path(p),kind(k),root(value),target_(target),names_(names),out_(out) {}

ReferenceReader::Alias ReferenceReader::alias(const char* group,const Json& name) const
{
    if (!name.is_string() || !root.contains(group) || !root.at(group).is_object()) return Alias::Unknown;
    const auto& table=root.at(group);
    const auto it=table.find(name.get_ref<const std::string&>());
    if (it==table.end() || !it->is_string()) return Alias::Unknown;
    return it->get_ref<const std::string&>()==target_ ? Alias::Target : Alias::Other;
}
void ReferenceReader::use(const std::string& pointer,const std::string& name)
{
    known(pointer);
    if (names_.contains(name)) out_.uses.push_back({path,pointer,name});
}
bool ReferenceReader::spells(const Json& part) const
{
    if (part.is_string()) return names_.contains(part.get_ref<const std::string&>());
    if (!part.is_structured()) return false;
    return std::ranges::any_of(part,[&](const auto& entry) { return spells(entry); });
}
void ReferenceReader::note(const std::string& pointer)
{
    known(pointer);
    if (out_.unreadable.empty() || out_.unreadable.back().path!=path) out_.unreadable.push_back({path,pointer});
}
void ReferenceReader::unchecked(const std::string& pointer,const Json& part) { if (spells(part)) note(pointer); }
void ReferenceReader::stray(const char* key) { walk(root,"",key); }
void ReferenceReader::walk(const Json& part,const std::string& pointer,const char* key)
{
    if (!part.is_structured() || seen_.contains(pointer)) return;
    if (part.is_object()) {
        // An object below `key` is looked at on its own.
        if (const auto it=part.find(key); it!=part.end() && !it->is_object() && spells(*it)) { note(pointer); return; }
        for (const auto& [name,value] : part.items()) if (value.is_structured()) walk(value,pointer+"/"+pointerToken(name),key);
    } else for (std::size_t i=0;i<part.size();++i) if (part[i].is_structured()) walk(part[i],pointer+"/"+std::to_string(i),key);
}

ReferenceReport findReferences(const Session& owner,const std::string& target,const Names& names,std::initializer_list<Kind> kinds,
                               const std::function<void(ReferenceReader&)>& read)
{
    ReferenceReport out;
    if (names.empty()) return out;
    std::map<std::string,Kind> resources;
    for (const auto& [path,entry] : owner.index()) resources.emplace(path,entry.kind);
    for (const auto& [path,doc] : owner.documents()) resources.emplace(path,classify(path));
    // JSON may escape the slashes of a path, so a text is searched for the filename only.
    const auto slash=target.rfind('/');
    const auto file=slash==target.npos ? target : target.substr(slash+1);
    for (const auto& [path,kind] : resources) {
        if (std::ranges::find(kinds,kind)==kinds.end()) continue;
        const auto& text=owner.source(path);
        const auto entry=owner.index().find(path);
        const auto doc=owner.documents().find(path);
        if (doc!=owner.documents().end() && (doc->second->missing || doc->second->conflict) &&
            (text.contains(file) || (entry!=owner.index().end() && entry->second.disk.contains(file)))) {
            out.conflicts.push_back(path);
            continue;
        }
        const auto root=roomSource(text);
        if (!root.is_object()) {
            if (text.contains(file) || (text.empty() && entry!=owner.index().end() && !entry->second.issue.empty()))
                out.unreadable.push_back({path,{}});
            continue;
        }
        ReferenceReader reader(path,kind,root,target,names,out);
        read(reader);
    }
    return out;
}
std::vector<NamedUse> spelledInScripts(const Session& owner,const Names& names)
{
    std::vector<NamedUse> out;
    if (names.empty()) return out;
    Keys paths;
    for (const auto& [path,entry] : owner.index()) if (entry.kind==Kind::Script) paths.insert(path);
    for (const auto& [path,doc] : owner.documents()) if (classify(path)==Kind::Script) paths.insert(path);
    for (const auto& path : paths) {
        const std::string_view text=owner.source(path);
        Names found;
        for (auto at=text.find('"');at!=text.npos;at=text.find('"',at+1)) {
            auto end=at+1;
            while (end<text.size() && (std::isalnum(static_cast<unsigned char>(text[end])) || text[end]=='_')) ++end;
            if (end>=text.size() || text[end]!='"') continue;
            if (const auto it=names.find(text.substr(at+1,end-at-1)); it!=names.end()) found.insert(*it);
        }
        for (const auto& name : found) out.push_back({path,"",name});
    }
    return out;
}
std::string describe(const std::vector<UncheckedResource>& list)
{
    std::string out;
    for (const auto& entry : list)
        out+=(out.empty() ? "" : ", ")+entry.path+(entry.pointer.empty() ? "" : " ("+entry.pointer+")");
    return out;
}
} // namespace schuimm::editor::visual
