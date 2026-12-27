#include "GamePlayer.h"
#include "Editor/Resources.h"
#include <cstdio>

int main(int argc, char** argv)
{
    if (argc == 3 && std::string_view(argv[1]) == "--create") {
        auto project = schuimm::editor::createProject({argv[2], "Bare", "bare"});
        if (project) {
            schuimm::editor::Session session(*project);
            if (!session.refresh() || !session.open(project->game)) return 1;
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
