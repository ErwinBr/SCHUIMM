#include "TestFramework.h"
#include "Editor/Build.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include <algorithm>
#include <thread>

using namespace schuimm;
using namespace schuimm::editor;

namespace {
constexpr auto scriptName = "Scripts/Game.sch";
const std::string start = "{\"event\":\"start\",\"version\":1}\n";
const std::string done = R"({"event":"complete","version":1,"success":true})" "\n";
const std::string stats = R"({"event":"statistics","version":1,"bytes":67,"fingerprint":1,"scripts":1,"converted":1,"reused":0,"removed":0,"published":true})" "\n";
}

SCHUIMM_TEST(Editor_EventStream)
{
    const auto warning = R"({"version":1,"event":"diagnostic","severity":"warning","message":"café","notes":["hint"],"path":"星.sch"})" "\r\n";
    Events stream;
    for (char c : start + warning) stream.consume({&c, 1});
    REQUIRE(stream.reports.size() == 1);
    CHECK(stream.reports[0].path == "星.sch" && stream.reports[0].message.contains("hint"));
    CHECK(!stream.reports[0].revision && stream.reports[0].severity == Severity::Warning);
    stream.consume(warning);
    stream.consume(stats + done);
    CHECK(stream.reports.size() == 2 && stream.successful(0) && !stream.successful(1));
    for (const auto& text : {start, start + done, start + stats, start + stats + done + done,
                             start + std::string(65540, 'x'), start + "{}\n", start + "not json\n",
                             std::string("{\"event\":\"start\",\"version\":2}\n")}) {
        Events bad;
        bad.consume(text);
        CHECK(!bad.successful(0));
    }
}

