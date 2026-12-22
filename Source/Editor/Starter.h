#pragma once
#include "Editor/Project.h"
#include "Resource/Json/JsonDecoder.h"
#include <map>
namespace schuimm::editor {
Status starter(const NewProject& options, json::Json& game, json::Json& room, std::map<std::string,std::string>& files);
}
