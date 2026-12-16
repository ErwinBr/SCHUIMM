#include "GamePlayer.h"
#include "Editor/Project.h"
#include <cstdio>

int main(int argc, char** argv)
{
    if (argc == 3 && std::string_view(argv[1]) == "--create") {
        auto project = schuimm::editor::createProject({argv[2], "Bare", "bare"});
        if (project) return 0;
        std::fprintf(stderr, "%s\n", project.error().message.c_str());
        return 1;
    }
    return schuimm::player::runGamePlayer(argc, argv, {"Bare", "org.schuimm.bare", "Bare", "Bare.game.json"});
}