#ifdef TEST_COMPILER
namespace {
std::string location()
{
    const auto name = "Build café & space " + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    auto root = path::join(EDITOR_TEST_ROOT, name);
    REQUIRE(fs::createDirectory(root, true));
    return root;
}

void waitForExit(Build& job)
{
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (job.active() && std::chrono::steady_clock::now() < until) {
        job.tick();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    REQUIRE(!job.active());
}

void writeText(const std::string& path, std::string_view text)
{
    REQUIRE(fs::writeFile(path, std::as_bytes(std::span(text))));
}
}

SCHUIMM_TEST(Editor_FullGameBuild)
{
    auto root = location();
    auto project = createProject({root, "Hôtel", "test"});
    REQUIRE(project);
    Session session(*project);
    REQUIRE(session.refresh());
    auto script = *session.open(scriptName);
    auto game = *session.open(project->game);
    const auto good = script->text + "# café\n";
    const auto validGame = game->text + "\n";
    REQUIRE(session.edit(scriptName, good));
    REQUIRE(session.edit(project->game, validGame));
    Build job(session, {TEST_COMPILER, ""}, root);
    REQUIRE(job.start(Operation::Build));
    Session concurrent(*project);
    REQUIRE(concurrent.refresh());
    Build parallel(concurrent, {TEST_COMPILER, ""}, root);
    CHECK(!parallel.start(Operation::Build) && !parallel.clean());
    CHECK(!job.start(Operation::Run) && !job.clean());
    CHECK(!script->modified() && !game->modified());
    waitForExit(job);
    REQUIRE(job.state() == State::Succeeded);
    auto archive = fs::readFile(job.archive());
    REQUIRE(archive);
    CHECK(job.events().converted && job.events().published);
    REQUIRE(job.start(Operation::Build));
    waitForExit(job);
    CHECK(job.state() == State::Succeeded && job.events().reused && !job.events().published);
    REQUIRE(job.start(Operation::Rebuild));
    waitForExit(job);
    CHECK(job.state() == State::Succeeded && job.events().converted);
    REQUIRE(session.edit(scriptName, "var count: int = 0\nfunc start_game():\n\tvar count: int = 1\n\tchange_room(start)\n"));
    REQUIRE(job.start(Operation::Build));
    waitForExit(job);
    CHECK(job.state() == State::Succeeded);
    CHECK(std::ranges::any_of(job.events().reports, [](const auto& issue) {
        return issue.severity == Severity::Warning && issue.path == scriptName;
    }));
    REQUIRE(session.edit(scriptName, good));
    REQUIRE(job.start(Operation::Build));
    waitForExit(job);
    REQUIRE(job.state() == State::Succeeded);
    REQUIRE(session.edit(scriptName, "func start_game():\n\tunknown_name()\n"));
    job.observeInputs();
    CHECK(job.stale());
    REQUIRE(job.start(Operation::Run));
    waitForExit(job);
    REQUIRE(job.state() == State::Failed);
    CHECK(*fs::readFile(job.archive()) == *archive);
    CHECK(std::ranges::any_of(session.problems(), [&](const auto& p) {
        return p.origin == Origin::Compiler && p.build == job.id() && p.path == scriptName &&
               p.line == 2 && sourceOffset(script->text, p).has_value();
    }));
    REQUIRE(session.edit(scriptName, good));
    REQUIRE(session.edit(project->game, "{"));
    REQUIRE(job.start(Operation::Build));
    waitForExit(job);
    CHECK(std::ranges::any_of(session.problems(), [&](const auto& p) {
        return p.origin == Origin::Compiler && p.path == project->game && p.line == 1 && p.revision == sourceRevision("{");
    }));
    auto missingScript = validGame;
    missingScript.replace(missingScript.find(scriptName), std::string_view(scriptName).size(), "Scripts/Absent.sch");
    REQUIRE(session.edit(project->game, missingScript));
    REQUIRE(job.start(Operation::Build));
    waitForExit(job);
    CHECK(std::ranges::any_of(job.events().reports, [](const auto& p) {
        return p.path == "Scripts/Absent.sch" && !p.revision && !p.line;
    }));
    REQUIRE(session.edit(project->game, validGame));
    REQUIRE(job.start(Operation::Run));
    job.cancel();
    waitForExit(job);
    CHECK(job.state() == State::Cancelled && *fs::readFile(job.archive()) == *archive);
    REQUIRE(job.start(Operation::Run));
    for (int i = 0; i < 2000 && job.state() == State::Building; ++i) {
        job.tick();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    REQUIRE(job.state() == State::Verifying);
    writeText(job.archive(), "broken");
    waitForExit(job);
    CHECK(job.state() == State::Failed && !job.takeOutput().contains("Playtest  "));
    REQUIRE(job.start(Operation::Run));
    writeText(session.absolute(scriptName), good + "# changed\n");
    waitForExit(job);
    CHECK(job.state() == State::Failed && job.stale());
    REQUIRE(session.edit(scriptName, "# unsaved"));
    writeText(session.absolute(scriptName), "# outside");
    CHECK(!job.start(Operation::Build) && script->conflict && script->text == "# unsaved");
    REQUIRE(session.resolve(scriptName, false));
    REQUIRE(session.edit(scriptName, good));
    Build missing(session, {}, root);
    CHECK(!missing.start(Operation::Build));
    REQUIRE(job.start(Operation::Run));
    waitForExit(job);
    CHECK(job.state() == State::Failed && job.takeOutput().contains("Missing development player"));
    REQUIRE(job.prepareData());
    auto sentinel = path::join(job.data(), "keep");
    writeText(sentinel, "save");
    auto other = createProject({root, "Other", "test"});
    REQUIRE(other);
    Session second(*other);
    Build another(second, {}, root);
    CHECK(another.data() != job.data());
    auto unexpected = path::join(path::parent(job.archive()), "CompiledAssets/mine");
    writeText(unexpected, "unrelated");
    CHECK(!job.clean() && fs::fileInfo(unexpected));
    REQUIRE(fs::remove(unexpected));
    REQUIRE(job.clean());
    CHECK(!fs::fileInfo(job.archive()) && fs::fileInfo(sentinel) && fs::fileInfo(project->descriptor));
}
#endif

SCHUIMM_TEST(Editor_ChildProcess)
{
    Process probe;
    const std::string argument = "星 café $() & | \"quoted\" \\";
    CHECK(!probe.start("relative", {}, EDITOR_TEST_ROOT));
    REQUIRE(probe.start(TEST_PROBE, {argument}, EDITOR_TEST_ROOT));
    std::string output, errors;
    auto run = [&] {
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        while (std::chrono::steady_clock::now() < until) {
            if (auto code = probe.poll(output, errors)) return *code;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return -1;
    };
    CHECK(run() == 17);
    CHECK(output.size() > 262144 && output.ends_with(argument));
    CHECK(errors.size() > 262144 && errors.ends_with("last"));
    REQUIRE(probe.start(TEST_PROBE, {"wait"}, EDITOR_TEST_ROOT));
    REQUIRE(probe.terminate());
    CHECK(run() > 0);
}
