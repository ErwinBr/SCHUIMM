#include "TestFramework.h"
#include "Editor/Preferences.h"
#include "Editor/Project.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"

#include <chrono>

using namespace schuimm;
using namespace schuimm::editor;

namespace {
std::string scratch()
{
    auto dir = path::join(EDITOR_TEST_ROOT, std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    REQUIRE(fs::createDirectory(dir, true));
    return dir;
}

void put(const std::string& file, std::string_view text)
{
    REQUIRE(fs::writeFile(file, std::as_bytes(std::span(text))));
}
} // namespace

SCHUIMM_TEST(Editor_Project)
{
    const auto parent = scratch();
    const NewProject options{parent, "Café adventure", "demo", 320, 180, false};
    auto project = createProject(options);
    REQUIRE(project);
    CHECK(!createProject(options));
    const auto original = fs::readFile(project->descriptor);
    REQUIRE(original);
    REQUIRE(saveProject(*project));
    CHECK(*fs::readFile(project->descriptor) == *original);
    CHECK(!associateGame(project->descriptor, project->assets, project->game));
    CHECK(*fs::readFile(project->descriptor) == *original);
    const auto reserved = path::join(path::parent(project->descriptor), "CON.schuimm-project.json");
    CHECK(!associateGame(reserved, project->assets, project->game));
    CHECK(!associateGame(path::join(parent, "Escape.schuimm-project.json"), "../Assets", project->game));
    CHECK(!associateGame(path::join(parent, "Escape.schuimm-project.json"), ".", "../Outside.game.json"));
    auto moved = path::join(parent, "Moved");
    REQUIRE(fs::rename(path::parent(project->descriptor), moved));
    CHECK(!loadProject(project->descriptor));
    auto file = path::join(moved, path::fileName(project->descriptor));
    auto loaded = loadProject(file);
    REQUIRE(loaded);
    CHECK(!loaded->gameError);
    CHECK(loaded->gameFile() == path::join(moved, "Assets/Café adventure.game.json"));
    put(loaded->gameFile(), "{");
    Workspace workspace;
    REQUIRE(workspace.replace(loadProject(file)));
    CHECK(workspace.current()->gameError);
    REQUIRE(fs::remove(loaded->gameFile()));
    CHECK(!workspace.replace(loadProject(file)));
    CHECK(workspace.current()->descriptor == file);
    workspace.close();
    CHECK(!workspace.current());
}

SCHUIMM_TEST(Editor_PortableNames)
{
    const auto parent = scratch();
    for (const std::string name : {"Intro", "東京 café", "Space & time!", "O'Neil-1_2", ".gitignore",
                                  "COM10", "lpt1a", "CONSOLE", "auxiliary", "x.NUL", "a..b"})
        CHECK(validatePortableFilename(name));
    for (const std::string name : {"", ".", "..", "a/b", "a\\b", "a:b", "a?b", "a*b", "a<b", "a>b",
                                  "a|b", "a\"b", "a\tb", "a\x7f", "a\xc2\x85", "a\xff", "a ", "a.",
                                  "con", "aux", "PrN", "NUL.tar.gz", "CONIN$", "conout$.txt", "cOn .json",
                                  "com1", "COM9.ext", "LPT1", "lPt9", "com¹", "LPT².log", "cOM³"}) {
        CHECK(!validatePortableFilename(name));
        CHECK(!createProject({parent, name, "valid"}));
    }
    CHECK(!validatePortableFilename(std::string_view("a\0b", 3)));
    CHECK(!validatePortableFilename(std::string(256, 'x')));
    REQUIRE(fs::listDirectory(parent));
    CHECK(fs::listDirectory(parent)->empty());
}

SCHUIMM_TEST(Editor_Invalid)
{
    const auto parent = scratch();
    const auto file = path::join(parent, "Test.schuimm-project.json");
    CHECK(!loadProject(file));
    for (const auto* text : {"{", "{}", R"({"version":1,"game":"Test.game.json"})",
            R"({"version":2,"assets":"Assets","game":"Test.game.json"})",
            R"({"version":1,"assets":"Missing","game":"Test.game.json"})",
            R"({"version":1,"assets":"../Assets","game":"Test.game.json"})",
            R"({"version":1,"assets":".","game":"/absolute"})"}) {
        put(file, text);
        CHECK(!loadProject(file));
    }
    CHECK(!createProject({parent, "../escape", "id"}));
    CHECK(!createProject({parent, "New", "id", 1, 1}));
    CHECK(!fs::fileInfo(path::join(parent, "New")));
    put(path::join(parent, "New"), "keep");
    CHECK(!createProject({parent, "New", "id"}));
    REQUIRE(fs::fileInfo(path::join(parent, "New")));
    CHECK(fs::fileInfo(path::join(parent, "New"))->size == 4);
    std::string longName(240, 'a');
    CHECK(!createProject({parent, longName, "id"}));
    CHECK(!fs::fileInfo(path::join(parent, longName)));
}

SCHUIMM_TEST(Editor_ExistingGame)
{
    const auto file = path::join(scratch(), "Demo.schuimm-project.json");
    const auto original = path::join(ACTOR_ROOT, "Assets/ActorDemo.game.json");
    const auto bytes = fs::readFile(original);
    REQUIRE(bytes);
    auto demo = loadProject(path::join(ACTOR_ROOT, "ActorDemo.schuimm-project.json"));
    REQUIRE(demo);
    CHECK(demo->gameFile() == original);
    CHECK(!demo->gameError);
    CHECK(*fs::readFile(original) == *bytes);
    const auto dest = path::join(path::parent(file), "ActorDemo.game.json");
    REQUIRE(fs::writeFile(dest, *bytes));
    auto existing = associateGame(file, ".", "ActorDemo.game.json");
    REQUIRE(existing);
    CHECK(!existing->gameError);
    CHECK(*fs::readFile(dest) == *bytes);
}

SCHUIMM_TEST(Editor_Preferences)
{
    const auto parent = scratch();
    const auto file = path::join(parent, "settings.json");
    CHECK(loadPreferences(file).recent.empty());
    auto p = createProject({parent, "Test", "test"});
    REQUIRE(p);
    Preferences prefs;
    prefs.remember(p->descriptor);
    prefs.remember(path::join(parent, "Missing"));
    prefs.remember(p->descriptor);
    CHECK(prefs.recent.size() == 2);
    prefs.appearance = "dark";
    prefs.placed = true;
    prefs.source.points = 16;
    prefs.source.tabs = 6;
    prefs.source.numbers = false;
    prefs.source.wrap = true;
    prefs.x = -20;
    prefs.visual = {true,false,23};
    prefs.explorerPercent = 37;
    prefs.layout = "layout2|name=Output;|";
    REQUIRE(savePreferences(file, prefs));
    auto restored = loadPreferences(file);
    CHECK(restored.source.points == 16 && restored.source.tabs == 6 && !restored.source.numbers && restored.source.wrap);
    CHECK(restored.visual.grid && !restored.visual.snap && restored.visual.spacing == 23);
    CHECK(restored.explorerPercent == 37);
    CHECK(restored.x == -20 && restored.appearance == "dark" && restored.layout == prefs.layout);
    REQUIRE(restored.recent.size() == 1);
    CHECK(restored.recent.front() == p->descriptor);
    prefs.layout = "bad";
    REQUIRE(savePreferences(file, prefs));
    CHECK(loadPreferences(file).layout.empty());
    put(file, R"({"version":1,"layoutVersion":2,"explorerPercent":101,"layout":"layout2|","appearance":"light","window":[1,2,900,700,true]})");
    const auto recovered = loadPreferences(file);
    CHECK(recovered.explorerPercent == 50);
    CHECK(recovered.layout.empty() && recovered.maximised && recovered.appearance == "light");
    for (const auto* text : {"[", R"({"version":2,"appearance":"dark"})", R"({"version":1,"recent":[null],"window":false})"}) {
        put(file, text);
        CHECK(loadPreferences(file).appearance == "system");
        CHECK(!loadPreferences(file).placed);
    }
}
