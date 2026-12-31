#pragma once
#include "Editor/Geometry.h"

namespace schuimm::editor::visual {
bool definition(Kind kind);
std::string stringAt(const json::Json&,const std::string& key);
RoomTree definitionTree(const json::Json&,Kind);
Status checkDefinition(const Session&,const std::string& path,const json::Json&);
class DefinitionEdit {
    std::shared_ptr<Document> doc;
    std::string path;
    std::uint64_t revision;
public:
    json::Json root;
    DefinitionEdit(const Session&,std::shared_ptr<Document>);
    // The target is a map key or a declaration's /id field. Empty new name removes it.
    Status rename(Session&,const std::string& target,const std::string& name,bool duplicate=false);
    Status commit(Session&,const std::map<std::string,json::Json>& related={}) const;
    Status script(Session&,const std::string& file,const std::string& object,const std::string& handler) const;
};
std::string behaviourName(Kind,const std::string& object);
std::optional<std::size_t> behaviourIndex(const ScriptInfo&,Kind,const std::string& object);
struct DefinitionView {
    std::string node,raw,facing,sample="The quick brown fox",colour="#FFFFFF",outline="#000000";
    bool native=false,cursor=false,speaking=false,contrast=false;
    int width=1;
    double rate=1;
    Vec2 pointer{};
    Scene read(const Session&,const std::string& path) const;
};
Status channelAction(Element&,const std::string& channel,const std::string& animation,const std::string& facing,bool stop);
std::string channelInfo(const Element&);
std::string resolvedDirection(const Element&,const std::string& animation,const std::string& facing);
} // namespace schuimm::editor::visual
