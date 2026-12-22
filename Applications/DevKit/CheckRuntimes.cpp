#include "../ToolMain.h"
#include "Editor/Export.h"
#include "Platform/FileSystem/Path.h"
#include <cstdio>

int toolMain(int argc,char** argv)
{
    if (argc != 2) return 2;
    for (const auto* target : schuimm::editor::releaseTargets) {
        auto check = schuimm::editor::checkRuntime(schuimm::path::normalise(argv[1]), target);
        if (!check) {
            std::fprintf(stderr,"%s\n",check.error().message.c_str());
            return 1;
        }
    }
    return 0;
}
