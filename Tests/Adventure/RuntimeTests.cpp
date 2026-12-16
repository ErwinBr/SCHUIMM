// The game session (AdventureRuntime) with the real game build, loaders, program and natives,
// headless: global persistence across rooms, room, object and actor state, coroutine ownership,
// stale references, new sessions, and failures (Adventure.md, "Game sessions").

#include "ScriptTestSupport.h"
#include "TestAssets.h"
#include "TestFramework.h"
#include "TestImage.h"
#include "../Core/ApplicationMocks.h"

#include "Adventure/AdventureInterface.h"
#include "Adventure/AdventureRuntime.h"
#include "Adventure/GameBuild.h"
#include "Adventure/GameSession.h"
#include "Adventure/InterfaceScene.h"
#include "Audio/AudioDevice.h"
#include "Room/RoomResourceLoader.h"
#include "GraphicsResources/GlyphMetricsCache.h"
#include "RoomGraphics/RoomRenderer.h"
#include "Core/Common/StringBuilder.h"
#include "Core/Logging/Logger.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Resource/Image/ImageLoader.h"
#include "Script/Bytecode/BytecodeWriter.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <string_view>

using namespace schuimm;
using namespace schuimm::adventure;

namespace {

std::span<const std::byte> bytesOf(std::string_view text) { return std::as_bytes(std::span(text.data(), text.size())); }

AssetPath asset(std::string_view text) { return AssetPath::parse(text).value(); }

constexpr std::string_view cookAnimation = R"({ "version": 1, "clips": {
  "idle": { "fps": 60, "loop": true, "frames": [ { "image": "Art/sheet.png", "source": [0, 0, 16, 32], "pivot": [8, 32], "hold": 30 } ] },
  "walk": { "fps": 60, "loop": true, "frames": [ { "image": "Art/sheet.png", "source": [16, 0, 16, 32], "pivot": [8, 32], "hold": 6 } ] }
} })";

constexpr std::string_view cookActor = R"({ "version": 1, "id": "cook", "script": "Actors/Cook.sch",
  "animation_resources": { "main": "Art/cook.anim.json" },
  "animations": { "idle": { "any": { "resource": "main", "clip": "idle" } },
                  "walk": { "any": { "resource": "main", "clip": "walk" } } },
  "default_animation": "idle", "default_facing": "south", "perspective_scale": false,
  "movement": { "speed": 100, "walk_animation": "walk", "idle_animation": "idle", "perspective_speed": false } })";

constexpr std::string_view kitchenRoom = R"({ "version": 1, "id": "kitchen", "size": { "width": 400, "height": 300 },
  "script": "Rooms/Kitchen.sch",
  "navigation": { "walkable_areas": [ { "id": "floor", "points": [[0, 0], [400, 0], [400, 300], [0, 300]] } ] },
  "objects": [ { "id": "mug", "position": [50, 50] }, { "id": "oven", "position": [200, 50] } ],
  "actors": [ { "id": "cook", "actor": "Actors/Cook.actor.json", "position": [100, 100] },
              { "id": "cook_2", "actor": "Actors/Cook.actor.json", "position": [300, 200] } ] })";

constexpr std::string_view gardenRoom = R"({ "version": 1, "id": "garden", "size": { "width": 400, "height": 300 },
  "script": "Rooms/Garden.sch",
  "actors": [ { "id": "cook", "actor": "Actors/Cook.actor.json", "position": [50, 50] } ] })";

constexpr std::string_view game = R"({ "version": 1, "id": "kitchen_game", "program": "Scripts/Game.schb",
  "global_scripts": ["Scripts/Global.sch", "Scripts/Interface.sch"],
  "rooms": ["Rooms/Kitchen.room.json", "Rooms/Garden.room.json"] })";

std::string gameWithSettings(std::string_view fields)
{
    return concat(game.substr(0, game.size() - 1), ", ", fields, "}");
}

constexpr std::string_view globalScript = R"(var score: int = 0
var ticks: int = 0
var remembered: actor
var game_state: GameState = GameState.STARTED

func award_points(amount: int):
	score += amount

func delayed_reward():
	wait(0.5)
	score += 100
	print("delayed reward")

func session_ticker():
	while True:
		wait(0.1)
		ticks += 1

func check_cook():
	print("remembered valid " + str(is_valid(remembered)))
	print("remembered is the new cook " + str(remembered == get_actor("cook")))
	print("new cook valid " + str(is_valid(get_actor("cook"))))
)";

constexpr std::string_view interfaceScript = R"(enum GameState:
	STARTED
	FINISHED

enum Verb:
	LOOK
	USE

var selected_verb: Verb = Verb.LOOK
)";

constexpr std::string_view kitchenScript = R"(var kitchen_visited: bool = False
var oven_repaired: bool = False

func describe_mug():
	print("My favourite coffee mug.")

room:
	var visit_action_count: int = 0

	func init():
		set_visible(get_actor("cook_2"), False)

	func ready():
		visit_action_count += 1
		kitchen_visited = True
		print("kitchen ready " + str(visit_action_count))

	func spawn_reward():
		spawn delayed_reward()

object mug:
	func look_at():
		if selected_verb == Verb.LOOK:
			describe_mug()

	func hold():
		var character: actor = get_actor("cook")
		print(is_approaching(character))
		print(is_interacting(character))
		wait(1.0)
		print("held")

	func background():
		spawn delayed_reward()
		wait(1.0)
		print("foreground done")

object oven:
	var inspection_count: int = 0

	func look_at():
		inspection_count += 1
		print("oven inspected " + str(inspection_count))

	func use():
		if not oven_repaired:
			oven_repaired = True
			award_points(10)

	func simmer():
		print(get_position(self))
		wait(0.2)
		inspection_count += 1
		print(inspection_count)

	func typed(amount: int) -> int:
		print(amount)
		return amount

	func instant() -> int:
		return inspection_count

	func broken():
		set_visible(get_object("missing"), False)

	func nested():
		inspection_count += 1
		if inspection_count < 256:
			trigger_event(self, "nested")
		else:
			wait(10.0)
)";

constexpr std::string_view cookScript = R"(var cook_has_been_greeted: bool = False

actor:
	var conversation_count: int = 0

	func talk_to():
		conversation_count += 1
		if not cook_has_been_greeted:
			cook_has_been_greeted = True
			print("Good morning!")
		print("conversations " + str(conversation_count))

	func remember_me():
		remembered = self

	func reward_later():
		spawn delayed_reward()

	func leave():
		walk_to(self, vec2(350, 250))
		print("cook left")

	func background():
		spawn delayed_reward()
		wait(1.0)
		print("foreground done")
)";

constexpr std::string_view gardenScript = R"(room:
	func ready():
		if kitchen_visited:
			print("The kitchen has already been visited.")
		describe_mug()
		print("score " + str(score))
)";

struct Game {
    std::string root = test::makeScratchDirectory("runtime");
    Logger logger{LogLevel::Off};
    script::ScriptHost host{logger};
    std::unique_ptr<AssetLocator> locator;
    std::optional<AdventureNatives> natives;
    std::unique_ptr<AdventureRuntime> runtime;
    std::vector<std::string> output;
    std::vector<script::ScriptError> errors;

    explicit Game(std::string_view extraInterface = {}, Camera2D* camera = nullptr, std::string_view manifest = game)
    {
        write("Art/sheet.png", test::opaquePng(64, 64));
        write("Art/cook.anim.json", cookAnimation);
        write("Actors/Cook.actor.json", cookActor);
        write("Actors/Cook.sch", cookScript);
        write("Rooms/Kitchen.room.json", kitchenRoom);
        write("Rooms/Kitchen.sch", kitchenScript);
        write("Rooms/Garden.room.json", gardenRoom);
        write("Rooms/Garden.sch", gardenScript);
        write("Scripts/Global.sch", globalScript);
        write("Scripts/Interface.sch", concat(interfaceScript, "\n", extraInterface));
        write("Game.game.json", manifest);
        locator = std::make_unique<AssetLocator>(AssetLocator::create(root).value());
        build();
        host.setOutputCallback([this](std::string_view, std::string_view text) { output.emplace_back(text); });
        host.setEventCallback([this](const script::CoroutineEvent& event) {
            if (event.kind == script::CoroutineEvent::Kind::Failed && event.error != nullptr) errors.push_back(*event.error);
        });
        auto bound = AdventureNatives::bind(host.natives());
        REQUIRE(bound.has_value());
        natives = std::move(*bound);
        newSession(camera);
    }

    ~Game()
    {
        runtime.reset();
        host.stopAll();
    }

    void write(std::string_view path, std::string_view text) const { write(path, bytesOf(text)); }
    void write(std::string_view path, std::span<const std::byte> bytes) const
    {
        const std::string file = path::join(root, path);
        REQUIRE(fs::createDirectories(path::parent(file)).has_value());
        REQUIRE(fs::writeFile(file, bytes).has_value());
    }

    // The game build, as schuimmc --game does it: the program written where the game resource
    // says.
    void build()
    {
        auto built = compileGame(*locator, asset("Game.game.json"));
        if (!built) std::fprintf(stderr, "%s\n", built.error().message.c_str());
        REQUIRE(built.has_value());
        if (!(*built)->result.success) std::fprintf(stderr, "%s", script::formatDiagnostics((*built)->result).c_str());
        REQUIRE((*built)->result.success);
        auto bytes = script::writeBytecode((*built)->result.module);
        REQUIRE(bytes.has_value());
        write("Scripts/Game.schb", *bytes);
    }

    void newSession(Camera2D* camera = nullptr, AudioDevice* audio = nullptr)
    {
        runtime.reset();
        auto created = AdventureRuntime::create(host, *natives, *locator, asset("Game.game.json"), camera, nullptr, audio);
        if (!created) std::fprintf(stderr, "%s\n", created.error().message.c_str());
        REQUIRE(created.has_value());
        runtime = std::move(*created);
    }

    void enter(std::string_view room)
    {
        const Status status = runtime->enterRoom(asset(room));
        if (!status) std::fprintf(stderr, "%s\n", status.error().message.c_str());
        REQUIRE(status.has_value());
    }

    void handled(const Result<script::DispatchResult>& result)
    {
        if (!result) std::fprintf(stderr, "%s\n", result.error().message.c_str());
        REQUIRE(result.has_value());
        REQUIRE(result->handled);
    }

    // Frames in the documented order: the runtime (room update, publish), then the scripts.
    void frames(int count = 1, double dt = 0.1)
    {
        for (int i = 0; i < count; ++i) {
            runtime->update(dt);
            host.update(dt);
        }
    }

    [[nodiscard]] std::string joined()
    {
        std::string text;
        for (const std::string& line : output) text += line + "\n";
        for (const script::ScriptError& error : errors) text += script::describe(error) + "\n";
        output.clear();
        errors.clear();
        return text;
    }

    [[nodiscard]] std::int64_t global(std::string_view name) const { return runtime->globals()->find(name)->asInt(); }
};

} // namespace

SCHUIMM_TEST(Runtime_TheBuildFindsEverySourceOnce)
{
    Game g;
    auto sources = discoverGameSources(*g.locator, asset("Game.game.json"));
    REQUIRE(sources.has_value());
    std::vector<std::string> names;
    for (const script::ProjectSource& source : sources->sources) names.push_back(source.file->name());
    // Global scripts in listed order, then per room its script and its actors' scripts; the cook's
    // script, used by three placements in two rooms, takes part once.
    CHECK(names == std::vector<std::string>({"Scripts/Global.sch", "Scripts/Interface.sch", "Rooms/Kitchen.sch",
                                             "Actors/Cook.sch", "Rooms/Garden.sch"}));
    CHECK(sources->sources[3].role == script::ScriptRole::Actor);
    CHECK(sources->sources[4].role == script::ScriptRole::Room);
    // A source in two roles, a missing source, a missing room.
    g.write("Game.game.json", R"({ "version": 1, "id": "g", "program": "Scripts/Game.schb",
        "global_scripts": ["Rooms/Kitchen.sch"], "rooms": ["Rooms/Kitchen.room.json"] })");
    auto twoRoles = discoverGameSources(*g.locator, asset("Game.game.json"));
    REQUIRE(!twoRoles.has_value());
    CHECK(twoRoles.error().message.find("'Rooms/Kitchen.sch' is used as a room script, but Game.game.json uses it as a "
                                        "global script") != std::string::npos);
    g.write("Game.game.json", R"({ "version": 1, "id": "g", "program": "Scripts/Game.schb",
        "global_scripts": ["Scripts/Missing.sch"], "rooms": ["Rooms/Kitchen.room.json"] })");
    auto missing = discoverGameSources(*g.locator, asset("Game.game.json"));
    REQUIRE(!missing.has_value());
    CHECK(missing.error().message.find("Game.game.json: script 'Scripts/Missing.sch'") != std::string::npos);
    g.write("Game.game.json", R"({ "version": 1, "id": "g", "program": "Scripts/Game.schb", "rooms": ["Rooms/Attic.room.json"] })");
    CHECK(!discoverGameSources(*g.locator, asset("Game.game.json")).has_value());
}

SCHUIMM_TEST(Runtime_TheBuildChecksRoomScriptsAgainstTheirRooms)
{
    Game g;
    const auto build = [&]() {
        auto built = compileGame(*g.locator, asset("Game.game.json"));
        REQUIRE(built.has_value());
        return std::move(*built);
    };
    const auto count = [](const script::CompileResult& result, std::string_view text) {
        return std::count_if(result.diagnostics.all().begin(), result.diagnostics.all().end(),
                             [&](const script::Diagnostic& d) { return d.message.find(text) != std::string::npos; });
    };
    // The script and the room resource are each valid, but do not fit: found by the build, at the
    // declaration, before anyone enters the room.
    g.write("Rooms/Kitchen.sch", std::string(kitchenScript) + "\nobject coffee_mug:\n\tfunc look_at():\n\t\tprint(\"My favourite mug.\")\n");
    auto mismatch = build();
    CHECK(!mismatch->result.success);
    const std::string text = script::formatDiagnostics(mismatch->result);
    const std::size_t line = std::count(kitchenScript.begin(), kitchenScript.end(), '\n') + 2;
    CHECK(text.find(concat("Rooms/Kitchen.sch:", line, ":8: error: Room 'kitchen' (Rooms/Kitchen.room.json) has no object "
                           "'coffee_mug'.")) != std::string::npos);
    CHECK(text.find("note: The room's objects are 'mug', 'oven'.") != std::string::npos);
    // Every mismatch of every room in one build; a script shared by two rooms is checked against
    // each of them.
    g.write("Rooms/Kitchen.sch", std::string(kitchenScript) + "\nobject sink:\n\tfunc use():\n\t\tpass\n"
                                                              "object kettle:\n\tfunc use():\n\t\tpass\n");
    // Authored ids are unique in the game, so the scullery has none of the kitchen's objects.
    g.write("Rooms/Scullery.room.json", R"({ "version": 1, "id": "scullery", "size": { "width": 400, "height": 300 },
        "script": "Rooms/Kitchen.sch", "objects": [ { "id": "sink", "position": [3, 3] } ] })");
    g.write("Game.game.json", R"({ "version": 1, "id": "kitchen_game", "program": "Scripts/Game.schb",
        "global_scripts": ["Scripts/Global.sch", "Scripts/Interface.sch"],
        "rooms": ["Rooms/Kitchen.room.json", "Rooms/Garden.room.json", "Rooms/Scullery.room.json"] })");
    auto several = build();
    CHECK(!several->result.success);
    CHECK_EQ(count(several->result, "Room 'kitchen' (Rooms/Kitchen.room.json) has no object 'sink'"), 1);
    CHECK_EQ(count(several->result, "Room 'kitchen' (Rooms/Kitchen.room.json) has no object 'kettle'"), 1);
    CHECK_EQ(count(several->result, "Room 'scullery' (Rooms/Scullery.room.json) has no object 'kettle'"), 1);
    CHECK_EQ(count(several->result, "Room 'scullery' (Rooms/Scullery.room.json) has no object 'mug'"), 1);
    CHECK_EQ(count(several->result, "has no object"), 5); // The scullery has a sink, but no mug or oven.
    // Fixed: the build succeeds, and the runtime keeps checking what it loads.
    g.write("Rooms/Kitchen.sch", kitchenScript);
    g.write("Game.game.json", game);
    CHECK(build()->result.success);
    // Placements are checked against their actor resources too.
    g.write("Rooms/Garden.room.json", R"({ "version": 1, "id": "garden", "size": { "width": 400, "height": 300 },
        "script": "Rooms/Garden.sch",
        "actors": [ { "id": "cook", "actor": "Actors/Cook.actor.json", "position": [50, 50], "animation": "dance" } ] })");
    auto placement = compileGame(*g.locator, asset("Game.game.json"));
    REQUIRE(!placement.has_value());
    CHECK(placement.error().message.find("Rooms/Garden.room.json: actors[0] ('cook'):") != std::string::npos);
    CHECK(placement.error().message.find("dance") != std::string::npos);
}

SCHUIMM_TEST(Runtime_GameResourceValidation)
{
    const auto decode = [](std::string_view text) { return decodeGameResource(bytesOf(text), "Game.game.json"); };
    auto good = decode(game);
    REQUIRE(good.has_value());
    CHECK_EQ(good->id, std::string("kitchen_game"));
    CHECK(good->program == asset("Scripts/Game.schb"));
    CHECK_EQ(good->globalScripts.size(), std::size_t{2});
    CHECK(good->hasRoom(asset("Rooms/Garden.room.json")));
    CHECK(!good->hasRoom(asset("Rooms/Attic.room.json")));
    const auto fails = [&](std::string_view text, std::string_view message) {
        auto result = decode(text);
        if (result) return false;
        if (result.error().message.find(message) == std::string::npos) {
            std::fprintf(stderr, "  got: %s\n", result.error().message.c_str());
            return false;
        }
        return true;
    };
    CHECK(fails(R"({ "version": 2, "id": "g", "program": "a.schb", "rooms": ["r.room.json"] })", "version"));
    CHECK(fails(R"({ "version": 1, "id": "g", "program": "a.sch", "rooms": ["r.room.json"] })",
                "program: must name a compiled program (.schb)"));
    CHECK(fails(R"({ "version": 1, "id": "g", "program": "a.schb", "rooms": [] })", "rooms: a game has at least one room"));
    CHECK(fails(R"({ "version": 1, "id": "g", "program": "a.schb", "rooms": ["r.room.json", "r.room.json"] })",
                "rooms[1]: 'r.room.json' is listed twice"));
    CHECK(fails(R"({ "version": 1, "id": "g", "program": "a.schb", "global_scripts": ["a.schb"], "rooms": ["r.room.json"] })",
                "global_scripts[0]: must name a script source (.sch)"));
    CHECK(fails(R"({ "version": 1, "id": "g", "program": "a.schb", "rooms": ["r.room.json"], "display": {} })", "display"));
    CHECK(!good->exportSettings.has_value());
}

// The virtual resolution (`"resolution"`): 640 x 360 unless given; both sides required and bounded.
SCHUIMM_TEST(Runtime_GameResolution)
{
    const auto decode = [](std::string_view resolution) {
        return decodeGameResource(bytesOf(concat(R"({ "version": 1, "id": "g", "program": "a.schb", "rooms": ["r.room.json"])",
                                                 resolution, " }")),
                                  "Game.game.json");
    };
    auto plain = decode("");
    REQUIRE(plain.has_value());
    CHECK(plain->resolution == (Extent2D{640, 360}));
    auto wide = decode(R"(, "resolution": { "width": 320, "height": 200 })");
    REQUIRE(wide.has_value());
    CHECK(wide->resolution == (Extent2D{320, 200}));
    CHECK(!decode(R"(, "resolution": { "width": 320 })").has_value());
    CHECK(!decode(R"(, "resolution": { "width": 8, "height": 200 })").has_value());
    CHECK(!decode(R"(, "resolution": { "width": 320, "height": 9000 })").has_value());
    CHECK(!decode(R"(, "resolution": { "width": 320, "height": 200, "depth": 1 })").has_value());
}

// The export settings (`"export"`): read as written, each field checked, nothing optional.
SCHUIMM_TEST(Runtime_GameExportSettings)
{
    const auto withExport = [](std::string_view settings) {
        return concat(R"({ "version": 1, "id": "g", "program": "a.schb", "rooms": ["r.room.json"], "export": )", settings, " }");
    };
    const auto decode = [](std::string_view text) { return decodeGameResource(bytesOf(text), "Game.game.json"); };
    auto good = decode(withExport(R"({ "name": "Café Démo", "identifier": "org.example.cafe-demo", "icon": "Export/Icon.png", "file": "CafeDemo_2" })"));
    if (!good) std::printf("    %s\n", good.error().message.c_str());
    REQUIRE(good.has_value());
    REQUIRE(good->exportSettings.has_value());
    CHECK_EQ(good->exportSettings->name, std::string("Café Démo"));
    CHECK_EQ(good->exportSettings->identifier, std::string("org.example.cafe-demo"));
    CHECK(good->exportSettings->icon == asset("Export/Icon.png"));
    CHECK_EQ(good->exportSettings->file, std::string("CafeDemo_2"));
    const auto fails = [&](std::string_view settings, std::string_view message) {
        auto result = decode(withExport(settings));
        if (result) return false;
        if (result.error().message.find(message) == std::string::npos) {
            std::fprintf(stderr, "  got: %s\n", result.error().message.c_str());
            return false;
        }
        return true;
    };
    const std::string_view rest = R"("icon": "Icon.png", "file": "Game")";
    CHECK(fails(concat(R"({ "identifier": "org.example.g", )", rest, " }"), "export.name: missing required property"));
    CHECK(fails(concat(R"({ "name": "", "identifier": "org.example.g", )", rest, " }"), "export.name: an application name is not empty"));
    CHECK(fails(concat(R"({ "name": " Game", "identifier": "org.example.g", )", rest, " }"), "export.name: an application name does not start or end"));
    CHECK(fails(concat(R"({ "name": "A\tB", "identifier": "org.example.g", )", rest, " }"), "export.name: an application name has no control"));
    CHECK(fails(concat(R"({ "name": ")", std::string(65, 'x'), R"(", "identifier": "org.example.g", )", rest, " }"), "export.name: at most 64 bytes"));
    for (const char* identifier : {"game", "org..game", ".org.game", "org.game.", "org.1game", "org.my_game", "org.my game"}) {
        CHECK(fails(concat(R"({ "name": "G", "identifier": ")", identifier, R"(", )", rest, " }"), "export.identifier: expected a reverse-DNS identifier"));
    }
    CHECK(fails(R"({ "name": "G", "identifier": "org.example.g", "icon": "Icon.ico", "file": "Game" })", "export.icon: an icon is a PNG image"));
    CHECK(fails(R"({ "name": "G", "identifier": "org.example.g", "icon": "../Icon.png", "file": "Game" })", "export.icon"));
    for (const char* file : {"", "My Game", "Games/Game", "-game", "Game.exe", "Spielé"}) {
        CHECK(fails(concat(R"({ "name": "G", "identifier": "org.example.g", "icon": "Icon.png", "file": ")", file, R"(" })"),
                    "export.file: expected a file name"));
    }
    CHECK(fails(R"({ "name": "G", "identifier": "org.example.g", "icon": "Icon.png", "file": "Game", "version": "1" })", "version"));
    CHECK(fails(R"("Game")", "export"));
}

SCHUIMM_TEST(Runtime_GlobalsPersistWhileRoomsComeAndGo)
{
    Game g;
    g.enter("Rooms/Kitchen.room.json");
    g.handled(g.runtime->dispatchRoom("ready"));
    g.handled(g.runtime->dispatchObject("oven", "use"));
    g.frames();
    CHECK_EQ(g.joined(), std::string("kitchen ready 1\n"));
    CHECK_EQ(g.global("score"), 10);
    // Another room reads what the kitchen's script changed; the kitchen is gone meanwhile.
    g.enter("Rooms/Garden.room.json");
    g.handled(g.runtime->dispatchRoom("ready"));
    g.frames();
    CHECK_EQ(g.joined(), std::string("The kitchen has already been visited.\nMy favourite coffee mug.\nscore 10\n"));
    // Back in a new kitchen instance: the globals kept their values, the oven is not repaired twice.
    g.enter("Rooms/Kitchen.room.json");
    g.handled(g.runtime->dispatchObject("oven", "use"));
    g.handled(g.runtime->dispatchRoom("ready"));
    g.frames();
    CHECK_EQ(g.global("score"), 10);
    CHECK(g.runtime->globals()->find("oven_repaired")->asBool());
    CHECK_EQ(g.joined(), std::string("kitchen ready 1\n")); // Room variables started afresh.
}

SCHUIMM_TEST(Runtime_GlobalFunctionsOfAnInactiveRoom)
{
    Game g;
    g.enter("Rooms/Garden.room.json");
    // describe_mug is declared in the kitchen's script; the kitchen is not instantiated.
    REQUIRE(g.runtime->start("describe_mug").has_value());
    g.frames();
    CHECK_EQ(g.joined(), std::string("My favourite coffee mug.\n"));
    // Also without any active room.
    g.runtime->leaveRoom();
    REQUIRE(g.runtime->start("describe_mug").has_value());
    g.frames();
    CHECK_EQ(g.joined(), std::string("My favourite coffee mug.\n"));
}

SCHUIMM_TEST(Runtime_RoomAndObjectStateBelongToTheInstance)
{
    Game g;
    g.enter("Rooms/Kitchen.room.json");
    g.handled(g.runtime->dispatchRoom("ready"));
    g.handled(g.runtime->dispatchRoom("ready"));
    g.handled(g.runtime->dispatchObject("oven", "look_at"));
    g.handled(g.runtime->dispatchObject("oven", "look_at"));
    g.handled(g.runtime->dispatchObject("mug", "look_at"));
    g.frames();
    CHECK_EQ(g.joined(), std::string("kitchen ready 1\nkitchen ready 2\noven inspected 1\noven inspected 2\n"
                                     "My favourite coffee mug.\n"));
    const std::shared_ptr<script::BehaviourInstance> oven = g.runtime->activeRoom()->objectScript("oven");
    CHECK_EQ(oven->find("inspection_count")->asInt(), 2);
    // A new instance of the room: room and object variables start again.
    g.enter("Rooms/Garden.room.json");
    CHECK(oven->isExpired());
    g.enter("Rooms/Kitchen.room.json");
    g.output.clear();
    g.handled(g.runtime->dispatchRoom("ready"));
    g.handled(g.runtime->dispatchObject("oven", "look_at"));
    g.frames();
    CHECK_EQ(g.joined(), std::string("kitchen ready 1\noven inspected 1\n"));
    // A missing handler is no error; wrong arguments are.
    CHECK(!g.runtime->dispatchObject("mug", "use")->handled);
    CHECK(!g.runtime->dispatchObject("oven", "use", {script::Value::fromInt(1)}).has_value());
    CHECK(!g.runtime->dispatchObject("sink", "use").has_value()); // No such object.
}

SCHUIMM_TEST(Runtime_ActorsOfOneScriptHaveTheirOwnState)
{
    Game g;
    g.enter("Rooms/Kitchen.room.json");
    g.handled(g.runtime->dispatchActor("cook", "talk_to"));
    g.handled(g.runtime->dispatchActor("cook", "talk_to"));
    g.handled(g.runtime->dispatchActor("cook_2", "talk_to"));
    g.frames();
    CHECK_EQ(g.joined(), std::string("Good morning!\nconversations 1\nconversations 2\nconversations 1\n"));
    room::RoomInstance& kitchen = *g.runtime->activeRoom();
    CHECK_EQ(kitchen.actorScript("cook")->find("conversation_count")->asInt(), 2);
    CHECK_EQ(kitchen.actorScript("cook_2")->find("conversation_count")->asInt(), 1);
    // The global declared in the actor script is shared by both cooks.
    CHECK(g.runtime->globals()->find("cook_has_been_greeted")->asBool());
    CHECK(!g.runtime->dispatchActor("nobody", "talk_to").has_value());
    CHECK(!g.runtime->dispatchActor("cook", "dance")->handled);
}

SCHUIMM_TEST(Runtime_InitSeesEveryEntityOfTheRoom)
{
    Game g;
    g.enter("Rooms/Kitchen.room.json");
    CHECK(g.runtime->activeRoom()->actor("cook_2")->visible());
    g.handled(g.runtime->dispatchRoom("init"));
    g.frames();
    CHECK(g.joined().empty());
    CHECK(!g.runtime->activeRoom()->actor("cook_2")->visible());
}

SCHUIMM_TEST(Runtime_CoroutinesKeepTheirOwner)
{
    Game g;
    g.enter("Rooms/Kitchen.room.json");
    REQUIRE(g.runtime->start("session_ticker").has_value());
    g.handled(g.runtime->dispatchRoom("spawn_reward"));         // Room-owned: spawns a global function.
    g.handled(g.runtime->dispatchActor("cook", "reward_later")); // Actor-owned, the same.
    g.frames(2);
    CHECK_EQ(g.runtime->activeRoom()->activeCoroutineCount(), std::size_t{2}); // The two delayed rewards.
    CHECK_EQ(g.runtime->sessionCoroutineCount(), std::size_t{1});
    // Destroying the room cancels its own and its actors' coroutines, also the global functions
    // they spawned; the session's ticker goes on.
    g.enter("Rooms/Garden.room.json");
    const std::int64_t ticks = g.global("ticks");
    g.frames(10);
    CHECK_EQ(g.joined(), std::string());
    CHECK_EQ(g.global("score"), 0);
    CHECK(g.global("ticks") > ticks);
    CHECK_EQ(g.runtime->sessionCoroutineCount(), std::size_t{1});
    // A session-owned call of the same global function survives room changes.
    REQUIRE(g.runtime->start("delayed_reward").has_value());
    g.frames();
    g.enter("Rooms/Kitchen.room.json");
    g.frames(10);
    CHECK_EQ(g.joined(), std::string("delayed reward\n"));
    CHECK_EQ(g.global("score"), 100);
}

SCHUIMM_TEST(Runtime_OldReferencesStayInvalid)
{
    Game g;
    g.enter("Rooms/Kitchen.room.json");
    g.handled(g.runtime->dispatchActor("cook", "remember_me"));
    g.frames();
    // The kitchen and its cook are destroyed and created again: same placement id, new actor.
    g.enter("Rooms/Garden.room.json");
    g.enter("Rooms/Kitchen.room.json");
    REQUIRE(g.runtime->start("check_cook").has_value());
    g.frames();
    CHECK_EQ(g.joined(), std::string("remembered valid False\nremembered is the new cook False\nnew cook valid True\n"));
}

SCHUIMM_TEST(Runtime_ANewSessionStartsAfresh)
{
    Game g;
    g.enter("Rooms/Kitchen.room.json");
    REQUIRE(g.runtime->start("session_ticker").has_value());
    g.handled(g.runtime->dispatchObject("oven", "use"));
    g.handled(g.runtime->dispatchActor("cook", "leave")); // Suspended in walk_to: a pending operation.
    g.frames(2);
    REQUIRE(g.runtime->activeRoom()->actor("cook")->isWalking());
    CHECK_EQ(g.global("score"), 10);
    // Ending the session with suspended coroutines and a pending walk is safe.
    g.runtime.reset();
    CHECK_EQ(g.host.activeCount(), std::size_t{0});
    CHECK(!g.natives->inSession());
    // Without a session, the adventure natives refuse to work.
    script::SourceFile probe("Probe.sch", "func main():\n\tprint(is_valid(get_actor(\"cook\")))\n");
    const script::ProjectSource source{&probe, script::ScriptRole::Global};
    auto compiled = script::compileProject(std::span<const script::ProjectSource>(&source, 1),
                                           script::CompileOptions{.optimize = true, .interfaces = {&adventureInterface()}});
    REQUIRE(compiled.success);
    auto program = script::Program::link(compiled.module, g.host.natives(), "probe");
    REQUIRE(program.has_value());
    REQUIRE(g.host.start(*program, "main").has_value());
    g.host.update(0.1);
    REQUIRE(g.errors.size() == 1);
    CHECK(g.errors[0].message.find("no adventure game session is running") != std::string::npos);
    g.errors.clear();
    // A new game: every global at its initial value, nothing left running.
    g.newSession();
    CHECK_EQ(g.global("score"), 0);
    CHECK_EQ(g.global("ticks"), 0);
    CHECK(!g.runtime->globals()->find("oven_repaired")->asBool());
    CHECK(g.runtime->activeRoom() == nullptr);
    CHECK_EQ(g.runtime->sessionCoroutineCount(), std::size_t{0});
    g.enter("Rooms/Kitchen.room.json");
    g.handled(g.runtime->dispatchRoom("ready"));
    g.frames();
    CHECK_EQ(g.joined(), std::string("kitchen ready 1\n"));
}

SCHUIMM_TEST(Runtime_FailuresLeaveTheSessionUsable)
{
    Game g;
    // One session per natives binding.
    auto second = AdventureRuntime::create(g.host, *g.natives, *g.locator, asset("Game.game.json"));
    REQUIRE(!second.has_value());
    CHECK(second.error().code == ErrorCode::InvalidState);
    // Only the game's rooms; a failed enter keeps the current room.
    g.enter("Rooms/Kitchen.room.json");
    room::RoomInstance* kitchen = g.runtime->activeRoom();
    const Status unknown = g.runtime->enterRoom(asset("Rooms/Attic.room.json"));
    REQUIRE(!unknown.has_value());
    CHECK(unknown.error().code == ErrorCode::InvalidArgument);
    CHECK(unknown.error().message.find("is not a room of the game 'kitchen_game'") != std::string::npos);
    CHECK(g.runtime->activeRoom() == kitchen);
    g.write("Rooms/Garden.room.json", R"({ "version": 1, "id": "garden", "size": { "width": 0, "height": 300 } })");
    g.runtime->library().unloadAll();
    CHECK(!g.runtime->enterRoom(asset("Rooms/Garden.room.json")).has_value());
    CHECK(g.runtime->activeRoom() == kitchen);
    // Without a room, dispatching does nothing.
    g.runtime->leaveRoom();
    CHECK(!g.runtime->dispatchRoom("ready")->handled);
    CHECK(!g.runtime->dispatchObject("oven", "use")->handled);
    CHECK(!g.runtime->dispatchActor("cook", "talk_to")->handled);
    CHECK(!g.runtime->start("no_such_function").has_value());
    // A missing or broken program fails the session's creation.
    g.runtime.reset();
    REQUIRE(fs::remove(path::join(g.root, "Scripts/Game.schb")).has_value());
    auto noProgram = AdventureRuntime::create(g.host, *g.natives, *g.locator, asset("Game.game.json"));
    REQUIRE(!noProgram.has_value());
    CHECK(noProgram.error().message.find("Game.game.json: program:") != std::string::npos);
    g.write("Scripts/Game.schb", "not bytecode");
    auto broken = AdventureRuntime::create(g.host, *g.natives, *g.locator, asset("Game.game.json"));
    REQUIRE(!broken.has_value());
    CHECK(broken.error().message.find("cannot be loaded") != std::string::npos);
    CHECK(!g.natives->inSession());
}

SCHUIMM_TEST(Runtime_CursorResourcesValidateIdentifiersImagesHotspotsAndDefault)
{
    Game g;
    const auto gamePath = asset("Game.game.json");
    const auto load = [&](std::string_view fields) {
        g.write(gamePath.view(), gameWithSettings(fields));
        return loadGameResource(*g.locator, gamePath);
    };
    auto valid = load(R"("cursors": [{"id":"look","image":"Art/sheet.png","hotspot":[63,0]}], "default_cursor":"look")");
    REQUIRE(valid.has_value());
    CHECK_EQ(valid->cursors.size(), std::size_t{1});
    CHECK(valid->defaultCursor == std::optional<std::size_t>{0});
    CHECK(valid->cursors[0].hotspot == (Vec2{63, 0}));
    CHECK(!valid->pixelPerfect);
    auto noDefault = load(R"("cursors": [{"id":"look","image":"Art/sheet.png","hotspot":[0,0]}])");
    REQUIRE(noDefault.has_value());
    CHECK(!noDefault->defaultCursor.has_value());

    // An animated cursor: its clip resolved, no image or hotspot.
    g.write("Art/busy.anim.json", R"({ "version": 1, "clips": { "spin": { "fps": 12, "loop": true, "frames": [
      { "image": "Art/sheet.png", "source": [0, 0, 16, 16], "pivot": [8, 8], "hold": 1 } ] } } })");
    auto animated = load(R"("cursors": [{"id":"busy","animation":"Art/busy.anim.json","clip":"spin"}], "default_cursor":"busy")");
    REQUIRE(animated.has_value());
    CHECK(animated->cursors[0].isAnimated());
    CHECK(!animated->cursors[0].image.has_value());
    CHECK(animated->cursors[0].resolved.isValid());
    CHECK_EQ(animated->cursors[0].resolved.length(), 1u);

    g.write("Art/broken.png", "invalid image");
    struct InvalidCursor {
        std::string_view fields;
        std::string_view property;
    };
    for (const auto& [fields, property] : {
             InvalidCursor{R"("cursors": [{"id":"look","image":"Art/sheet.png","hotspot":[0,0]},
                                          {"id":"look","image":"Art/sheet.png","hotspot":[0,0]}])", "cursors[1].id"},
             InvalidCursor{R"("cursors": [{"id":"look","image":"Art/missing.png","hotspot":[0,0]}])", "cursors[0].image"},
             InvalidCursor{R"("cursors": [{"id":"look","image":"Art/broken.png","hotspot":[0,0]}])", "cursors[0].image"},
             InvalidCursor{R"("cursors": [{"id":"look","image":"Art/sheet.png","hotspot":[64,0]}])", "cursors[0].hotspot"},
             InvalidCursor{R"("cursors": [{"id":"look","image":"Art/sheet.png","hotspot":[0,-1]}])", "cursors[0].hotspot[1]"},
             InvalidCursor{R"("cursors": [{"id":"look","image":"Art/sheet.png","hotspot":[0.5,1]}])", "cursors[0].hotspot[0]"},
             InvalidCursor{R"("cursors": [], "default_cursor":"missing")", "default_cursor"},
             InvalidCursor{R"("cursors": [{"id":"busy","image":"Art/sheet.png","animation":"Art/busy.anim.json","clip":"spin"}])",
                           "cursors[0].image: a cursor has either an image or an animation"},
             InvalidCursor{R"("cursors": [{"id":"busy","hotspot":[0,0],"animation":"Art/busy.anim.json","clip":"spin"}])",
                           "cursors[0].hotspot: an animated cursor takes its hotspot from the pivot of each frame"},
             InvalidCursor{R"("cursors": [{"id":"busy","animation":"Art/busy.anim.json"}])", "cursors[0]"},
             InvalidCursor{R"("cursors": [{"id":"busy","image":"Art/sheet.png","hotspot":[0,0],"clip":"spin"}])",
                           "cursors[0].clip: a clip needs an \"animation\""},
             InvalidCursor{R"("cursors": [{"id":"busy","animation":"Art/busy.anim.json","clip":"whirl"}])",
                           "cursors[0].clip: no clip 'whirl' in 'Art/busy.anim.json'"},
             InvalidCursor{R"("cursors": [{"id":"busy","animation":"Art/missing.anim.json","clip":"spin"}])", "cursors[0].animation"},
             InvalidCursor{R"("pixel_perfect": "true")", "pixel_perfect"},
         }) {
        const auto invalid = load(fields);
        REQUIRE(!invalid.has_value());
        CHECK(invalid.error().message.contains(property));
    }
}

SCHUIMM_TEST(Runtime_AnimatedCursorsPlayOnTheirOwnClock)
{
    test::MockWindow window;
    test::FakeRenderer renderer;
    // Names in variables: the first build (in the constructor) knows none of these cursors.
    Game g(R"(func busy():
	var id: string = "busy"
	set_cursor(id)

func look():
	var id: string = "look"
	set_cursor(id)

func settle():
	var id: string = "settle"
	set_cursor(id)

func key_cursor():
	add_inventory(get_item("key"))
	set_cursor(get_item("key"))

func pause_now():
	pause_game()
)");
    // "spin" turns through frames of different sizes and pivots on two images; "settle" plays once.
    g.write("Art/spin_a.png", test::opaquePng(32, 16));
    g.write("Art/spin_b.png", test::opaquePng(16, 32));
    g.write("Art/busy.anim.json", R"({ "version": 1, "clips": {
      "spin": { "fps": 12, "loop": true, "frames": [
        { "image": "Art/spin_a.png", "source": [0, 0, 16, 16], "pivot": [8, 8], "hold": 1 },
        { "image": "Art/spin_b.png", "source": [0, 0, 16, 32], "pivot": [8, 16], "hold": 1 },
        { "image": "Art/spin_a.png", "source": [16, 0, 16, 16], "pivot": [2, 3], "hold": 1 } ] },
      "settle": { "fps": 12, "loop": false, "frames": [
        { "image": "Art/spin_a.png", "source": [0, 0, 16, 16], "pivot": [8, 8], "hold": 1 },
        { "image": "Art/spin_b.png", "source": [0, 0, 16, 32], "pivot": [0, 0], "hold": 1 } ] } } })");
    g.write("Items/Key.item.json", R"({"version":1,"id":"key","sprite":"Art/sheet.png","hotspot":[1,1]})");
    g.write("Game.game.json", gameWithSettings(R"("items": ["Items/Key.item.json"],
        "cursors": [{"id":"busy","animation":"Art/busy.anim.json","clip":"spin"},
                    {"id":"settle","animation":"Art/busy.anim.json","clip":"settle"},
                    {"id":"look","image":"Art/sheet.png","hotspot":[5,7]}], "default_cursor":"busy")"));
    g.build();
    g.newSession();
    auto& runtime = *g.runtime;
    ResourceCache<Image> images(*g.locator, loadImage);
    TextureCache textures(renderer, images);
    window.windowSize = {640, 360};
    window.pixelSize = {640, 360};
    window.pointer = Vec2{100, 200};
    REQUIRE(runtime.attachCursorDisplay(window, textures, {.virtualResolution = {640, 360}}).has_value());
    CHECK(window.nativeCursorHidden);
    CHECK_EQ(renderer.texturesCreated, 3); // Both images of the clips, and the static cursor's.
    const auto drawn = [&] {
        renderer.sprites.clear();
        runtime.drawCursor(renderer);
        REQUIRE(renderer.sprites.size() == 1);
        return renderer.sprites.back();
    };
    // The default cursor plays from the start: each frame's pivot on the pointer, its rectangle
    // of its own image.
    Sprite sprite = drawn();
    CHECK(sprite.destination == (RectF{92, 192, 16, 16}));
    CHECK(sprite.source == std::optional<RectF>(RectF{0, 0, 16, 16}));
    const Texture* first = sprite.texture;
    g.frames(1, 1.0 / 12.0);
    sprite = drawn();
    CHECK(sprite.destination == (RectF{92, 184, 16, 32}));
    CHECK(sprite.texture != first);
    CHECK(drawn().destination == sprite.destination); // Drawing advances nothing.
    g.frames(1, 1.0 / 12.0);
    sprite = drawn();
    CHECK(sprite.destination == (RectF{98, 197, 16, 16}));
    CHECK(sprite.source == std::optional<RectF>(RectF{16, 0, 16, 16}));
    // Selecting it again changes nothing; another cursor and back plays it from the start.
    REQUIRE(runtime.start("busy").has_value());
    g.frames(1, 0.0);
    CHECK(drawn().destination == (RectF{98, 197, 16, 16}));
    REQUIRE(runtime.start("look").has_value());
    g.frames(1, 0.0);
    CHECK(drawn().destination == (RectF{95, 193, 64, 64}));
    REQUIRE(runtime.start("busy").has_value());
    g.frames(1, 0.0);
    CHECK(drawn().destination == (RectF{92, 192, 16, 16}));
    // After an item cursor too.
    g.frames(1, 1.0 / 12.0);
    REQUIRE(runtime.start("key_cursor").has_value());
    g.frames(1, 0.0);
    CHECK(drawn().destination == (RectF{99, 199, 64, 64}));
    REQUIRE(runtime.start("busy").has_value());
    g.frames(1, 0.0);
    CHECK(drawn().destination == (RectF{92, 192, 16, 16}));
    // A clip that does not loop holds its last frame.
    REQUIRE(runtime.start("settle").has_value());
    g.frames(1, 0.0);
    g.frames(5, 1.0);
    CHECK(drawn().destination == (RectF{100, 200, 16, 32}));
    // The game's pause does not stop an animated cursor.
    REQUIRE(runtime.start("busy").has_value());
    g.frames(1, 0.0);
    REQUIRE(runtime.start("pause_now").has_value());
    g.frames(1, 0.0);
    CHECK(drawn().destination == (RectF{92, 192, 16, 16}));
    g.frames(1, 1.0 / 12.0);
    CHECK(drawn().destination == (RectF{92, 184, 16, 32}));
    CHECK(g.errors.empty());
}

SCHUIMM_TEST(Runtime_GameBuildValidatesLiteralCursorSelections)
{
    Game g;
    const auto path = asset("Game.game.json");
    g.write(path.view(), gameWithSettings(R"("cursors": [{"id":"look","image":"Art/sheet.png","hotspot":[0,0]}])"));
    g.write("Scripts/Interface.sch", concat(interfaceScript, R"(
func select_cursor(id: string):
	set_cursor("look")
	set_cursor("")
	set_cursor(id)
)"));
    g.write("Rooms/Garden.sch", "room:\n\tfunc ready():\n\t\tpass\n");
    g.write("Rooms/Kitchen.sch", R"(room:
	func ready():
		set_cursor("local handler")

	func set_cursor(id: string):
		print(id)
)");
    auto valid = compileGame(*g.locator, path);
    REQUIRE(valid.has_value());
    if (!valid.value()->result.success) std::fprintf(stderr, "%s", script::formatDiagnostics(valid.value()->result).c_str());
    CHECK(valid.value()->result.success);

    g.write("Rooms/Kitchen.sch", R"(room:
	func ready():
		if False:
			set_cursor("loook")
)");
    g.write("Actors/Cook.sch", R"(actor:
	func ready():
		spawn set_cursor("actor_typo")
)");
    auto invalid = compileGame(*g.locator, path);
    REQUIRE(invalid.has_value());
    CHECK(!invalid.value()->result.success);
    const auto diagnostics = script::formatDiagnostics(invalid.value()->result);
    CHECK(diagnostics.contains("Rooms/Kitchen.sch:4:15: error: Unknown cursor 'loook'"));
    CHECK(diagnostics.contains("Actors/Cook.sch:3:20: error: Unknown cursor 'actor_typo'"));
}

SCHUIMM_TEST(Runtime_CursorUsesTheCurrentViewportAndRestoresNativeVisibility)
{
    test::MockWindow window;
    test::FakeRenderer renderer;
    Camera2D camera({640, 360});
    camera.setPosition({210, 150});
    camera.setZoom(2.0f);
    Game g(R"(func probe_cursor():
	print("cursor: " + get_cursor())
	print(is_cursor_visible())
	print(get_mouse_screen_position())
	print(is_valid(get_mouse_over()))

func use_look_cursor():
	set_cursor("look")

func hide_cursor():
	set_cursor_visible(False)

func show_cursor():
	set_cursor_visible(True)

func native_cursor():
	set_cursor("")

func unknown_cursor():
	var id: string = "missing"
	set_cursor(id)
)", &camera, gameWithSettings(R"(
        "cursors": [{"id":"default","image":"Art/sheet.png","hotspot":[0,0]},
                    {"id":"look","image":"Art/sheet.png","hotspot":[5,7]}], "default_cursor":"default")"));
    auto& runtime = *g.runtime;
    g.enter("Rooms/Kitchen.room.json");
    camera.setZoom(2.0f); // Entering a room resets the camera; this test looks from here.
    camera.setPosition({210, 150});
    ResourceCache<Image> images(*g.locator, loadImage);
    TextureCache textures(renderer, images);
    window.windowSize = {640, 640};
    window.pixelSize = {1280, 1280};
    window.pointer = Vec2{100, 200};
    REQUIRE(runtime.attachCursorDisplay(window, textures, {.virtualResolution = {640, 360}}).has_value());
    CHECK(window.nativeCursorHidden);
    CHECK_EQ(renderer.texturesCreated, 1);

    renderer.setView(camera.viewTransform());
    renderer.fillRect({0, 0, 640, 360}, Color::black(), 100);
    runtime.drawCursor(renderer);
    REQUIRE(renderer.sprites.size() == 2);
    CHECK(renderer.sprites.back().destination == (RectF{100, 60, 64, 64}));
    CHECK(renderer.lastSpriteView == Transform2D::identity());
    CHECK(renderer.view() == camera.viewTransform());

    REQUIRE(runtime.start("probe_cursor").has_value());
    g.frames();
    CHECK_EQ(g.joined(), std::string("cursor: default\nTrue\nvec2(100.0, 60.0)\nTrue\n"));
    REQUIRE(runtime.start("use_look_cursor").has_value());
    g.frames();
    REQUIRE(runtime.start("probe_cursor").has_value());
    g.frames();
    CHECK_EQ(g.joined(), std::string("cursor: look\nTrue\nvec2(100.0, 60.0)\nTrue\n"));
    renderer.sprites.clear();
    runtime.drawCursor(renderer);
    REQUIRE(renderer.sprites.size() == 1);
    CHECK(renderer.sprites.back().destination == (RectF{95, 53, 64, 64}));

    // Moving into a letterbox, leaving the window and losing focus give the OS its cursor back.
    renderer.sprites.clear();
    runtime.collectInput(MouseMovedEvent{{100, 20}});
    CHECK(!window.nativeCursorHidden);
    runtime.drawCursor(renderer);
    CHECK(renderer.sprites.empty());
    runtime.collectInput(MouseMovedEvent{{100, 200}});
    CHECK(window.nativeCursorHidden);
    runtime.collectInput(MouseExitedEvent{});
    CHECK(!window.nativeCursorHidden);
    window.focused = false;
    runtime.collectInput(FocusChangedEvent{false});
    runtime.collectInput(MouseMovedEvent{{100, 200}});
    CHECK(!window.nativeCursorHidden);
    window.focused = true;
    runtime.collectInput(FocusChangedEvent{true});
    CHECK(window.nativeCursorHidden);
    window.minimized = true;
    runtime.collectInput(MinimizedChangedEvent{true});
    CHECK(!window.nativeCursorHidden);
    window.minimized = false;
    runtime.collectInput(MinimizedChangedEvent{false});
    CHECK(window.nativeCursorHidden);

    g.enter("Rooms/Garden.room.json");
    runtime.drawCursor(renderer);
    REQUIRE(renderer.sprites.size() == 1);
    CHECK(renderer.sprites.back().destination == (RectF{95, 53, 64, 64}));
    renderer.sprites.clear();
    runtime.leaveRoom();
    runtime.drawCursor(renderer);
    REQUIRE(renderer.sprites.size() == 1);
    CHECK(renderer.sprites.back().destination == (RectF{95, 53, 64, 64}));
    renderer.sprites.clear();
    REQUIRE(runtime.start("hide_cursor").has_value());
    g.frames();
    runtime.drawCursor(renderer);
    CHECK(window.nativeCursorHidden);
    CHECK(renderer.sprites.empty());
    REQUIRE(runtime.start("unknown_cursor").has_value());
    g.frames();
    CHECK(g.joined().contains("unknown cursor 'missing'"));
    REQUIRE(runtime.start("probe_cursor").has_value());
    g.frames();
    CHECK_EQ(g.joined(), std::string("cursor: look\nFalse\nvec2(100.0, 60.0)\nFalse\n"));
    REQUIRE(runtime.start("native_cursor").has_value());
    g.frames();
    runtime.drawCursor(renderer);
    CHECK(window.nativeCursorHidden);
    CHECK(renderer.sprites.empty());
    REQUIRE(runtime.start("show_cursor").has_value());
    g.frames();
    runtime.drawCursor(renderer);
    CHECK(!window.nativeCursorHidden);
    CHECK(renderer.sprites.empty());

    REQUIRE(runtime.start("use_look_cursor").has_value());
    g.frames();
    runtime.drawCursor(renderer);
    CHECK(window.nativeCursorHidden);
    g.newSession();
    CHECK(!window.nativeCursorHidden);
    REQUIRE(g.runtime->start("probe_cursor").has_value());
    g.frames();
    CHECK_EQ(g.joined(), std::string("cursor: default\nTrue\nvec2(0.0, 0.0)\nFalse\n"));
}

SCHUIMM_TEST(Runtime_CanHideNativeCursorWithoutCursorResources)
{
    test::MockWindow window;
    test::FakeRenderer renderer;
    Game g(R"(func hide_pointer():
	set_cursor_visible(False)

func show_pointer():
	set_cursor_visible(True)
)");
    ResourceCache<Image> images(*g.locator, loadImage);
    TextureCache textures(renderer, images);
    window.pointer = Vec2{100, 100};
    auto& runtime = *g.runtime;
    REQUIRE(runtime.attachCursorDisplay(window, textures, {}).has_value());
    CHECK(!window.nativeCursorHidden);
    REQUIRE(runtime.start("hide_pointer").has_value());
    g.frames();
    runtime.drawCursor(renderer);
    CHECK(window.nativeCursorHidden);
    CHECK(renderer.sprites.empty());
    CHECK_EQ(renderer.texturesCreated, 0);

    runtime.collectInput(MouseExitedEvent{});
    CHECK(!window.nativeCursorHidden);
    runtime.collectInput(MouseMovedEvent{*window.pointer});
    CHECK(window.nativeCursorHidden);
    window.focused = false;
    runtime.collectInput(FocusChangedEvent{false});
    CHECK(!window.nativeCursorHidden);
    window.focused = true;
    runtime.collectInput(FocusChangedEvent{true});
    CHECK(window.nativeCursorHidden);
    REQUIRE(runtime.start("show_pointer").has_value());
    g.frames();
    runtime.drawCursor(renderer);
    CHECK(!window.nativeCursorHidden);
}

SCHUIMM_TEST(Runtime_PixelPerfectSnapsCameraAndCursorArtwork)
{
    test::MockWindow window;
    test::FakeRenderer renderer;
    Camera2D camera({640, 360});
    camera.setPosition({210.25f, 150.25f});
    camera.setZoom(2.0f);
    Game g;
    ResourceCache<Image> images(*g.locator, loadImage);
    TextureCache textures(renderer, images);
    window.windowSize = window.pixelSize = {960, 540};
    window.pointer = Vec2{151, 91};
    for (const bool snap : {true, false}) {
        g.write("Game.game.json", gameWithSettings(concat(
            R"("cursors": [{"id":"look","image":"Art/sheet.png","hotspot":[5,7]}], "default_cursor":"look", "pixel_perfect": )",
            snap ? "true" : "false")));
        g.newSession(&camera);
        auto& runtime = *g.runtime;
        REQUIRE(runtime.attachCursorDisplay(window, textures, {}).has_value());
        CHECK_EQ(camera.pixelSnap(), snap);
        CHECK(camera.viewTransform().apply({}) == (snap ? Vec2{-101, -121} : Vec2{-100.5f, -120.5f}));

        const auto pointer = runtime.context().input().screenPosition();
        REQUIRE(pointer.has_value());
        CHECK_NEAR(pointer->x, 151.0 / 1.5, 1e-5);
        CHECK_NEAR(pointer->y, 91.0 / 1.5, 1e-5);
        renderer.sprites.clear();
        runtime.drawCursor(renderer);
        REQUIRE(renderer.sprites.size() == 1);
        const auto& bounds = renderer.sprites.back().destination;
        CHECK_EQ(bounds.x, snap ? 96.0f : pointer->x - 5.0f);
        CHECK_EQ(bounds.y, snap ? 54.0f : pointer->y - 7.0f);
        CHECK(runtime.context().input().screenPosition() == pointer);
    }
}

SCHUIMM_TEST(Runtime_InputPreservesTransitionsAndCapturedRoomPositions)
{
    Camera2D camera({200, 100});
    camera.setPosition({100, 90});
    camera.setZoom(2.0f);
    Game g(R"(func mouse_pressed(button: MouseButton, position: vec2, target: entity):
	print(button)
	print(position)
	if button == MouseButton.LEFT:
		wait(0.3)
		print(position)

func mouse_released(button: MouseButton, position: vec2, target: entity):
	print(is_mouse_down(button))
	print(position)

func key_pressed(key: Key):
	print(key)
	print(is_key_down(key))

func key_released(key: Key):
	print(is_key_down(key))

func mouse_moved(position: vec2):
	print(position)

func mouse_scrolled(delta: vec2):
	print(delta)

func pointer_probe():
	print(get_mouse_position())
	print(get_mouse_screen_position())
	print(room_to_screen(screen_to_room(vec2(10, 20))))
)", &camera);
    auto& runtime = *g.runtime;
    runtime.configureInput({300, 300}, {600, 600}, {.virtualResolution = {200, 100}}, true, false);
    g.enter("Rooms/Kitchen.room.json");
    camera.setZoom(2.0f); // Entering a room resets the camera; this test looks from here.
    camera.setPosition({100, 90});
    runtime.collectInput(MouseMovedEvent{{0, 10}}); // Letterbox.
    runtime.collectInput(MouseButtonEvent{MouseButton::Left, true, {0, 10}});
    runtime.collectInput(MouseWheelEvent{{0, 10}, Vec2{150, 10}}); // Letterbox.
    runtime.collectInput(MouseButtonEvent{MouseButton::Left, true, {150, 150}});
    runtime.collectInput(MouseMovedEvent{{150, 120}});
    runtime.collectInput(KeyEvent{Key::LeftShift, true, false});
    runtime.collectInput(KeyEvent{Key::LeftShift, true, true});
    runtime.collectInput(KeyEvent{Key::LeftShift, false, false});
    runtime.collectInput(MouseMovedEvent{{120, 150}}); // Latest motion, after key transitions.
    runtime.collectInput(MouseButtonEvent{MouseButton::Left, false, {150, 150}});
    runtime.collectInput(MouseWheelEvent{{0, 2}, Vec2{150, 150}});
    camera.setPosition({130, 90});
    runtime.collectInput(MouseButtonEvent{MouseButton::Right, true, {180, 150}});
    g.frames(1, 0.0);
    CHECK_EQ(g.joined(), std::string("MouseButton.LEFT\nvec2(100.0, 90.0)\n"
                                     "Key.LEFT_SHIFT\nFalse\nFalse\nvec2(90.0, 90.0)\n"
                                     "False\nvec2(100.0, 90.0)\nvec2(0.0, 2.0)\n"
                                     "MouseButton.RIGHT\nvec2(140.0, 90.0)\n"));
    CHECK_EQ(runtime.sessionCoroutineCount(), std::size_t{1});
    camera.setPosition({150, 90});
    REQUIRE(runtime.start("pointer_probe").has_value());
    g.frames(1, 0.5);
    CHECK_EQ(g.joined(), std::string("vec2(100.0, 90.0)\nvec2(160.0, 90.0)\nvec2(120.0, 50.0)\nvec2(10.0, 20.0)\n"));
}

SCHUIMM_TEST(Runtime_InputTracksFocusViewportAndRoomLifetime)
{
    Game g(R"(func mouse_pressed(button: MouseButton, position: vec2, target: entity):
	print("pressed")

func mouse_released(button: MouseButton, position: vec2, target: entity):
	print("released")

func probe():
	print(is_key_down(Key.F12))
	print(is_mouse_down(MouseButton.LEFT))
	print(get_mouse_position())
	print(get_mouse_screen_position())
	print(screen_to_room(vec2(5, 6)))
	print(is_valid(get_mouse_over()))
)");
    auto& runtime = *g.runtime;
    runtime.configureInput({200, 100}, {400, 200}, {.virtualResolution = {200, 100}}, true, false);
    g.enter("Rooms/Kitchen.room.json");
    runtime.collectInput(MouseButtonEvent{MouseButton::Left, true, {100, 90}});
    runtime.collectInput(KeyEvent{Key::F12, true});
    REQUIRE(runtime.start("probe").has_value());
    g.frames();
    CHECK_EQ(g.joined(), std::string("True\nTrue\nvec2(100.0, 90.0)\nvec2(100.0, 90.0)\nvec2(5.0, 6.0)\nTrue\npressed\n"));

    runtime.collectInput(MouseExitedEvent{});
    runtime.collectInput(MouseButtonEvent{MouseButton::Left, false, {-10, 90}});
    REQUIRE(runtime.start("probe").has_value());
    g.frames();
    CHECK_EQ(g.joined(), std::string("True\nFalse\nvec2(0.0, 0.0)\nvec2(0.0, 0.0)\nvec2(5.0, 6.0)\nFalse\n"));

    runtime.collectInput(FocusChangedEvent{false});
    runtime.collectInput(KeyEvent{Key::F12, true, true});
    runtime.collectInput(MouseButtonEvent{MouseButton::Left, true, {100, 90}});
    REQUIRE(runtime.start("probe").has_value());
    g.frames();
    CHECK_EQ(g.joined(), std::string("False\nFalse\nvec2(0.0, 0.0)\nvec2(0.0, 0.0)\nvec2(5.0, 6.0)\nFalse\n"));

    runtime.collectInput(FocusChangedEvent{true});
    runtime.collectInput(MouseMovedEvent{{100, 90}});
    runtime.collectInput(WindowResizedEvent{{200, 200}, {400, 400}});
    const auto resizedPosition = runtime.context().input().screenPosition();
    REQUIRE(resizedPosition.has_value());
    CHECK_EQ(resizedPosition->y, 40.0f);
    runtime.collectInput(MouseButtonEvent{MouseButton::Left, true, {100, 90}});
    runtime.leaveRoom(); // The queued button still runs after the old room expires.
    REQUIRE(runtime.start("probe").has_value());
    g.frames();
    CHECK_EQ(g.joined(), std::string("False\nTrue\nvec2(0.0, 0.0)\nvec2(100.0, 40.0)\nvec2(5.0, 6.0)\nFalse\npressed\n"));

    runtime.collectInput(MinimizedChangedEvent{true});
    CHECK(!runtime.context().input().screenPosition());
    CHECK(!runtime.context().input().isDown(MouseButton::Left));
}

SCHUIMM_TEST(Runtime_HoverChangesWithMovementCameraAndEntityState)
{
    Camera2D camera({200, 100});
    camera.setPosition({100, 50});
    Game g(R"(var hovers: int = 0

func mouse_over_changed(target: entity):
	hovers += 1
	print(is_valid(target))

func hide_under_pointer():
	var target: entity = get_mouse_over()
	set_visible(target, False)
	print(is_valid(get_mouse_over()))
)", &camera);
    auto& runtime = *g.runtime;
    runtime.configureInput({200, 100}, {200, 100}, {.virtualResolution = {200, 100}}, true, false);
    g.enter("Rooms/Kitchen.room.json");
    auto& room = *runtime.activeRoom();
    auto* cook = room.actor("cook");
    REQUIRE(cook != nullptr);
    REQUIRE(cook->setPosition({30, 100}).has_value());
    runtime.collectInput(MouseMovedEvent{{100, 90}});
    g.frames();
    CHECK_EQ(g.global("hovers"), 0);
    REQUIRE(room.walkTo(*cook, {200, 100}).has_value());
    g.frames(1, 0.7); // Actor walks into a stationary pointer.
    CHECK_EQ(g.joined(), std::string("True\n"));
    REQUIRE(cook->setPosition({100, 100}).has_value());
    g.frames();
    CHECK_EQ(g.global("hovers"), 1); // Same identity.

    camera.setPosition({110, 50});
    g.frames();
    CHECK_EQ(g.joined(), std::string("False\n"));
    camera.setPosition({100, 50});
    g.frames();
    CHECK_EQ(g.joined(), std::string("True\n"));
    camera.setZoom(0.5f);
    g.frames();
    CHECK_EQ(g.joined(), std::string("False\n"));
    camera.setZoom(1.0f);
    g.frames();
    CHECK_EQ(g.joined(), std::string("True\n"));

    REQUIRE(runtime.start("hide_under_pointer").has_value());
    g.frames();
    CHECK_EQ(g.joined(), std::string("False\n")); // Query observes the script mutation immediately.
    g.frames();
    CHECK_EQ(g.joined(), std::string("False\n")); // Notification in the next update.
    cook->setVisible(true);
    g.frames();
    CHECK_EQ(g.joined(), std::string("True\n"));
    cook->setInteractive(false);
    g.frames();
    CHECK_EQ(g.joined(), std::string("False\n"));
    cook->setInteractive(true);
    g.frames();
    CHECK_EQ(g.joined(), std::string("True\n"));

    const auto previous = runtime.context().mouseOver().asReference();
    g.enter("Rooms/Kitchen.room.json");
    CHECK(!runtime.context().resolve(script::Value::fromActor(previous)).has_value());
    g.frames();
    CHECK_EQ(g.joined(), std::string("True\n")); // New instance under the same position.
    runtime.collectInput(FocusChangedEvent{false});
    g.frames();
    CHECK_EQ(g.joined(), std::string("False\n"));
    runtime.collectInput(FocusChangedEvent{true});
    g.frames();
    CHECK_EQ(g.joined(), std::string("True\n")); // Focus restored under a stationary pointer.
    runtime.collectInput(MouseExitedEvent{});
    g.frames(2);
    CHECK_EQ(g.joined(), std::string("False\n"));
    runtime.collectInput(MouseMovedEvent{{100, 90}});
    g.frames();
    CHECK_EQ(g.joined(), std::string("True\n"));
    runtime.leaveRoom();
    CHECK(runtime.context().mouseOver().asReference().isNull());
    g.frames(2);
    CHECK_EQ(g.joined(), std::string("False\n"));
}

SCHUIMM_TEST(Runtime_HoverUsesCurrentMirroringScaleAndAnimationAlpha)
{
    Game g(R"(func mouse_over_changed(target: entity):
	print(is_valid(target))
)");
    auto png = test::testAssetLocator().readBytes(asset("Images/rgba_4x2.png"));
    REQUIRE(png.has_value());
    g.write("Art/sheet.png", *png);
    g.write("Art/cook.anim.json", R"({ "version": 1, "clips": {
        "idle": {"fps": 60, "loop": true, "frames": [
            {"image": "Art/sheet.png", "source": [2, 0, 2, 1], "pivot": [1, 1], "hold": 2},
            {"image": "Art/sheet.png", "source": [2, 0, 1, 1], "pivot": [0, 1], "hold": 2}]}
    }})");
    g.write("Actors/Cook.actor.json", R"({ "version": 1, "id": "cook", "script": "Actors/Cook.sch",
        "animation_resources": {"main": "Art/cook.anim.json"},
        "animations": {"idle": {"west": {"resource": "main", "clip": "idle"},
                                "east": {"resource": "main", "clip": "idle", "flip_x": true}}},
        "default_animation": "idle", "default_facing": "west"
    })");
    g.enter("Rooms/Kitchen.room.json");
    auto& runtime = *g.runtime;
    runtime.configureInput({200, 150}, {200, 150}, {.virtualResolution = {200, 150}}, true, false);
    runtime.collectInput(MouseMovedEvent{{98.5f, 99.5f}});
    auto* cook = runtime.activeRoom()->actor("cook");
    REQUIRE(cook != nullptr);
    REQUIRE(cook->setScale({2.0f, 2.0f}).has_value());
    g.frames(1, 0.0);
    CHECK(g.joined().empty()); // Left texel is transparent.
    REQUIRE(cook->setFacing(room::Facing::East).has_value());
    g.frames(1, 0.0);
    CHECK_EQ(g.joined(), std::string("True\n"));
    REQUIRE(cook->setScale({1.0f, 1.0f}).has_value());
    g.frames(1, 0.0);
    CHECK_EQ(g.joined(), std::string("False\n")); // Cursor is outside the smaller frame.
    REQUIRE(cook->setScale({2.0f, 2.0f}).has_value());
    g.frames(1, 0.0);
    CHECK_EQ(g.joined(), std::string("True\n"));
    g.frames(1, 2.0 / 60.0);
    CHECK_EQ(g.joined(), std::string("False\n")); // Second frame is transparent.
}

SCHUIMM_TEST(Runtime_FrequentInputHandlersRejectSuspensionWithoutStartingWalks)
{
    Game g(R"(func helper():
	walk_to(get_actor("cook"), vec2(300, 250))

func mouse_moved(position: vec2):
	helper()
	print("unreachable")

func mouse_over_changed(target: entity):
	yield()
	print("unreachable")
)");
    auto& runtime = *g.runtime;
    runtime.configureInput({200, 150}, {200, 150}, {.virtualResolution = {200, 150}}, true, false);
    g.enter("Rooms/Kitchen.room.json");
    runtime.collectInput(MouseMovedEvent{{100, 90}});
    g.frames();
    REQUIRE(g.errors.size() == 2);
    CHECK(g.errors[0].message.find("walk_to(): this handler cannot suspend") != std::string::npos);
    CHECK(g.errors[1].message.find("yield(): this handler cannot suspend") != std::string::npos);
    CHECK(g.output.empty());
    CHECK_EQ(runtime.context().pendingWalks(), std::size_t{0});
    CHECK_EQ(runtime.sessionCoroutineCount(), std::size_t{0});
    CHECK(!runtime.activeRoom()->actor("cook")->isWalking());
}

SCHUIMM_TEST(Runtime_GameBuildValidatesConventionalInputSignatures)
{
    Game g;
    g.write("Scripts/Interface.sch", concat(interfaceScript, R"(
func mouse_pressed(button: Key, position: vec2, target: entity):
	pass

func mouse_released(button: MouseButton, position: vec2):
	pass

func mouse_over_changed(target: actor):
	pass

func key_released(key: Key) -> int:
	return 2
)"));
    const auto built = compileGame(*g.locator, asset("Game.game.json"));
    REQUIRE(built.has_value());
    CHECK(!(*built)->result.success);
    const auto diagnostics = script::formatDiagnostics((*built)->result);
    CHECK(diagnostics.find("mouse_pressed(MouseButton, vec2, entity) -> None") != std::string::npos);
    CHECK(diagnostics.find("mouse_released(MouseButton, vec2, entity) -> None") != std::string::npos);
    CHECK(diagnostics.find("mouse_over_changed(entity) -> None") != std::string::npos);
    CHECK(diagnostics.find("key_released(Key) -> None") != std::string::npos);
}

SCHUIMM_TEST(Runtime_RepeatedInputReclaimsCoroutinesAndMissingHandlersAreHarmless)
{
    Game g(R"(var presses: int = 0

func key_pressed(key: Key):
	presses += 1
)");
    auto& runtime = *g.runtime;
    runtime.configureInput({200, 150}, {200, 150}, {.virtualResolution = {200, 150}}, true, false);
    g.enter("Rooms/Kitchen.room.json");
    for (int i = 0; i < 500; ++i) {
        runtime.collectInput(KeyEvent{Key::A, true});
        runtime.collectInput(KeyEvent{Key::A, false}); // No key_released handler.
        runtime.collectInput(MouseMovedEvent{{100, 90}}); // No mouse_moved or hover handler.
        g.frames(1, 0.0);
    }
    CHECK_EQ(g.global("presses"), 500);
    CHECK(g.errors.empty());
    CHECK_EQ(runtime.sessionCoroutineCount(), std::size_t{0});
    CHECK_EQ(g.host.scheduler().slotCapacity(), std::size_t{1});
}

SCHUIMM_TEST(Runtime_NonsuspendingInputAbandonsOwnedAwaitFromACustomNative)
{
    int abandoned = 0;
    Game g;
    REQUIRE(g.host.natives().add({"owned_operation", {}, script::ScriptType::None,
                                 [&](script::NativeContext&, std::span<const script::Value>) {
                                     auto token = script::CompletionToken::create();
                                     token->setAbandonHandler([&] { ++abandoned; });
                                     return script::NativeResult::await(std::move(token), true);
                                 }}).has_value());
    g.write("Scripts/Interface.sch", R"(enum GameState:
	STARTED

enum Verb:
	LOOK

var selected_verb: Verb = Verb.LOOK

extern func owned_operation()

func mouse_moved(position: vec2):
	owned_operation()
)");
    g.build();
    g.newSession();
    g.enter("Rooms/Kitchen.room.json");
    g.runtime->configureInput({200, 150}, {200, 150}, {.virtualResolution = {200, 150}}, true, false);
    const auto tokens = script::CompletionToken::liveCount();
    g.runtime->collectInput(MouseMovedEvent{{100, 90}});
    g.frames();
    REQUIRE(g.errors.size() == 1);
    CHECK(g.errors[0].message.find("owned_operation(): this handler cannot suspend") != std::string::npos);
    CHECK_EQ(abandoned, 1);
    CHECK_EQ(script::CompletionToken::liveCount(), tokens);
    CHECK_EQ(g.runtime->sessionCoroutineCount(), std::size_t{0});
}

SCHUIMM_TEST(Runtime_RejectsInvalidInputSignaturesInPrecompiledGames)
{
    Game g;
    const auto compiled = script::test::compileSource("func mouse_moved(position: int):\n\tpass\n");
    REQUIRE(compiled.result.success);
    const auto bytes = script::writeBytecode(compiled.result.module);
    REQUIRE(bytes.has_value());
    g.write("Scripts/Game.schb", *bytes);
    g.runtime.reset();
    const auto created = AdventureRuntime::create(g.host, *g.natives, *g.locator, asset("Game.game.json"));
    REQUIRE(!created.has_value());
    CHECK(created.error().message.find("mouse_moved(vec2) -> None") != std::string::npos);
}

SCHUIMM_TEST(Runtime_DynamicEventsResolveBehaviourAndWaitForTheirPrivateState)
{
    Game g(R"(func probe():
	var target: entity = get_object("oven")
	var cook: actor = get_actor("cook")
	print(has_event(target, "simmer"))
	print(has_event(target, "typed"))
	print(has_event(cook, "talk_to"))
	print(has_event(cook, "absent"))
	print(trigger_event(target, "absent"))
	set_visible(target, False)
	set_interactive(target, False)
	print("before")
	print(trigger_event(target, "simmer"))
	trigger_event(cook, "talk_to")
	print("after")
)");
    g.enter("Rooms/Kitchen.room.json");
    const auto before = script::CompletionToken::liveCount();
    const auto started = g.host.statistics().started;
    const auto caller = g.runtime->start("probe");
    REQUIRE(caller.has_value());
    g.frames(1, 0.0);
    CHECK_EQ(g.joined(), std::string("True\nTrue\nTrue\nFalse\nFalse\nbefore\n"));
    CHECK_EQ(g.host.statistics().started, started + 2); // The caller and simmer; the miss starts nothing.
    CHECK_EQ(script::CompletionToken::liveCount(), before + 1);
    CHECK(g.host.state(*caller) == script::CoroutineState::Waiting);
    g.frames(1, 0.0);
    CHECK_EQ(g.joined(), std::string("vec2(200.0, 50.0)\n"));
    g.frames(1, 0.2);
    CHECK_EQ(g.joined(), std::string("1\n"));
    g.frames(3, 0.0);
    CHECK_EQ(g.joined(), std::string("True\nGood morning!\nconversations 1\nafter\n"));
    const auto oven = g.runtime->activeRoom()->objectScript("oven");
    REQUIRE(oven != nullptr);
    CHECK_EQ(oven->find("inspection_count")->asInt(), 1);
    const auto cook = g.runtime->activeRoom()->actorScript("cook");
    REQUIRE(cook != nullptr);
    CHECK_EQ(cook->find("conversation_count")->asInt(), 1);
    CHECK_EQ(script::CompletionToken::liveCount(), before);
    CHECK_EQ(g.runtime->sessionCoroutineCount(), std::size_t{0});
}

SCHUIMM_TEST(Runtime_DynamicEventsRejectInvalidReferencesAndExplicitArguments)
{
    Game g(R"(var remembered_target: entity

func remember_target():
	remembered_target = get_object("oven")

func bad_signature():
	print(trigger_event(get_object("oven"), "typed"))

func null_target():
	print(has_event(get_actor("absent"), "talk_to"))

func stale_target():
	trigger_event(remembered_target, "use")
)");
    g.enter("Rooms/Kitchen.room.json");
    REQUIRE(g.runtime->start("bad_signature").has_value());
    REQUIRE(g.runtime->start("null_target").has_value());
    REQUIRE(g.runtime->start("remember_target").has_value());
    g.frames();
    REQUIRE(g.errors.size() == 2);
    CHECK(g.errors[0].message.find("requires 1 explicit arguments") != std::string::npos);
    CHECK(g.errors[1].message.find("reference is null") != std::string::npos);
    g.errors.clear();

    g.handled(g.runtime->dispatchObject("oven", "typed", {script::Value::fromInt(7)}));
    g.frames();
    CHECK_EQ(g.joined(), std::string("7\n"));
    g.enter("Rooms/Kitchen.room.json");
    REQUIRE(g.runtime->start("stale_target").has_value());
    g.frames();
    REQUIRE(g.errors.size() == 1);
    CHECK(g.errors[0].message.find("has expired") != std::string::npos);
}

SCHUIMM_TEST(Runtime_DynamicEventErrorsReachTheCallerWithBothScriptLocations)
{
    Game g(R"(func helper():
	if not trigger_event(get_object("oven"), "broken"):
		print("fallback")

func probe():
	helper()
	print("after")
)");
    g.enter("Rooms/Kitchen.room.json");
    const auto before = script::CompletionToken::liveCount();
    REQUIRE(g.runtime->start("probe").has_value());
    g.frames(3, 0.0);
    REQUIRE(g.errors.size() == 2); // Handler failure, then the waiting caller's failure.
    CHECK(g.errors[1].message.find("set_visible(): the object reference is null") != std::string::npos);
    CHECK_EQ(g.errors[1].script, std::string("Rooms/Kitchen.sch"));
    REQUIRE(g.errors[1].stack.size() == 3);
    CHECK_EQ(g.errors[1].stack[0].function, std::string("oven.broken"));
    CHECK_EQ(g.errors[1].stack[1].function, std::string("helper"));
    CHECK_EQ(g.errors[1].stack[2].function, std::string("probe"));
    CHECK(g.output.empty());
    CHECK_EQ(script::CompletionToken::liveCount(), before);
}

SCHUIMM_TEST(Runtime_SpawnedEventCallsAreIndependentAndTargetOwned)
{
    Game g(R"(func probe():
	spawn trigger_event(get_object("oven"), "simmer")
	print("caller finished")
)");
    g.enter("Rooms/Kitchen.room.json");
    REQUIRE(g.runtime->start("probe").has_value());
    g.frames(1, 0.0);
    CHECK_EQ(g.joined(), std::string("caller finished\n"));
    g.frames(2, 0.0);
    CHECK_EQ(g.joined(), std::string("vec2(200.0, 50.0)\n"));
    g.frames(2, 0.25);
    CHECK(g.errors.empty());
    CHECK_EQ(g.joined(), std::string("1\n"));
    CHECK_EQ(g.runtime->activeRoom()->activeCoroutineCount(), std::size_t{0});
    CHECK_EQ(g.runtime->sessionCoroutineCount(), std::size_t{0});
}

SCHUIMM_TEST(Runtime_CancellingTheCallerCancelsOnlyItsLinkedHandler)
{
    Game g(R"(func probe():
	trigger_event(get_actor("cook"), "background")
	print("caller returned")
)");
    g.enter("Rooms/Kitchen.room.json");
    const auto before = script::CompletionToken::liveCount();
    const auto owner = g.runtime->activeRoom()->actorOwner("cook");
    const auto caller = g.runtime->start("probe");
    REQUIRE(caller.has_value());
    g.frames(3, 0.0); // The handler and its independently spawned work are both waiting.
    CHECK_EQ(g.host.activeCount(owner), std::size_t{2});
    CHECK(g.host.cancel(*caller));
    CHECK(g.host.state(*caller) == script::CoroutineState::Cancelled);
    CHECK_EQ(g.host.activeCount(owner), std::size_t{1});
    CHECK_EQ(script::CompletionToken::liveCount(), before);
    g.frames(3, 0.5);
    CHECK_EQ(g.joined(), std::string("delayed reward\n"));
    CHECK_EQ(g.host.activeCount(owner), std::size_t{0});
}

SCHUIMM_TEST(Runtime_TargetAndRoomCancellationEndWaitingSessionCalls)
{
    Game g(R"(func actor_event():
	trigger_event(get_actor("cook"), "leave")
	print("caller returned")

func object_event():
	trigger_event(get_object("oven"), "simmer")
	print("caller returned")
)");
    g.enter("Rooms/Kitchen.room.json");
    const auto tokens = script::CompletionToken::liveCount();
    const auto actorOwner = g.runtime->activeRoom()->actorOwner("cook");
    const auto actorCaller = g.runtime->start("actor_event");
    REQUIRE(actorCaller.has_value());
    g.frames(2, 0.0);
    REQUIRE(g.runtime->activeRoom()->actor("cook")->isWalking());
    CHECK_EQ(g.host.cancelOwner(actorOwner), std::size_t{1});
    CHECK(g.host.state(*actorCaller) == script::CoroutineState::Cancelled);
    CHECK(!g.runtime->activeRoom()->actor("cook")->isWalking());
    g.frames();
    CHECK(g.joined().empty());
    CHECK_EQ(script::CompletionToken::liveCount(), tokens);

    const auto objectCaller = g.runtime->start("object_event");
    REQUIRE(objectCaller.has_value());
    g.frames(2, 0.0);
    CHECK_EQ(g.joined(), std::string("vec2(200.0, 50.0)\n"));
    g.enter("Rooms/Garden.room.json");
    CHECK(g.host.state(*objectCaller) == script::CoroutineState::Cancelled);
    g.frames(2, 0.5);
    CHECK(g.joined().empty());
    CHECK_EQ(script::CompletionToken::liveCount(), tokens);
}

SCHUIMM_TEST(Runtime_RepeatedAndNestedEventCallsReleaseTheirCompletionRecords)
{
    Game g(R"(func probe():
	var target: entity = get_object("oven")
	trigger_event(target, "absent")
	trigger_event(target, "instant")

func nesting():
	trigger_event(get_object("oven"), "nested")
)");
    g.enter("Rooms/Kitchen.room.json");
    const auto tokens = script::CompletionToken::liveCount();
    for (int i = 0; i < 100; ++i) {
        REQUIRE(g.runtime->start("probe").has_value());
        g.frames(3, 0.0);
        CHECK_EQ(script::CompletionToken::liveCount(), tokens);
    }
    CHECK_EQ(g.host.scheduler().slotCapacity(), std::size_t{2});
    const auto caller = g.runtime->start("nesting");
    REQUIRE(caller.has_value());
    g.frames(257, 0.0);
    CHECK_EQ(g.runtime->activeRoom()->activeCoroutineCount(), std::size_t{256});
    g.runtime->leaveRoom();
    CHECK(g.host.state(*caller) == script::CoroutineState::Cancelled);
    CHECK_EQ(g.host.activeCount(), std::size_t{0});
    CHECK_EQ(script::CompletionToken::liveCount(), tokens);
    g.frames(1, 0.0);
    CHECK_EQ(g.host.scheduler().size(), std::size_t{0});
    CHECK(g.joined().empty());
}

SCHUIMM_TEST(Runtime_CancellingAnEventBeforeTheHandlerRunsPreventsSideEffects)
{
    Game g(R"(func probe():
	trigger_event(get_object("oven"), "use")
	print("unreachable")
)");
    g.enter("Rooms/Kitchen.room.json");
    const auto before = script::CompletionToken::liveCount();
    const auto caller = g.runtime->start("probe");
    REQUIRE(caller.has_value());
    g.frames(1, 0.0);
    CHECK_EQ(g.runtime->activeRoom()->activeCoroutineCount(), std::size_t{1});
    CHECK(g.host.cancel(*caller));
    g.frames(2, 0.0);
    CHECK_EQ(g.global("score"), 0);
    CHECK_EQ(g.runtime->activeRoom()->activeCoroutineCount(), std::size_t{0});
    CHECK_EQ(script::CompletionToken::liveCount(), before);
    CHECK(g.joined().empty());
}

namespace {

void enterApproachRoom(Game& g)
{
    g.write("Actors/Target.actor.json", R"({
        "version": 1, "id": "target", "script": "Actors/Cook.sch",
        "animation_resources": { "main": "Art/cook.anim.json" },
        "animations": { "idle": { "any": { "resource": "main", "clip": "idle" } },
                        "walk": { "any": { "resource": "main", "clip": "walk" } } },
        "default_animation": "idle", "default_facing": "south",
        "movement": { "speed": 40, "walk_animation": "walk", "idle_animation": "idle", "perspective_speed": false },
        "interaction": {
            "south": { "offset": [0, 20], "direction": "north" },
            "east": { "offset": [12, 0], "direction": "west" },
            "north_east": { "direction": "south" }
        }
    })");
    g.write("Rooms/Kitchen.room.json", R"({
        "version": 1, "id": "kitchen", "size": { "width": 400, "height": 300 },
        "script": "Rooms/Kitchen.sch",
        "scale_map": { "type": "linear", "points": [{"y": 0, "scale": 1}, {"y": 300, "scale": 2}] },
        "navigation": {"walkable_areas": [{"id": "floor", "points": [[0, 0], [400, 0], [400, 300], [0, 300]]}]},
        "objects": [
            {"id": "mug", "position": [50, 50], "interaction": {"direction": "north_west"}},
            {"id": "oven", "position": [360, 100], "interaction": {"offset": [90, -20], "direction": "west"}},
            {"id": "waypoint", "position": [300, 100], "interaction": {"offset": [0, 0]}},
            {"id": "empty", "position": [310, 140], "interaction": {}}
        ],
        "actors": [
            {"id": "cook", "actor": "Actors/Cook.actor.json", "position": [100, 100]},
            {"id": "cook_2", "actor": "Actors/Target.actor.json", "position": [230, 120], "scale": 1.5}
        ]
    })");
    g.enter("Rooms/Kitchen.room.json");
}

constexpr std::string_view approachScript = R"(func approach_oven():
	walk_to_entity(get_actor("cook"), get_object("oven"))
	print("arrived")

func approach_actor():
	walk_to_entity(get_actor("cook"), get_actor("cook_2"))
	print("arrived")

func approach_waypoint():
	walk_to_entity(get_actor("cook"), get_object("waypoint"))
	print("arrived")
)";

} // namespace

SCHUIMM_TEST(Runtime_ApproachUsesOptionalOffsetAndFacingIndependently)
{
    Game g(concat(approachScript, R"(
func approach_empty():
	walk_to_entity(get_actor("cook"), get_object("empty"))

func face_mug():
	walk_to_entity(get_actor("cook"), get_object("mug"))
)"));
    enterApproachRoom(g);
    auto* actor = g.runtime->activeRoom()->actor("cook");
    REQUIRE(actor != nullptr);
    REQUIRE(g.runtime->start("approach_empty").has_value());
    g.frames(1, 0.0);
    CHECK(actor->facing() == room::Facing::South);
    CHECK_EQ(actor->movement().request, room::MovementRequestId{0});
    REQUIRE(g.runtime->start("face_mug").has_value());
    g.frames(1, 0.0);
    CHECK(actor->facing() == room::Facing::NorthWest);
    CHECK_EQ(actor->movement().request, room::MovementRequestId{0});
    CHECK(actor->position() == (Vec2{100, 100}));

    REQUIRE(g.runtime->start("approach_waypoint").has_value());
    g.frames(2, 3.0);
    CHECK(actor->position() == (Vec2{300, 100}));
    CHECK(actor->facing() == room::Facing::East); // No final direction was authored.
    CHECK_EQ(g.joined(), std::string("arrived\n"));

    REQUIRE(g.runtime->start("approach_oven").has_value());
    g.frames(1, 0.0);
    CHECK(actor->movement().requested == (Vec2{450, 80}));
    CHECK(actor->movement().resolved == (Vec2{400, 80}));
    g.frames(1, 2.0);
    CHECK(actor->position() == (Vec2{400, 80}));
    CHECK(actor->facing() == room::Facing::West);
    CHECK_EQ(g.joined(), std::string("arrived\n"));
    CHECK_EQ(g.global("score"), 0); // Approaching did not run the oven's event.
}

SCHUIMM_TEST(Runtime_ApproachReplansWhenAnArtworkFreeObjectMoves)
{
    Game g(approachScript);
    enterApproachRoom(g);
    auto& room = *g.runtime->activeRoom();
    auto* actor = room.actor("cook");
    auto* oven = room.object("oven");
    REQUIRE(actor && oven);
    const auto caller = g.runtime->start("approach_oven");
    REQUIRE(caller.has_value());
    g.frames(1, 0.0);
    const auto request = actor->movement().request;
    g.frames(1, 0.2);
    const double travelled = actor->movement().travelled;
    REQUIRE(oven->setPosition({380, 100}).has_value());
    g.frames(1, 0.0);
    CHECK(actor->movement().requested == (Vec2{470, 80}));
    CHECK(actor->movement().resolved == (Vec2{400, 80}));
    CHECK_EQ(actor->movement().travelled, travelled); // The reachable projection stayed the same.

    oven->setVisible(false);
    oven->setInteractive(false);
    actor->pauseAnimation();
    REQUIRE(oven->setPosition({160, 160}).has_value());
    g.frames(1, 0.2);
    CHECK_EQ(actor->movement().request, request);
    CHECK(actor->movement().requested == (Vec2{250, 140}));
    CHECK(actor->playbackStatus() == animation::PlaybackStatus::Paused);
    CHECK(g.host.state(*caller) == script::CoroutineState::Waiting);

    REQUIRE(oven->setPosition({350, 120}).has_value());
    g.frames(1, 0.0);
    CHECK_EQ(actor->movement().request, request);
    CHECK(actor->movement().requested == (Vec2{440, 100}));
    CHECK(actor->movement().resolved == (Vec2{400, 100}));
    g.frames(1, 4.0);
    CHECK(actor->position() == (Vec2{400, 100}));
    CHECK(actor->facing() == room::Facing::West);
    CHECK_EQ(g.joined(), std::string("arrived\n"));
}

SCHUIMM_TEST(Runtime_ApproachChecksWhereAMovingActorIsAfterTheRoomUpdate)
{
    Game g(approachScript);
    enterApproachRoom(g);
    auto& room = *g.runtime->activeRoom();
    auto* actor = room.actor("cook");
    auto* target = room.actor("cook_2");
    REQUIRE(actor && target);
    REQUIRE(room.walkTo(*target, {380, 120}).has_value());
    const auto caller = g.runtime->start("approach_actor");
    REQUIRE(caller.has_value());
    const auto tokens = script::CompletionToken::liveCount();
    g.frames(1, 0.0);
    const Vec2 firstDestination = actor->movement().requested;
    const auto firstRoute = actor->movement().request;
    CHECK(firstDestination == target->position() + room::scaledBy(Vec2{12, 0}, target->effectiveScale()));
    g.frames(1, 1.8); // The approaching actor reaches the old point before the target finishes moving.
    CHECK(actor->position() == firstDestination);
    CHECK(actor->movement().requested == target->position() + room::scaledBy(Vec2{12, 0}, target->effectiveScale()));
    CHECK(actor->movement().request != firstRoute);
    CHECK(g.host.state(*caller) == script::CoroutineState::Waiting);
    CHECK_EQ(script::CompletionToken::liveCount(), tokens + 1);
    CHECK(g.output.empty());

    target->stopWalking();
    const Vec2 finalDestination = target->position() + room::scaledBy(Vec2{12, 0}, target->effectiveScale());
    g.frames(1, 1.0);
    CHECK(actor->position() == finalDestination);
    CHECK(actor->facing() == room::Facing::West);
    CHECK_EQ(g.joined(), std::string("arrived\n"));
    CHECK_EQ(script::CompletionToken::liveCount(), tokens);
}

SCHUIMM_TEST(Runtime_ApproachUsesLiveTargetFacingAndPerspectiveScale)
{
    Game g(approachScript);
    enterApproachRoom(g);
    auto& room = *g.runtime->activeRoom();
    auto* actor = room.actor("cook");
    auto* target = room.actor("cook_2");
    REQUIRE(actor && target);
    REQUIRE(g.runtime->start("approach_actor").has_value());
    g.frames(1, 0.0);
    const auto request = actor->movement().request;
    CHECK_NEAR(actor->movement().requested.y, 162.0, 0.001);

    REQUIRE(target->setScale({2.0f, 2.0f}).has_value());
    REQUIRE(target->setPosition({230, 180}).has_value());
    g.frames(1, 0.0);
    CHECK_EQ(actor->movement().request, request);
    CHECK_NEAR(actor->movement().requested.y, 244.0, 0.001);
    REQUIRE(target->setFacing(room::Facing::East).has_value());
    g.frames(1, 0.0);
    CHECK_EQ(actor->movement().request, request);
    CHECK_NEAR(actor->movement().requested.x, 268.4, 0.001);

    const auto position = actor->position();
    const auto facing = actor->facing();
    REQUIRE(target->setFacing(room::Facing::NorthWest).has_value());
    g.frames(1, 1.0);
    CHECK(actor->position() == position);
    CHECK(actor->facing() == facing); // The target has no north-west definition.
    CHECK(!actor->isWalking());
    CHECK_EQ(g.joined(), std::string("arrived\n"));

    REQUIRE(target->setFacing(room::Facing::NorthEast).has_value());
    REQUIRE(g.runtime->start("approach_actor").has_value());
    g.frames(1, 0.0);
    CHECK(actor->position() == position);
    CHECK(actor->facing() == room::Facing::South);
    CHECK_EQ(g.joined(), std::string("arrived\n"));
}

SCHUIMM_TEST(Runtime_ApproachCancellationDoesNotStopAReplacementWalk)
{
    Game g(concat(approachScript, R"(
func replace():
	walk_to(get_actor("cook"), vec2(30, 100))
	print("replacement arrived")

func stop():
	stop_walking(get_actor("cook"))
)"));
    enterApproachRoom(g);
    auto* actor = g.runtime->activeRoom()->actor("cook");
    REQUIRE(actor != nullptr);
    const auto tokens = script::CompletionToken::liveCount();
    const auto abandoned = g.runtime->start("approach_oven");
    REQUIRE(abandoned.has_value());
    g.frames(1, 0.0);
    CHECK(g.host.cancel(*abandoned));
    CHECK(!actor->isWalking());
    g.frames(1, 0.0);
    CHECK_EQ(script::CompletionToken::liveCount(), tokens);

    const auto stopped = g.runtime->start("approach_oven");
    REQUIRE(stopped.has_value());
    g.frames(1, 0.0);
    REQUIRE(g.runtime->start("stop").has_value());
    g.frames(2, 0.0);
    CHECK(!actor->isWalking());
    CHECK(!g.host.state(*stopped));
    CHECK(g.joined().empty());

    const auto replaced = g.runtime->start("approach_oven");
    REQUIRE(replaced.has_value());
    g.frames(1, 0.0);
    const auto oldRoute = actor->movement().request;
    REQUIRE(g.runtime->start("replace").has_value());
    g.frames(1, 0.0);
    CHECK(actor->movement().request != oldRoute);
    g.frames(1, 0.2);
    CHECK(actor->isWalking());
    CHECK(!g.host.state(*replaced));
    g.frames(1, 1.0);
    CHECK_EQ(g.joined(), std::string("replacement arrived\n"));

    const auto destroyed = g.runtime->start("approach_actor");
    REQUIRE(destroyed.has_value());
    g.frames(1, 0.0);
    g.runtime->leaveRoom();
    CHECK(g.host.state(*destroyed) == script::CoroutineState::Cancelled);
    CHECK_EQ(script::CompletionToken::liveCount(), tokens);
}

SCHUIMM_TEST(Runtime_ApproachRejectsSelfAndInvalidMovement)
{
    Game g(concat(approachScript, R"(
func self_target():
	walk_to_entity(get_actor("cook"), get_actor("cook"))
)"));
    enterApproachRoom(g);
    REQUIRE(g.runtime->start("self_target").has_value());
    g.frames(1, 0.0);
    REQUIRE(g.errors.size() == 1);
    CHECK(g.errors[0].message.find("cannot approach itself") != std::string::npos);
    g.errors.clear();

    auto* actor = g.runtime->activeRoom()->actor("cook");
    REQUIRE(actor != nullptr);
    REQUIRE(actor->setPosition({-50, 100}).has_value());
    REQUIRE(g.runtime->start("approach_oven").has_value());
    g.frames(1, 0.0);
    REQUIRE(g.errors.size() == 1);
    CHECK(g.errors[0].message.find("outside the walkable area") != std::string::npos);
    CHECK(g.output.empty());
}

SCHUIMM_TEST(Runtime_AFailedReplanStopsTheApproachAndReportsTheAwaitSite)
{
    Game g(approachScript);
    g.write("Actors/Cook.actor.json", R"({
        "version": 1, "id": "cook", "script": "Actors/Cook.sch",
        "animation_resources": { "main": "Art/cook.anim.json" },
        "animations": { "idle": { "any": { "resource": "main", "clip": "idle" } },
                        "walk": { "east": { "resource": "main", "clip": "walk" } } },
        "default_animation": "idle", "default_facing": "south",
        "movement": { "speed": 100, "walk_animation": "walk", "idle_animation": "idle", "perspective_speed": false }
    })");
    enterApproachRoom(g);
    auto* actor = g.runtime->activeRoom()->actor("cook");
    auto* target = g.runtime->activeRoom()->object("waypoint");
    REQUIRE(actor && target);
    REQUIRE(g.runtime->start("approach_waypoint").has_value());
    g.frames(1, 0.0);
    CHECK(actor->isWalking());
    REQUIRE(target->setPosition({50, 100}).has_value());
    g.frames(1, 0.2);
    CHECK(!actor->isWalking());
    CHECK(actor->position() == (Vec2{100, 100}));
    REQUIRE(g.errors.size() == 1);
    CHECK(g.errors[0].message.find("walk_to_entity()") != std::string::npos);
    CHECK(g.errors[0].message.find("west") != std::string::npos);
    CHECK_EQ(g.errors[0].function, std::string("approach_waypoint"));
    CHECK(g.output.empty());
}

SCHUIMM_TEST(Runtime_CancellingAReplannedApproachStopsItsCurrentRoute)
{
    Game g(approachScript);
    enterApproachRoom(g);
    auto& room = *g.runtime->activeRoom();
    auto* actor = room.actor("cook");
    auto* target = room.actor("cook_2");
    REQUIRE(actor && target);
    REQUIRE(room.walkTo(*target, {380, 120}).has_value());
    const auto caller = g.runtime->start("approach_actor");
    REQUIRE(caller.has_value());
    g.frames(1, 0.0);
    const auto firstRoute = actor->movement().request;
    g.frames(1, 1.8);
    CHECK(actor->movement().request != firstRoute);
    CHECK(actor->isWalking());
    REQUIRE(g.host.cancel(*caller));
    CHECK(!actor->isWalking());
    CHECK(target->isWalking());
    g.frames(2, 1.0);
    CHECK(g.joined().empty());
}

SCHUIMM_TEST(Runtime_ApproachAccumulatesSmallTargetChangesAndChecksArrivalPrecisely)
{
    Game g(approachScript);
    enterApproachRoom(g);
    auto& room = *g.runtime->activeRoom();
    auto* actor = room.actor("cook");
    auto* target = room.object("waypoint");
    REQUIRE(actor && target);
    const auto caller = g.runtime->start("approach_waypoint");
    REQUIRE(caller.has_value());
    g.frames(1, 0.0);
    const auto request = actor->movement().request;

    REQUIRE(target->setPosition({302, 100}).has_value());
    g.frames(1, 0.1);
    CHECK(actor->movement().requested == (Vec2{300, 100}));
    REQUIRE(target->setPosition({305, 100}).has_value());
    g.frames(1, 0.1);
    CHECK(actor->movement().requested == (Vec2{305, 100}));
    CHECK_EQ(actor->movement().request, request);

    REQUIRE(target->setPosition({307, 100}).has_value());
    g.frames(1, 3.0);
    CHECK(actor->position() == (Vec2{305, 100}));
    CHECK(actor->movement().requested == (Vec2{307, 100}));
    CHECK(g.host.state(*caller) == script::CoroutineState::Waiting);
    CHECK(g.output.empty());

    g.frames(1, 0.1);
    CHECK(actor->position() == (Vec2{307, 100}));
    CHECK_EQ(g.joined(), std::string("arrived\n"));
}

SCHUIMM_TEST(Runtime_InteractWaitsForTheApproachBeforeHandlingOrFallingBack)
{
    Game g(R"(func inspect_oven():
	print(interact(get_actor("cook"), get_object("oven"), "look_at"))

func missing_oven():
	if not interact(get_actor("cook"), get_object("oven"), "missing"):
		print("fallback")

func missing_empty():
	print(interact(get_actor("cook"), get_object("empty"), "missing"))

func check_first():
	var target: object = get_object("oven")
	if has_event(target, "missing"):
		interact(get_actor("cook"), target, "missing")
	else:
		print("skipped")
)");
    enterApproachRoom(g);
    auto* actor = g.runtime->activeRoom()->actor("cook");
    REQUIRE(actor != nullptr);
    REQUIRE(g.runtime->start("check_first").has_value());
    g.frames(1, 0.0);
    CHECK_EQ(g.joined(), std::string("skipped\n"));
    CHECK_EQ(actor->movement().request, room::MovementRequestId{0});

    REQUIRE(g.runtime->start("missing_empty").has_value());
    g.frames(2, 0.0);
    CHECK_EQ(g.joined(), std::string("False\n"));
    CHECK_EQ(actor->movement().request, room::MovementRequestId{0});

    REQUIRE(g.runtime->start("missing_oven").has_value());
    g.frames(1, 0.0);
    CHECK(actor->isWalking());
    g.frames(1, 0.4);
    CHECK(g.output.empty());
    g.frames(2, 4.0);
    CHECK(actor->position() == (Vec2{400, 80}));
    CHECK(actor->facing() == room::Facing::West);
    CHECK_EQ(g.joined(), std::string("fallback\n"));

    REQUIRE(actor->setPosition({100, 100}).has_value());
    REQUIRE(g.runtime->start("inspect_oven").has_value());
    g.frames(1, 0.0);
    CHECK(actor->isWalking());
    g.frames(1, 4.0);
    CHECK(g.output.empty());
    g.frames(2, 0.0);
    CHECK_EQ(g.joined(), std::string("oven inspected 1\nTrue\n"));
    CHECK(actor->position() == (Vec2{400, 80}));
}

SCHUIMM_TEST(Runtime_ClicksReplacePendingInteractionsBeforeAndAtArrival)
{
    for (const double elapsed : {0.1, 4.0}) {
        Game g(R"(func mouse_pressed(button: MouseButton, position: vec2, target: entity):
	var character: actor = get_actor("cook")
	if button == MouseButton.LEFT:
		interact(character, get_object("oven"), "look_at")
		print("old returned")
	else:
		print(is_approaching(character))
		print(is_interacting(character))
		interact(character, get_object("mug"), "look_at")
		print("new returned")
)");
        enterApproachRoom(g);
        auto& runtime = *g.runtime;
        runtime.configureInput({200, 150}, {200, 150}, {.virtualResolution = {200, 150}}, true, false);
        runtime.collectInput(MouseButtonEvent{MouseButton::Left, true, {60, 50}});
        g.frames(1, 0.0);
        auto* actor = runtime.activeRoom()->actor("cook");
        REQUIRE(actor != nullptr);
        CHECK(actor->isWalking());

        runtime.collectInput(MouseButtonEvent{MouseButton::Right, true, {60, 50}});
        g.frames(1, elapsed);
        CHECK_EQ(g.joined(), std::string("True\nFalse\n"));
        CHECK(!actor->isWalking());
        CHECK(actor->facing() == room::Facing::NorthWest);
        g.frames(2, 0.0);
        CHECK_EQ(g.joined(), std::string("My favourite coffee mug.\nnew returned\n"));
        CHECK_EQ(runtime.sessionCoroutineCount(), std::size_t{0});
    }
}

SCHUIMM_TEST(Runtime_ExecutingInteractionsCanOverlapAndExposeTheirPhase)
{
    Game g(R"(func hold():
	interact(get_actor("cook"), get_object("mug"), "hold")
	print("hold returned")

func inspect():
	interact(get_actor("cook"), get_object("mug"), "look_at")
	print("inspect returned")

func hide():
	set_visible(get_object("mug"), False)

func probe():
	var character: actor = get_actor("cook")
	print(is_approaching(character))
	print(is_interacting(character))
)");
    enterApproachRoom(g);
    REQUIRE(g.runtime->start("hold").has_value());
    g.frames(2, 0.0);
    CHECK_EQ(g.joined(), std::string("False\nTrue\n")); // First instructions of the handler.

    REQUIRE(g.runtime->start("inspect").has_value());
    g.frames(3, 0.0);
    CHECK_EQ(g.joined(), std::string("My favourite coffee mug.\ninspect returned\n"));
    REQUIRE(g.runtime->start("hide").has_value());
    REQUIRE(g.runtime->start("probe").has_value());
    g.frames(1, 0.0);
    CHECK_EQ(g.joined(), std::string("False\nTrue\n")); // The older event is still waiting.
    g.frames(2, 1.0);
    CHECK_EQ(g.joined(), std::string("held\nhold returned\n"));
    REQUIRE(g.runtime->start("probe").has_value());
    g.frames(1, 0.0);
    CHECK_EQ(g.joined(), std::string("False\nFalse\n"));
}

SCHUIMM_TEST(Runtime_CancelInteractionLeavesUnrelatedMovementAndSpawnedWork)
{
    Game g(R"(func act():
	interact(get_actor("cook"), get_object("mug"), "background")
	print("interaction returned")

func wait_too():
	interact(get_actor("cook"), get_object("mug"), "hold")
	print("other handler returned")

func walk():
	walk_to(get_actor("cook"), vec2(100, 250))
	print("walk returned")

func stop_interactions():
	cancel_interaction(get_actor("cook"))
)");
    enterApproachRoom(g);
    REQUIRE(g.runtime->start("act").has_value());
    g.frames(3, 0.0);
    REQUIRE(g.runtime->start("wait_too").has_value());
    g.frames(2, 0.0);
    CHECK_EQ(g.joined(), std::string("False\nTrue\n"));
    REQUIRE(g.runtime->start("walk").has_value());
    REQUIRE(g.runtime->start("stop_interactions").has_value());
    g.frames(1, 0.0);
    auto* actor = g.runtime->activeRoom()->actor("cook");
    REQUIRE(actor != nullptr);
    CHECK(actor->isWalking());
    g.frames(1, 0.6);
    CHECK_EQ(g.joined(), std::string("delayed reward\n"));
    g.frames(1, 2.0);
    CHECK_EQ(g.joined(), std::string("walk returned\n"));
    CHECK_EQ(g.runtime->sessionCoroutineCount(), std::size_t{0});
}

SCHUIMM_TEST(Runtime_InteractionsContinueWhenTheirTargetsBecomeHiddenOrNoninteractive)
{
    Game g(R"(func first():
	print(interact(get_actor("cook"), get_object("oven"), "look_at"))

func second():
	if not interact(get_actor("cook_2"), get_object("waypoint"), "missing"):
		print("second returned")

func hide():
	set_visible(get_object("oven"), False)

func disable():
	set_interactive(get_object("oven"), False)
)");
    enterApproachRoom(g);
    auto& room = *g.runtime->activeRoom();
    auto* first = room.actor("cook");
    auto* second = room.actor("cook_2");
    REQUIRE(first && second);
    REQUIRE(g.runtime->start("first").has_value());
    REQUIRE(g.runtime->start("second").has_value());
    g.frames(1, 0.0);
    CHECK(first->isWalking());
    CHECK(second->isWalking());
    REQUIRE(g.runtime->start("disable").has_value());
    g.frames(1, 0.1);
    CHECK(first->isWalking());
    CHECK(second->isWalking());
    CHECK(g.output.empty());

    // Hide the oven after the approach reaches it, before event dispatch for this frame.
    REQUIRE(g.runtime->start("hide").has_value());
    g.frames(1, 4.0);
    CHECK(first->position() == (Vec2{400, 80}));
    CHECK(second->position() == (Vec2{300, 100}));
    CHECK(g.output.empty());
    g.frames(2, 0.0);
    const auto output = g.joined();
    CHECK(output.contains("oven inspected 1\n"));
    CHECK(output.contains("True\n"));
    CHECK(output.contains("second returned\n"));

    // Start another approach while the oven is already hidden and noninteractive.
    REQUIRE(first->setPosition({100, 100}).has_value());
    REQUIRE(g.runtime->start("first").has_value());
    g.frames(1, 0.0);
    CHECK(first->isWalking());
    g.frames(1, 4.0);
    g.frames(2, 0.0);
    CHECK(first->position() == (Vec2{400, 80}));
    CHECK_EQ(g.joined(), std::string("oven inspected 2\nTrue\n"));
}

SCHUIMM_TEST(Runtime_InteractChecksTargetPoseAgainBeforeDispatch)
{
    Game g(R"(func act():
	interact(get_actor("cook"), get_object("oven"), "look_at")
	print("returned")

func move_target():
	set_position(get_object("oven"), vec2(200, 140))
)");
    enterApproachRoom(g);
    auto* actor = g.runtime->activeRoom()->actor("cook");
    REQUIRE(actor != nullptr);
    REQUIRE(g.runtime->start("act").has_value());
    g.frames(1, 0.0);
    REQUIRE(g.runtime->start("move_target").has_value());
    g.frames(1, 4.0);
    CHECK(actor->position() == (Vec2{400, 80}));
    CHECK(actor->movement().requested == (Vec2{290, 120}));
    CHECK(actor->isWalking());
    CHECK(g.output.empty());
    g.frames(1, 2.0);
    g.frames(2, 0.0);
    CHECK(actor->position() == (Vec2{290, 120}));
    CHECK_EQ(g.joined(), std::string("oven inspected 1\nreturned\n"));
}

SCHUIMM_TEST(Runtime_OrdinaryMovementAndExplicitStopsCancelPendingInteractions)
{
    Game g(R"(func act():
	interact(get_actor("cook"), get_object("oven"), "look_at")
	print("old returned")

func replace():
	walk_to(get_actor("cook"), vec2(50, 260))
	print("walk returned")

func stop():
	stop_walking(get_actor("cook"))

func standalone_and_probe():
	var character: actor = get_actor("cook")
	spawn walk_to_entity(character, get_object("oven"))
	yield()
	print(is_approaching(character))
	print(is_interacting(character))
)");
    enterApproachRoom(g);
    auto* actor = g.runtime->activeRoom()->actor("cook");
    REQUIRE(actor != nullptr);

    REQUIRE(g.runtime->start("act").has_value());
    g.frames(1, 0.0);
    REQUIRE(g.runtime->start("stop").has_value());
    g.frames(2, 0.0);
    CHECK(!actor->isWalking());
    CHECK(g.output.empty());

    REQUIRE(g.runtime->start("act").has_value());
    g.frames(1, 0.0);
    REQUIRE(g.runtime->start("replace").has_value());
    g.frames(1, 4.0); // Replacement begins after the physical route arrived.
    CHECK(actor->movement().requested == (Vec2{50, 260}));
    CHECK(actor->isWalking());
    g.frames(2, 5.0);
    CHECK_EQ(g.joined(), std::string("walk returned\n"));

    REQUIRE(g.runtime->start("standalone_and_probe").has_value());
    g.frames(3, 0.0);
    CHECK(actor->isWalking());
    CHECK_EQ(g.joined(), std::string("False\nFalse\n"));
}

// move_to() takes the actor's position: it ends a pending interaction with a room target in
// either phase, also one that arrived in this update and waits for its handler to be dispatched
// (its request and position still match then); never a handler that runs, never an interaction
// with an interface object or an item.
SCHUIMM_TEST(Runtime_MoveToEndsPendingSpatialInteractions)
{
    Game g(R"(func act():
	interact(get_actor("cook"), get_object("oven"), "simmer")
	print("act returned")

func glide_at_arrival():
	wait(3.9)
	print(is_approaching(get_actor("cook")))
	move_to(get_actor("cook"), vec2(100, 200), 1.0)
	print("glided")

func glide():
	move_to(get_actor("cook"), vec2(100, 200), 1.0)
	print("glided")

func click():
	print(interact(get_actor("cook"), get_interface_object(get_interface("panel"), "button"), "click"))
)");
    g.write("Game.game.json", gameWithSettings(R"("interfaces":["UI/Panel.interface.json"])"));
    g.write("UI/Panel.interface.json", R"({"version":1,"persistent":true,"id":"panel","script":"UI/Panel.sch",
               "objects":[{"id":"button","position":[0,0]}]})");
    g.write("UI/Panel.sch", R"(object button:
	func click():
		print("clicked")
)");
    g.build();
    g.newSession();

    // Arrived in this update, the handler not dispatched yet: the move ends the interaction.
    enterApproachRoom(g);
    auto* actor = g.runtime->activeRoom()->actor("cook");
    REQUIRE(actor != nullptr);
    REQUIRE(g.runtime->start("act").has_value());
    REQUIRE(g.runtime->start("glide_at_arrival").has_value());
    g.frames(1, 0.0);
    g.frames(1, 4.0); // The approach arrives and the wait ends in the same update.
    CHECK_EQ(g.joined(), std::string("True\n"));
    CHECK(!actor->isWalking());
    g.frames(2, 0.5);
    CHECK((actor->position() == Vec2{100, 200}));
    CHECK_EQ(g.joined(), std::string("glided\n")); // simmer never ran, and act was cancelled.

    // During the approach.
    enterApproachRoom(g);
    actor = g.runtime->activeRoom()->actor("cook");
    REQUIRE(g.runtime->start("act").has_value());
    g.frames(1, 0.0);
    REQUIRE(actor->isWalking());
    REQUIRE(g.runtime->start("glide").has_value());
    g.frames(1, 0.0);
    CHECK(!actor->isWalking());
    g.frames(3, 0.5);
    CHECK((actor->position() == Vec2{100, 200}));
    CHECK_EQ(g.joined(), std::string("glided\n"));

    // A handler that runs goes on.
    enterApproachRoom(g);
    actor = g.runtime->activeRoom()->actor("cook");
    REQUIRE(g.runtime->start("act").has_value());
    g.frames(1, 0.0);
    g.frames(1, 4.0);
    g.frames(1, 0.0);
    CHECK_EQ(g.joined(), std::string("vec2(360.0, 100.0)\n"));
    REQUIRE(g.runtime->start("glide").has_value());
    g.frames(3, 0.5);
    CHECK_EQ(g.joined(), std::string("1\nact returned\nglided\n"));

    // An interaction with an interface object waits for no position: the move leaves it.
    REQUIRE(g.runtime->start("click").has_value());
    REQUIRE(g.runtime->start("glide").has_value());
    g.frames(3, 0.5);
    CHECK_EQ(g.joined(), std::string("clicked\nTrue\nglided\n"));
}

SCHUIMM_TEST(Runtime_InteractionRoomReplacementCancelsBothPhases)
{
    Game g(R"(func act():
	interact(get_actor("cook"), get_object("oven"), "simmer")
	print("returned")
)");
    const auto tokens = script::CompletionToken::liveCount();
    for (const bool executing : {false, true}) {
        enterApproachRoom(g);
        const auto caller = g.runtime->start("act");
        REQUIRE(caller.has_value());
        g.frames(1, 0.0);
        if (executing) {
            g.frames(1, 4.0);
            g.frames(1, 0.0);
            CHECK_EQ(g.joined(), std::string("vec2(360.0, 100.0)\n"));
        }
        g.runtime->leaveRoom();
        CHECK(g.host.state(*caller) == script::CoroutineState::Cancelled);
        g.frames(2, 1.0);
        CHECK(g.joined().empty());
        CHECK_EQ(script::CompletionToken::liveCount(), tokens);
    }
}

SCHUIMM_TEST(Runtime_InteractionHandlerErrorsPropagateToTheirWaitingCaller)
{
    Game g(R"(func run_bad():
	print(interact(get_actor("cook"), get_object("oven"), "broken"))

func run_typed():
	print(interact(get_actor("cook"), get_object("oven"), "typed"))
)");
    enterApproachRoom(g);
    REQUIRE(g.runtime->start("run_bad").has_value());
    g.frames(1, 0.0);
    g.frames(1, 4.0);
    g.frames(2, 0.0);
    REQUIRE(g.errors.size() == 2);
    CHECK(g.errors.back().message.find("reference is null") != std::string::npos);
    CHECK_EQ(g.errors.back().stack.back().function, std::string("run_bad"));
    CHECK(g.output.empty());
    g.errors.clear();

    REQUIRE(g.runtime->start("run_typed").has_value());
    g.frames(2, 0.0);
    REQUIRE(g.errors.size() == 1);
    CHECK(g.errors[0].message.find("requires 1 explicit arguments") != std::string::npos);
    CHECK_EQ(g.errors[0].function, std::string("run_typed"));
}

SCHUIMM_TEST(Runtime_ReplacingInteractionsReclaimsTheirOperations)
{
    Game g(R"(func act():
	interact(get_actor("cook"), get_object("oven"), "look_at")
	print("returned")

func stop_interaction():
	cancel_interaction(get_actor("cook"))
)");
    enterApproachRoom(g);
    const auto tokens = script::CompletionToken::liveCount();
    for (int i = 0; i < 100; ++i) {
        REQUIRE(g.runtime->start("act").has_value());
        g.frames(1, 0.0);
    }
    CHECK_EQ(g.runtime->sessionCoroutineCount(), std::size_t{1});
    CHECK_EQ(g.host.scheduler().slotCapacity(), std::size_t{2});
    REQUIRE(g.runtime->start("stop_interaction").has_value());
    g.frames(2, 0.0);
    CHECK_EQ(g.runtime->sessionCoroutineCount(), std::size_t{0});
    CHECK_EQ(g.runtime->context().pendingWalks(), std::size_t{0});
    CHECK_EQ(script::CompletionToken::liveCount(), tokens);
    const auto caller = g.runtime->start("act");
    REQUIRE(caller.has_value());
    g.frames(1, 0.0);
    REQUIRE(g.host.cancel(*caller));
    CHECK(!g.runtime->activeRoom()->actor("cook")->isWalking());
    g.frames(2, 0.0);
    CHECK_EQ(script::CompletionToken::liveCount(), tokens);
    CHECK(g.joined().empty());
}

SCHUIMM_TEST(Runtime_InteractionReplacementPreservesAnAlreadyFailedApproach)
{
    Game g(R"(func first():
	interact(get_actor("cook"), get_object("waypoint"), "look_at")
	print("first returned")

func replace():
	print(interact(get_actor("cook"), get_object("mug"), "look_at"))
)");
    g.write("Actors/Cook.actor.json", R"({
        "version": 1, "id": "cook", "script": "Actors/Cook.sch",
        "animation_resources": { "main": "Art/cook.anim.json" },
        "animations": { "idle": { "any": { "resource": "main", "clip": "idle" } },
                        "walk": { "east": { "resource": "main", "clip": "walk" } } },
        "default_animation": "idle", "default_facing": "south",
        "movement": { "speed": 100, "walk_animation": "walk", "idle_animation": "idle", "perspective_speed": false }
    })");
    enterApproachRoom(g);
    REQUIRE(g.runtime->start("first").has_value());
    g.frames(1, 0.0);
    auto* target = g.runtime->activeRoom()->object("waypoint");
    REQUIRE(target != nullptr);
    REQUIRE(target->setPosition({50, 100}).has_value());
    REQUIRE(g.runtime->start("replace").has_value());
    g.frames(1, 0.0);
    REQUIRE(g.errors.size() == 1);
    CHECK(g.errors[0].message.find("interact()") != std::string::npos);
    CHECK(g.errors[0].message.find("west") != std::string::npos);
    CHECK_EQ(g.errors[0].function, std::string("first"));
    CHECK(g.output.empty());
    g.errors.clear();
    g.frames(2, 0.0);
    CHECK_EQ(g.joined(), std::string("My favourite coffee mug.\nTrue\n"));
}

SCHUIMM_TEST(Runtime_ItemDiscoveryValidatesResourcesAndBehaviour)
{
    Game g;
    const auto gamePath = asset("Game.game.json");
    const auto itemPath = "Items/Mug.item.json";
    g.write(gamePath.view(), gameWithSettings(R"("items": ["Items/Mug.item.json"])"));
    auto compile = [&] { return compileGame(*g.locator, gamePath); };
    const auto missing = compile();
    REQUIRE(!missing.has_value());
    CHECK(missing.error().message.contains(itemPath));

    g.write(itemPath, R"({"version":1,"id":"cup","sprite":"../outside.png"})");
    const auto invalidPath = compile();
    REQUIRE(!invalidPath.has_value());
    CHECK(invalidPath.error().message.contains("sprite"));

    g.write("Art/broken-item.png", "invalid image");
    g.write(itemPath, R"({"version":1,"id":"cup","sprite":"Art/broken-item.png"})");
    const auto invalidImage = compile();
    REQUIRE(!invalidImage.has_value());
    CHECK(invalidImage.error().message.contains("sprite"));

    g.write(itemPath, R"({"version":1,"id":"cup","sprite":"Art/sheet.png","hotspot":[64,0]})");
    const auto badHotspot = compile();
    REQUIRE(!badHotspot.has_value());
    CHECK(badHotspot.error().message.contains("hotspot"));

    g.write(itemPath, R"({"version":1,"id":"cup","sprite":"Art/sheet.png","script":"Items/Mug.sch"})");
    const auto missingScript = compile();
    REQUIRE(!missingScript.has_value());
    CHECK(missingScript.error().message.contains("Items/Mug.sch"));

    g.write("Items/Mug.sch", "func helper():\n\tpass\n");
    const auto missingBehaviour = compile();
    REQUIRE(missingBehaviour.has_value());
    CHECK(!(*missingBehaviour)->result.success);
    CHECK(script::formatDiagnostics((*missingBehaviour)->result).contains("requires an 'item:' declaration"));

    g.write("Items/Mug.sch", "actor:\n\tfunc use():\n\t\tpass\n");
    const auto wrongBehaviour = compile();
    REQUIRE(wrongBehaviour.has_value());
    CHECK(!(*wrongBehaviour)->result.success);
    CHECK(script::formatDiagnostics((*wrongBehaviour)->result).contains("actor scripts; this is an item script"));

    g.write(itemPath, R"({"version":1,"id":"cup","sprite":"Art/sheet.png","script":"Actors/Cook.sch"})");
    const auto conflict = compile();
    REQUIRE(!conflict.has_value());
    CHECK(conflict.error().message.contains("uses it as an actor script"));

    g.write(itemPath, R"({"version":1,"id":"cup","sprite":"Art/sheet.png"})");
    g.write(gamePath.view(), gameWithSettings(R"("items": ["Items/Mug.item.json", "Items/Other.item.json"])"));
    g.write("Items/Other.item.json", R"({"version":1,"id":"cup","sprite":"Art/sheet.png","hotspot":[4.5,7]})");
    const auto duplicate = compile();
    REQUIRE(!duplicate.has_value());
    CHECK(duplicate.error().message.contains("duplicate item id 'cup'"));

    g.write("Items/Other.item.json", R"({"version":1,"id":"other","name":"Other item","sprite":"Art/sheet.png","hotspot":[4.5,7]})");
    const auto valid = compile();
    REQUIRE(valid.has_value());
    REQUIRE((*valid)->result.success);
    const auto& items = (*valid)->sources.items;
    REQUIRE(items.size() == 2);
    CHECK_EQ(items[0]->name, std::string("cup"));
    CHECK((items[0]->hotspot == Vec2{32.0f, 32.0f}));
    CHECK_EQ(items[1]->name, std::string("Other item"));
    CHECK((items[1]->hotspot == Vec2{4.5f, 7.0f}));
}

SCHUIMM_TEST(Runtime_InventoryIsOrderedAndReplacementsAreAtomic)
{
    Game g;
    g.write("Game.game.json", gameWithSettings(R"("items": ["Items/Key.item.json", "Items/Mug.item.json"])"));
    g.write("Items/Key.item.json", R"({"version":1,"id":"key","sprite":"Art/sheet.png"})");
    g.write("Items/Mug.item.json", R"({"version":1,"id":"cup","sprite":"Art/sheet.png"})");
    g.write("Scripts/Global.sch", concat(globalScript, R"(
var remembered_item: item
var saved: array[item]

func fill():
	var key = get_item("key")
	var mug = get_item("cup")
	remembered_item = key
	print(get_inventory_count())
	print(get_item("missing") == None)
	remove_inventory(key)
	add_inventory(key)
	add_inventory(mug)
	add_inventory(key)
	print(get_inventory_count())
	remove_inventory(key)
	print(has_inventory(key))
	add_inventory(key)
	print(get_inventory_item(0) == mug)
	print(get_inventory_item(1) == key)
	saved = get_inventory()
	clear(saved)
	print(get_inventory_count())
	var replacement: array[item] = [key]
	set_inventory(replacement)
	append(replacement, mug)
	print(get_inventory_count())
	print(get_inventory_item(0) == key)

func reject_duplicate():
	var mug = get_item("cup")
	set_inventory([mug, mug])

func reject_null():
	set_inventory([get_item("cup"), None])

func reject_stale(old: item):
	print(is_valid(old))
	print(as_item(old) == None)
	set_inventory([get_item("cup"), old])

func show_inventory():
	print(get_inventory_count())
	print(get_name(get_inventory_item(0)))

func invalid_index():
	print(get_inventory_item(-1))
)"));
    g.build();
    g.newSession();
    REQUIRE(g.runtime->start("fill").has_value());
    g.frames();
    CHECK_EQ(g.joined(), std::string("0\nTrue\n2\nFalse\nTrue\nTrue\n2\n1\nTrue\n"));
    const auto old = *g.runtime->globals()->find("remembered_item");

    REQUIRE(g.runtime->start("reject_duplicate").has_value());
    g.frames();
    REQUIRE(g.errors.size() == 1);
    CHECK(g.errors[0].message.contains("Inventory index 1: duplicate item 'cup'"));
    g.errors.clear();
    REQUIRE(g.runtime->start("reject_null").has_value());
    g.frames();
    REQUIRE(g.errors.size() == 1);
    CHECK(g.errors[0].message.contains("Inventory index 1: the item reference is null"));
    g.errors.clear();
    REQUIRE(g.runtime->start("show_inventory").has_value());
    g.frames();
    CHECK_EQ(g.joined(), std::string("1\nkey\n"));

    g.newSession();
    REQUIRE(g.runtime->start("fill").has_value());
    g.frames();
    CHECK_EQ(g.joined(), std::string("0\nTrue\n2\nFalse\nTrue\nTrue\n2\n1\nTrue\n"));
    CHECK(old.asReference() != g.runtime->globals()->find("remembered_item")->asReference());
    REQUIRE(g.runtime->start("reject_stale", {old}).has_value());
    g.frames();
    REQUIRE(g.errors.size() == 1);
    CHECK(g.errors[0].message.contains("has expired: it is not in this game session"));
    g.errors.clear();
    REQUIRE(g.runtime->start("show_inventory").has_value());
    g.frames();
    CHECK_EQ(g.joined(), std::string("False\nTrue\n1\nkey\n"));
    REQUIRE(g.runtime->start("invalid_index").has_value());
    g.frames();
    REQUIRE(g.errors.size() == 1);
    CHECK(g.errors[0].message.contains("Inventory index -1 out of bounds for length 1"));
}

SCHUIMM_TEST(Runtime_ItemBehaviourAndDisplayNamesSurviveRoomChanges)
{
    Game g;
    g.write("Game.game.json", gameWithSettings(R"("items": ["Items/Key.item.json", "Items/Mug.item.json"])"));
    g.write("Items/Key.item.json", R"({"version":1,"id":"key","name":"Brass key","sprite":"Art/sheet.png","script":"Items/Item.sch"})");
    g.write("Items/Mug.item.json", R"({"version":1,"id":"cup","name":"Inventory mug","sprite":"Art/sheet.png","script":"Items/Item.sch"})");
    g.write("Items/Item.sch", R"(item:
	var uses: int = 0

	func record():
		uses += 1
		award_points(3)

	func later():
		record()
		wait(0.4)
		print("after room change " + get_name(self) + " " + str(uses))

	func visit():
		record()
		print(get_name(self) + " " + str(uses))

	func use_with(other: item):
		print(get_name(self) + " and " + get_name(other))
)");
    auto kitchen = std::string(kitchenRoom);
    kitchen.replace(kitchen.find(R"("id": "mug")"), std::string_view(R"("id": "mug")").size(), R"("id": "mug", "name": "Room mug")");
    kitchen.replace(kitchen.find(R"("id": "cook")"), std::string_view(R"("id": "cook")").size(), R"("id": "cook", "name": "Kitchen cook")");
    g.write("Rooms/Kitchen.room.json", kitchen);
    g.write("Actors/Cook.actor.json", concat(cookActor.substr(0, cookActor.size() - 1), R"(, "name": "Cook resource"})"));
    g.write("Scripts/Global.sch", concat(globalScript, R"(
var remembered_item: item

func setup_inventory():
	var key = get_item("key")
	var mug = get_item("cup")
	var room_mug = get_object("mug")
	remembered_item = key
	var picked: entity = room_mug
	print(as_object(picked) == room_mug)
	print(as_item(picked) == None)
	picked = mug
	print(as_item(picked) == mug)
	print(as_actor(picked) == None)
	print(get_name(room_mug))
	print(get_name(mug))
	print(get_name(get_actor("cook")))
	print(get_name(get_actor("cook_2")))
	print(get_name(get_object("oven")))
	set_name(room_mug, "Renamed room mug")
	set_name(get_actor("cook"), "Renamed cook")
	set_name(key, "Renamed key")
	add_inventory(key)
	add_inventory(mug)
	remove_inventory(key)
	set_visible(key, False)
	print(is_visible(key))
	print(is_valid(key))
	print(get_inventory_count())

func inspect_items():
	print(get_inventory_item(0) == get_item("cup"))
	print(remembered_item == get_item("key"))
	print(get_name(remembered_item))
	print(has_event(get_item("key"), "visit"))
	print(trigger_event(get_item("key"), "visit"))
	print(trigger_event(get_item("cup"), "visit"))
	print(trigger_event(get_item("key"), "missing"))

func inspect_room():
	print(get_name(get_object("mug")))
	print(get_name(get_actor("cook")))
)"));
    g.build();
    g.newSession();
    g.enter("Rooms/Kitchen.room.json");
    REQUIRE(g.runtime->start("setup_inventory").has_value());
    g.frames();
    CHECK_EQ(g.joined(), std::string("True\nTrue\nTrue\nTrue\nRoom mug\nInventory mug\nKitchen cook\nCook resource\noven\nFalse\nTrue\n1\n"));
    REQUIRE(g.runtime->activeRoom()->object("mug") != nullptr);
    CHECK_EQ(g.runtime->activeRoom()->object("mug")->name(), std::string("Renamed room mug"));
    CHECK_EQ(g.runtime->activeRoom()->actor("cook")->name(), std::string("Renamed cook"));
    g.handled(g.runtime->dispatchItem("key", "later"));
    g.frames();
    g.enter("Rooms/Garden.room.json");
    g.frames(8);
    CHECK_EQ(g.joined(), std::string("after room change Renamed key 1\n"));
    REQUIRE(g.runtime->start("inspect_items").has_value());
    g.frames(8);
    CHECK_EQ(g.joined(), std::string("True\nTrue\nRenamed key\nTrue\nRenamed key 2\nTrue\nInventory mug 1\nTrue\nFalse\n"));
    CHECK_EQ(g.global("score"), std::int64_t{9});
    g.handled(g.runtime->dispatchItem("cup", "use_with", {*g.runtime->globals()->find("remembered_item")}));
    g.frames();
    CHECK_EQ(g.joined(), std::string("Inventory mug and Renamed key\n"));

    g.enter("Rooms/Kitchen.room.json");
    REQUIRE(g.runtime->start("inspect_room").has_value());
    g.frames();
    CHECK_EQ(g.joined(), std::string("Room mug\nKitchen cook\n"));
}

SCHUIMM_TEST(Runtime_InterfaceResourcesAndScriptsAreValidated)
{
    Game g;
    const auto manifest = gameWithSettings(R"("interfaces": ["UI/Panel.interface.json"])");
    g.write("Game.game.json", manifest);
    const auto compile = [&] { return compileGame(*g.locator, asset("Game.game.json")); };
    CHECK(!compile().has_value());
    g.write("UI/Panel.interface.json", R"({"version":1,"persistent":true,"id":"panel","actors":[]})");
    const auto actors = compile();
    REQUIRE(!actors.has_value());
    CHECK(actors.error().message.contains("actors"));
    g.write("UI/Panel.interface.json", R"({"version":1,"persistent":true,"id":"panel","layers":[
        {"id":"box","sprite":"Art/missing.png","position":[0,0]}]})");
    const auto art = compile();
    REQUIRE(!art.has_value());
    CHECK(art.error().message.contains("layers[0].sprite"));
    g.write("UI/Panel.interface.json", R"({"version":1,"persistent":true,"id":"panel","objects":[{"id":"knob","position":[0,0],"depth":3}]})");
    const auto depth = compile();
    REQUIRE(!depth.has_value());
    CHECK(depth.error().message.contains("objects[0].depth: depth belongs to rooms"));
    g.write("UI/Panel.interface.json", R"({"version":1,"persistent":true,"id":"panel","layers":[{"id":"panel_back","sprite":"x.png","position":[0,0],"parallax":[0,0]}]})");
    const auto parallax = compile();
    REQUIRE(!parallax.has_value());
    CHECK(parallax.error().message.contains("layers[0].parallax: parallax and zoom factors belong to rooms"));
    g.write("UI/Panel.interface.json", R"({"version":1,"persistent":true,"id":"panel","layer":3})");
    const auto renamed = compile();
    REQUIRE(!renamed.has_value());
    CHECK(renamed.error().message.contains("layer: unknown property")); // The stacking order is "order".
    g.write("UI/Panel.interface.json", R"({"version":1,"persistent":true,"id":"panel","props":[]})");
    const auto props = compile();
    REQUIRE(!props.has_value());
    CHECK(props.error().message.contains("props: unknown property"));

    g.write("UI/Panel.interface.json", R"({"version":1,"persistent":true,"id":"panel","script":"Rooms/Kitchen.sch"})");
    const auto role = compile();
    REQUIRE(!role.has_value());
    CHECK(role.error().message.contains("as an interface script"));
    g.write("UI/Panel.interface.json", R"({"version":1,"persistent":true,"id":"panel","script":"UI/Panel.sch"})");
    g.write("UI/Panel.sch", "object missing:\n\tfunc act():\n\t\tpass\n");
    const auto missing = compile();
    REQUIRE(missing.has_value());
    CHECK(!(*missing)->result.success);
    CHECK(script::formatDiagnostics((*missing)->result).contains("no object with id 'missing'"));
    g.write("UI/Panel.sch", "interface:\n\tfunc init(value: int):\n\t\tpass\n");
    const auto init = compile();
    REQUIRE(init.has_value());
    CHECK(!(*init)->result.success);
    CHECK(script::formatDiagnostics((*init)->result).contains("init handler must take no arguments and return nothing"));

    g.write("UI/Panel.sch", "interface:\n\tfunc ping():\n\t\tpass\n");
    g.write("UI/Other.interface.json", R"({"version":1,"persistent":true,"id":"panel"})");
    g.write("Game.game.json", gameWithSettings(R"("interfaces": ["UI/Panel.interface.json", "UI/Other.interface.json"])"));
    const auto duplicate = compile();
    REQUIRE(!duplicate.has_value());
    CHECK(duplicate.error().message.contains("duplicate interface id 'panel'"));
}

SCHUIMM_TEST(Runtime_InterfaceSceneStateAndPlaybackPersistAcrossRooms)
{
    Game g;
    g.write("Game.game.json", gameWithSettings(R"("interfaces": ["UI/Panel.interface.json", "UI/Other.interface.json"])"));
    g.write("UI/Panel.interface.json", R"({"version":1,"persistent":true,"id":"panel","script":"UI/Panel.sch","position":[10,20],"modal":true,"order":20,
       "objects":[{"id":"panel_button","name":"Panel button","position":[1,2],
       "animation_resources":{"main":"Art/button.anim.json"},
       "animations":{"idle":{"resource":"main","clip":"idle"},"flash":{"resource":"main","clip":"flash"}},
       "default_animation":"idle"}]})");
    g.write("UI/Other.interface.json", R"({"version":1,"persistent":true,"id":"other","script":"UI/Other.sch","objects":[{"id":"other_button","position":[1,2]}]})");
    g.write("Art/button.anim.json", R"({"version":1,"clips":{
       "idle":{"fps": 60, "loop":true,"frames":[{"image":"Art/sheet.png","source":[0,0,8,8],"pivot":[0,0],"hold":30}]},
       "flash":{"fps": 60, "loop":false,"frames":[{"image":"Art/sheet.png","source":[8,0,8,8],"pivot":[0,0],"hold":30}]}}})");
    g.write("UI/Panel.sch", R"(interface:
	var visits = 0

	func init():
		print("panel init")
		print(is_valid(get_interface("other")))
		print(get_inventory_count())

	func visit():
		visits += 1
		print(visits)
		print(get_order(self))
		print(get_position(self))
		print(is_modal(self))

object panel_button:
	var count = 0

	func flash():
		count += 1
		wait(play_animation(self, "flash"))
		print(get_name(self) + " " + str(count))
)");
    g.write("UI/Other.sch", "interface:\n\tfunc init():\n\t\tprint(\"other init\")\n");
    g.write("Scripts/Global.sch", concat(globalScript, R"(
var saved_scene: interface
var saved_button: object
var saved_scenes: array[interface]

func begin_interface():
	saved_scene = get_interface("panel")
	saved_button = get_interface_object(saved_scene, "panel_button")
	saved_scenes = [saved_scene, None]
	print(saved_scene in saved_scenes)
	print(saved_scene == saved_scenes[0])
	print(get_interface("missing") == None)
	print(saved_button != get_interface_object(get_interface("other"), "other_button"))
	print(saved_button != get_object("mug"))
	print(is_visible(saved_scene))
	print(has_event(saved_scene, "visit"))
	print(trigger_event(saved_scene, "visit"))
	set_position(saved_scene, vec2(11, 22))
	set_order(saved_scene, 9000000000)
	set_modal(saved_scene, False)
	set_visible(saved_scene, True)
	set_visible(saved_button, False)
	set_visible(saved_scene, False)
	set_name(saved_button, "Renamed button")
	print(trigger_event(saved_button, "flash"))

func inspect_interface():
	set_visible(saved_scene, True)
	print(is_visible(saved_button))
	print(as_object(saved_button) == saved_button)
	print(get_position(saved_button))
	print(trigger_event(saved_scene, "visit"))
	print(trigger_event(saved_scene, "missing"))

func check_stale(old_scene: interface, old_button: object):
	print(is_valid(old_scene))
	print(is_valid(old_button))
)"));
    g.build();
    g.newSession();
    g.enter("Rooms/Kitchen.room.json");
    g.frames();
    CHECK_EQ(g.joined(), std::string("panel init\nTrue\n0\nother init\n"));
    REQUIRE(g.runtime->start("begin_interface").has_value());
    g.frames(3);
    g.enter("Rooms/Garden.room.json");
    g.frames(14);
    CHECK_EQ(g.joined(), std::string("True\nTrue\nTrue\nTrue\nTrue\nFalse\nTrue\n1\n20\nvec2(10.0, 20.0)\nTrue\nTrue\nRenamed button 1\nTrue\n"));
    REQUIRE(g.runtime->start("inspect_interface").has_value());
    g.frames(8);
    CHECK_EQ(g.joined(), std::string("False\nTrue\nvec2(1.0, 2.0)\n2\n9000000000\nvec2(11.0, 22.0)\nFalse\nTrue\nFalse\n"));
    const auto oldScene = *g.runtime->globals()->find("saved_scene");
    const auto oldButton = *g.runtime->globals()->find("saved_button");
    g.newSession();
    REQUIRE(g.runtime->start("check_stale", {oldScene, oldButton}).has_value());
    g.frames();
    CHECK_EQ(g.joined(), std::string("panel init\nTrue\n0\nother init\nFalse\nFalse\n"));
}

SCHUIMM_TEST(Runtime_RoomlessInterfaceReceivesPointerEventsAndInitialViewport)
{
    Camera2D camera({200, 100});
    camera.setPosition({350, 240});
    Game g(R"(func mouse_moved(position: vec2):
	print(position)
	print(get_name(get_mouse_over()))

func mouse_scrolled(delta: vec2):
	print(delta)

func mouse_pressed(button: MouseButton, position: vec2, target: entity):
	print(position)
	print(get_name(target))
)", &camera);
    g.write("Game.game.json", gameWithSettings(R"("interfaces":["UI/Title.interface.json"])"));
    g.write("UI/Title.interface.json", R"({"version":1,"persistent":true,"id":"title","visible":true,"script":"UI/Title.sch",
        "objects":[{"id":"start","name":"Start","position":[90,20],
        "hit_area":{"type":"rectangle","position":[0,0],"size":[20,20]}}]})");
    g.write("UI/Title.sch", R"(interface:
	func init():
		print(get_screen_width())
		print(get_screen_size())
)");
    g.build();
    g.newSession(&camera);
    auto& runtime = *g.runtime;
    REQUIRE(runtime.activeRoom() == nullptr);
    CHECK(g.joined().empty());
    runtime.configureInput({300, 300}, {600, 600}, {.virtualResolution = {200, 100}}, true, false);
    g.frames(1);
    CHECK_EQ(g.joined(), std::string("200\nvec2(200.0, 100.0)\n"));

    runtime.collectInput(MouseMovedEvent{{150, 10}}); // Letterbox.
    runtime.collectInput(MouseWheelEvent{{0, 3}, std::nullopt});
    g.frames(1);
    CHECK(g.joined().empty());

    runtime.collectInput(MouseMovedEvent{{150, 120}});
    runtime.collectInput(MouseWheelEvent{{0, 2}, std::nullopt});
    runtime.collectInput(MouseButtonEvent{MouseButton::Left, true, {150, 120}});
    g.frames(1);
    CHECK_EQ(g.joined(), std::string("vec2(100.0, 30.0)\nStart\nvec2(0.0, 2.0)\nvec2(100.0, 30.0)\nStart\n"));
}

SCHUIMM_TEST(Runtime_InterfaceDrawingUsesVirtualCoordinatesAndStableLayers)
{
    test::MockWindow window;
    test::FakeRenderer renderer;
    Camera2D camera;
    Game g(R"(func change_layers():
	set_order(get_interface("first"), 9)
	set_visible(get_interface("hidden"), True)
	set_position(get_interface("second"), vec2(100, 25))
)", &camera);
    g.write("Game.game.json", gameWithSettings(R"(
        "interfaces":["UI/First.interface.json","UI/Second.interface.json","UI/Hidden.interface.json"],
        "cursors":[{"id":"arrow","image":"Art/cursor.png","hotspot":[0,0]}],"default_cursor":"arrow")"));
    g.write("Art/cursor.png", test::opaquePng(4, 4));
    g.write("Art/hidden.png", test::opaquePng(8, 8));
    g.write("UI/First.interface.json", R"({"version":1,"persistent":true,"id":"first","position":[10,5],"visible":true,"order":1,
                "objects":[{"id":"first_button","position":[4,12],"sprite":"Art/sheet.png"}],
                "layers":[{"id":"panel","position":[2,8],"sprite":"Art/sheet.png","blocks_picking":true}]})");
    g.write("UI/Second.interface.json", R"({"version":1,"persistent":true,"id":"second","position":[20,5],"visible":true,"order":1,
                "objects":[{"id":"second_button","position":[4,12],"sprite":"Art/sheet.png"}]})");
    g.write("UI/Hidden.interface.json", R"({"version":1,"persistent":true,"id":"hidden","position":[30,5],
                "objects":[{"id":"hidden_button","position":[4,12],"sprite":"Art/hidden.png"}]})");
    g.build();
    g.newSession(&camera);
    ResourceCache<Image> images(*g.locator, loadImage);
    TextureCache textures(renderer, images);
    window.windowSize = {640, 360};
    window.pixelSize = {1280, 720};
    window.pointer = Vec2{50, 40};
    REQUIRE(g.runtime->attachCursorDisplay(window, textures, {.virtualResolution = {640, 360}}).has_value());
    CHECK_EQ(renderer.texturesCreated, 1);
    const auto view = Transform2D::translation({100, 50});
    renderer.setView(view);
    renderer.fillRect({1, 1, 2, 2}, Color::black(), 1000);
    REQUIRE(g.runtime->drawInterfaces(renderer, textures).has_value());
    g.runtime->drawCursor(renderer);
    REQUIRE(renderer.sprites.size() == 5);
    CHECK(renderer.sprites[1].destination == (RectF{12, 13, 64, 64}));
    CHECK(renderer.sprites[2].destination == (RectF{14, 17, 64, 64}));
    CHECK(renderer.sprites[3].destination == (RectF{24, 17, 64, 64}));
    CHECK(renderer.sprites[4].destination == (RectF{50, 40, 4, 4}));
    CHECK(renderer.view() == view);
    CHECK(renderer.lastSpriteView == Transform2D::identity());
    CHECK_EQ(renderer.texturesCreated, 2);

    REQUIRE(g.runtime->start("change_layers").has_value());
    g.frames();
    renderer.sprites.clear();
    REQUIRE(g.runtime->drawInterfaces(renderer, textures).has_value());
    REQUIRE(renderer.sprites.size() == 4);
    CHECK(renderer.sprites[0].destination == (RectF{34, 17, 8, 8}));
    CHECK(renderer.sprites[1].destination == (RectF{104, 37, 64, 64}));
    CHECK(renderer.sprites[2].destination == (RectF{12, 13, 64, 64}));
    CHECK(renderer.sprites[3].destination == (RectF{14, 17, 64, 64}));
    CHECK_EQ(renderer.texturesCreated, 3);
}

namespace {

// An orb item animated like a room object: "glow" loops through two frames of different sizes
// and pivots, "activate" plays once and marks its end, "twinkle" plays on its "spark" channel.
void addAnimatedOrb(Game& g, std::string_view extraGame = {})
{
    g.write("Art/orb.png", test::opaquePng(64, 32));
    g.write("Art/orb.anim.json", R"({ "version": 1, "clips": {
      "glow": { "fps": 6, "loop": true, "frames": [
        { "image": "Art/orb.png", "source": [0, 0, 16, 16], "pivot": [8, 8], "hold": 1 },
        { "image": "Art/orb.png", "source": [16, 0, 32, 16], "pivot": [16, 8], "hold": 1 } ] },
      "activate": { "fps": 6, "loop": false, "events": [ { "frame": 3, "event": "activated" } ], "frames": [
        { "image": "Art/orb.png", "source": [48, 0, 16, 16], "pivot": [8, 8], "hold": 3 } ] },
      "twinkle": { "fps": 6, "loop": true, "frames": [
        { "image": "Art/orb.png", "source": [0, 16, 8, 8], "pivot": [4, 4], "hold": 2 } ] } } })");
    g.write("Items/Orb.item.json", R"({"version":1,"id":"orb","name":"Orb","script":"Items/Orb.sch",
      "animation_resources": {"main": "Art/orb.anim.json"},
      "animations": {"glow": {"resource": "main", "clip": "glow"}, "activate": {"resource": "main", "clip": "activate"},
                     "twinkle": {"resource": "main", "clip": "twinkle"}},
      "default_animation": "glow", "channels": ["spark"]})");
    g.write("Items/Orb.sch", R"(item:
	func activated():
		print("event activated")
)");
    g.write("Items/Key.item.json", R"({"version":1,"id":"key","sprite":"Art/sheet.png"})");
    g.write("UI/Panel.interface.json", R"({"version":1,"persistent":true,"id":"panel","visible":true,"position":[10,10]})");
    g.write("Game.game.json", gameWithSettings(concat(R"("interfaces":["UI/Panel.interface.json"],
        "items":["Items/Orb.item.json","Items/Key.item.json"])", extraGame)));
    g.build();
    g.newSession();
}

} // namespace

SCHUIMM_TEST(Items_AnimatedItemsPlayLikeObjects)
{
    test::FakeRenderer renderer;
    std::optional<Game> g;
    g.emplace(R"(func give():
	var orb = get_item("orb")
	add_inventory(orb)
	set_interface(orb, get_interface("panel"))
	set_position(orb, vec2(30, 20))

func measure():
	print(get_size(get_item("orb")))
	print(get_hotspot(get_item("orb")))

func activate():
	var orb = get_item("orb")
	print(get_animation(orb))
	wait(play_animation(orb, "activate"))
	print("activated " + get_animation(orb))

func activate_and_leave():
	spawn activate()
	change_room(get_room("garden"), Transition.IMMEDIATE)

func sparkle():
	var orb = get_item("orb")
	play_animation(orb, "twinkle", "spark")
	set_animation_speed(orb, 2.0, "spark")
	print(get_animation(orb, "spark") + " " + str(get_animation_speed(orb, "spark")) + " " + str(get_animation_speed(orb)))

func static_key():
	var key = get_item("key")
	wait(play_animation(key, "anything"))
	stop_animation(key)
	print("key '" + get_animation(key) + "' " + str(get_animation_speed(key)))

func unknown_animation():
	play_animation(get_item("orb"), "nope")

func unknown_channel():
	stop_animation(get_item("orb"), "face")

func hide_and_drop():
	set_visible(get_item("orb"), False)
	remove_inventory(get_item("orb"))

func pause_now():
	pause_game()
)");
    addAnimatedOrb(*g);
    ResourceCache<Image> images(*g->locator, loadImage);
    TextureCache textures(renderer, images);
    ItemInstance& orb = *g->runtime->inventory().find("orb");
    REQUIRE(orb.isAnimated());
    const auto draw = [&] {
        renderer.sprites.clear();
        REQUIRE(g->runtime->drawInterfaces(renderer, textures).has_value());
        REQUIRE(renderer.sprites.size() == 1);
        return renderer.sprites[0];
    };
    REQUIRE(g->runtime->start("give").has_value());
    g->frames(1, 0.0);
    // The first frame, its pivot on the item's position in the panel (10, 10) + (30, 20).
    Sprite drawn = draw();
    CHECK(drawn.destination == (RectF{32, 22, 16, 16}));
    CHECK(drawn.source == std::optional<RectF>(RectF{0, 0, 16, 16}));
    REQUIRE(g->runtime->start("measure").has_value());
    g->frames(1, 0.0);
    CHECK_EQ(g->joined(), std::string("vec2(16.0, 16.0)\nvec2(8.0, 8.0)\n"));
    const auto pick = [&](Vec2 point) { return g->runtime->context().entityAtScreen(point); };
    CHECK(pick({26, 30}).asReference().isNull()); // Beside the small frame.
    // A sixth of a second later the wider frame, with its own pivot: drawing, size and picking
    // follow it. Drawing twice advances nothing.
    g->frames(1, 1.0 / 6.0);
    drawn = draw();
    CHECK(drawn.destination == (RectF{24, 22, 32, 16}));
    CHECK(drawn.source == std::optional<RectF>(RectF{16, 0, 32, 16}));
    CHECK(draw().destination == drawn.destination);
    REQUIRE(g->runtime->start("measure").has_value());
    g->frames(1, 0.0);
    CHECK_EQ(g->joined(), std::string("vec2(32.0, 16.0)\nvec2(16.0, 8.0)\n"));
    CHECK(pick({26, 30}).is(script::ScriptType::Item));
    // A second channel draws above base (the latest started playback) at its own speed.
    REQUIRE(g->runtime->start("sparkle").has_value());
    g->frames(1, 0.0);
    CHECK_EQ(g->joined(), std::string("twinkle 2.0 1.0\n"));
    drawn = draw();
    CHECK(drawn.destination == (RectF{36, 26, 8, 8}));
    CHECK(drawn.source == std::optional<RectF>(RectF{0, 16, 8, 8}));
    // Static items keep their no-ops; an animated item's errors are an object's.
    REQUIRE(g->runtime->start("static_key").has_value());
    g->frames(1, 0.0);
    CHECK_EQ(g->joined(), std::string("key '' 1.0\n"));
    REQUIRE(g->runtime->start("unknown_animation").has_value());
    g->frames(1, 0.0);
    REQUIRE(g->errors.size() == 1);
    CHECK(g->errors[0].message.contains("item 'orb'"));
    CHECK(g->errors[0].message.contains("nope"));
    g->errors.clear();
    REQUIRE(g->runtime->start("unknown_channel").has_value());
    g->frames(1, 0.0);
    REQUIRE(g->errors.size() == 1);
    CHECK(g->errors[0].message.contains("no animation channel 'face'"));
    g->errors.clear();
    // Waiting for a playback, across a room change (items outlive rooms): its end event, then
    // the waiter.
    const std::uint64_t generation = orb.animation.channels().base().player.playbackGeneration();
    REQUIRE(g->runtime->start("activate_and_leave").has_value());
    g->frames(2, 0.0);
    CHECK_EQ(g->runtime->activeRoom()->resource().id, std::string("garden"));
    CHECK_EQ(orb.animation.channels().base().player.playbackGeneration(), generation + 1);
    const std::string left = g->joined(); // With the garden's own output.
    CHECK(left.starts_with("glow\n"));
    CHECK(!left.contains("activated"));
    g->frames(3, 0.2);
    const std::string done = g->joined();
    CHECK(done.contains("event activated\n"));
    CHECK(done.contains("activated activate\n"));
    // Hidden and dropped: the playback goes on regardless.
    REQUIRE(g->runtime->start("hide_and_drop").has_value());
    g->frames(1, 0.0);
    const std::uint64_t position = orb.animation.channels().channel(1).player.position();
    g->frames(1, 0.1);
    CHECK(orb.animation.channels().channel(1).player.position() != position);
    // A pauseable item freezes with the game.
    REQUIRE(g->runtime->start("pause_now").has_value());
    g->frames(1, 0.0);
    const std::uint64_t paused = orb.animation.channels().channel(1).player.position();
    g->frames(3, 0.1);
    CHECK_EQ(orb.animation.channels().channel(1).player.position(), paused);
    CHECK(g->errors.empty());
    g.reset(); // Release textures before the renderer.
}

SCHUIMM_TEST(Items_AnimatedItemResourcesAreChecked)
{
    Game g;
    addAnimatedOrb(g);
    const auto gamePath = asset("Game.game.json");
    const auto fails = [&](std::string_view item, std::string_view message) {
        g.write("Items/Orb.item.json", item);
        const auto built = compileGame(*g.locator, gamePath);
        if (built.has_value()) {
            std::fprintf(stderr, "  built: %s\n", std::string(item).c_str());
            return false;
        }
        if (!built.error().message.contains(message)) {
            std::fprintf(stderr, "  got: %s\n", built.error().message.c_str());
            return false;
        }
        return true;
    };
    const std::string_view animations = R"("animation_resources": {"main": "Art/orb.anim.json"},
      "animations": {"glow": {"resource": "main", "clip": "glow"}}, "default_animation": "glow")";
    CHECK(fails(concat(R"({"version":1,"id":"orb","sprite":"Art/orb.png",)", animations, "}"),
                "sprite: an item has either a static sprite or animations"));
    CHECK(fails(concat(R"({"version":1,"id":"orb","hotspot":[1,1],)", animations, "}"),
                "hotspot: an animated item takes its hotspot from the pivot of each animation frame"));
    CHECK(fails(R"({"version":1,"id":"orb"})", "an item needs artwork"));
    CHECK(fails(R"({"version":1,"id":"orb","animation_resources": {"main": "Art/orb.anim.json"},
      "animations": {"glow": {"resource": "main", "clip": "shine"}}, "default_animation": "glow"})",
                "animations.glow.clip: no clip 'shine'"));
    CHECK(fails(R"({"version":1,"id":"orb","animation_resources": {"main": "Art/orb.anim.json"},
      "animations": {"glow": {"resource": "main", "clip": "glow"}}, "default_animation": "dim"})",
                "default_animation: no animation 'dim'"));
    CHECK(fails(concat(R"({"version":1,"id":"orb","channels":["base"],)", animations, "}"), "channels"));
    g.write("Items/Orb.item.json", concat(R"({"version":1,"id":"orb",)", animations, "}"));
    const auto built = compileGame(*g.locator, gamePath);
    REQUIRE(built.has_value());
    const auto& orb = *(*built)->sources.items[0];
    CHECK(!orb.sprite.has_value());
    REQUIRE(orb.animations != nullptr);
    CHECK_EQ(orb.animations->defaultAnimation, std::string("glow"));
}

SCHUIMM_TEST(Runtime_PixelPerfectSnapsInterfaceDrawingAndPickingTogether)
{
    test::FakeRenderer renderer;
    Game g(R"(func arrange():
	var panel = get_interface("panel")
	var key = get_item("key")
	add_inventory(key)
	set_interface(key, panel)
	set_position(key, vec2(30.25, 0.25))
)");
    g.write("Art/tile.png", test::opaquePng(4, 4));
    g.write("Items/Key.item.json", R"({"version":1,"id":"key","name":"Key","sprite":"Art/tile.png","hotspot":[0.75,0.75]})");
    g.write("UI/Panel.interface.json", R"({"version":1,"persistent":true,"id":"panel","visible":true,"position":[10.25,20.25],
       "layers":[{"id":"trim","sprite":"Art/tile.png","position":[0,0],"pivot":[0.75,0.75],"blocks_picking":true}],
       "objects":[{"id":"under","position":[-1,-1],"hit_area":{"type":"rectangle","position":[0,0],"size":[8,8]}},
         {"id":"painted","sprite":"Art/tile.png","position":[10,0.25],"pivot":[0.75,0.75]},
         {"id":"shaped","sprite":"Art/tile.png","position":[20,0.25],"pivot":[0.75,0.75],
          "hit_area":{"type":"rectangle","position":[-0.75,-0.75],"size":[4,4]}},
         {"id":"invisible","position":[40.5,0.5],"hit_area":{"type":"rectangle","position":[0,0],"size":[4,4]}}]})");

    for (const bool pixelPerfect : {false, true}) {
        g.write("Game.game.json", gameWithSettings(concat(R"("interfaces":["UI/Panel.interface.json"],
            "items":["Items/Key.item.json"],"pixel_perfect":)", pixelPerfect ? "true" : "false")));
        g.build();
        renderer.sprites.clear();
        ResourceCache<Image> images(*g.locator, loadImage);
        TextureCache textures(renderer, images);
        g.newSession();
        REQUIRE(g.runtime->start("arrange").has_value());
        g.frames(1);
        REQUIRE(g.runtime->drawInterfaces(renderer, textures).has_value());
        REQUIRE(renderer.sprites.size() == 4);
        const float artY = pixelPerfect ? 20.0f : 19.75f;
        CHECK(renderer.sprites[0].destination == (pixelPerfect ? RectF{10, 20, 4, 4} : RectF{9.5f, 19.5f, 4, 4}));
        CHECK(renderer.sprites[1].destination == (RectF{pixelPerfect ? 20.0f : 19.5f, artY, 4, 4}));
        CHECK(renderer.sprites[2].destination == (RectF{pixelPerfect ? 30.0f : 29.5f, artY, 4, 4}));
        CHECK(renderer.sprites[3].destination == (RectF{pixelPerfect ? 40.0f : 39.75f, artY, 4, 4}));

        const auto pick = [&](Vec2 point) { return g.runtime->context().entityAtScreen(point); };
        CHECK(pick({9.75f, 20.5f}).asReference().isNull() != pixelPerfect); // Opaque trim over the object.
        CHECK(pick({19.75f, 20.5f}).asReference().isNull() == pixelPerfect); // Sprite alpha.
        CHECK(pick({29.75f, 20.5f}).asReference().isNull() == pixelPerfect); // Authored hit area with fractional pivot.
        CHECK(pick({39.875f, 20.5f}).asReference().isNull() == pixelPerfect); // Item with fractional hotspot.
        CHECK(pick({50.875f, 21.5f}).asReference().isNull() == pixelPerfect); // Artwork-free area.
        CHECK(pick({40.25f, 20.5f}).is(script::ScriptType::Item));
        g.runtime.reset(); // Release textures before the renderer.
    }
}

SCHUIMM_TEST(Runtime_InterfaceLocalPickingUsesObjectAreasAndBlockingLayers)
{
    Game g;
    g.write("UI/Picking.interface.json", R"({"version":1,"persistent":true,"id":"picking","position":[50,30],"visible":true,
        "layers":[{"id":"cover","sprite":"Art/sheet.png","position":[0,10],"blocks_picking":true}],
        "objects":[
            {"id":"behind","position":[0,0],"sprite":"Art/sheet.png"},
            {"id":"rectangle","position":[5,15],"hit_area":{"type":"rectangle","position":[0,0],"size":[10,10]}},
            {"id":"triangle","position":[20,15],"hit_area":{"type":"polygon","points":[[0,0],[15,0],[0,15]]}}
        ]})");
    const std::array paths{asset("UI/Picking.interface.json")};
    auto loaded = g.runtime->library().loadInterfaces(paths);
    REQUIRE(loaded.has_value());
    auto scene = InterfaceScene::create(std::move(loaded->front()), g.host, g.runtime->sessionOwner(), g.runtime->globals());
    REQUIRE(scene.has_value());
    CHECK((*scene)->pick({52, 32}).target.asReference() == (*scene)->object("behind")->handle());
    CHECK((*scene)->pick({52, 45}).blocked);
    CHECK((*scene)->pick({57, 47}).target.asReference() == (*scene)->object("rectangle")->handle());
    CHECK((*scene)->pick({71, 46}).target.asReference() == (*scene)->object("triangle")->handle());
    (*scene)->setVisible(false);
    CHECK((*scene)->pick({57, 47}).target.asReference().isNull());
    CHECK(!(*scene)->pick({52, 45}).blocked);
}

SCHUIMM_TEST(Interfaces_ManualScaleDrawsAndPicksAboutTheAnchor)
{
    Game g;
    g.write("UI/Scaled.interface.json", R"({"version":1,"persistent":true,"id":"scaled","position":[50,30],"visible":true,
        "objects":[
            {"id":"wide","position":[0,0],"sprite":"Art/sheet.png","pivot":[0,0],"scale":[2,0.5]},
            {"id":"plate","position":[200,15],"scale":[2,0.5],"flip_x":true,
             "hit_area":{"type":"rectangle","position":[2,0],"size":[10,10]}}
        ]})");
    const std::array paths{asset("UI/Scaled.interface.json")};
    auto loaded = g.runtime->library().loadInterfaces(paths);
    REQUIRE(loaded.has_value());
    auto scene = InterfaceScene::create(std::move(loaded->front()), g.host, g.runtime->sessionOwner(), g.runtime->globals());
    REQUIRE(scene.has_value());
    const room::RoomObject& wide = *(*scene)->object("wide");
    const auto bounds = (*scene)->artworkScreenBounds(wide);
    REQUIRE(bounds.has_value());
    CHECK(*bounds == (RectF{50, 30, 128, 32})); // 64 x 64 scaled about the anchor (the top-left).
    CHECK((*scene)->pick({170, 60}).target.asReference() == wide.handle());
    CHECK((*scene)->pick({170, 64}).target.asReference().isNull());
    // The area scales and mirrors about the anchor (250, 45): x [226, 246], y [45, 50].
    const auto plate = (*scene)->object("plate")->handle();
    CHECK((*scene)->pick({230, 49}).target.asReference() == plate);
    CHECK((*scene)->pick({230, 51}).target.asReference().isNull());
    CHECK((*scene)->pick({254, 47}).target.asReference().isNull()); // Where the unmirrored area would be.
}

SCHUIMM_TEST(Runtime_UnifiedPickingAgreesWithLayersAndOcclusion)
{
    Game g(R"(func mouse_over_changed(target: entity):
	if is_valid(target):
		print(get_name(target))
	else:
		print("empty")

func mouse_pressed(button: MouseButton, position: vec2, target: entity):
	if is_valid(target):
		print(get_name(target))
	else:
		print(position)

func probe_positions():
	print(get_name(get_entity_at(vec2(22, 12))))
	print(get_name(get_entity_at_screen(vec2(22, 12))))
	print(get_name(get_mouse_over()))

func raise_bottom():
	set_order(get_interface("bottom"), 11)

func restore_bottom():
	set_order(get_interface("bottom"), 10)

func move_top():
	set_position(get_interface("top"), vec2(40, 30))

func enable_modal():
	var scene = get_interface("top")
	set_modal(scene, True)
	set_name(get_object("mug"), "Renamed room mug")

func hide_top():
	set_visible(get_interface("top"), False)
)");
    g.write("Game.game.json", gameWithSettings(R"("interfaces":["UI/Bottom.interface.json","UI/Top.interface.json"])"));
    const auto png = test::testAssetLocator().readBytes(asset("Images/rgba_4x2.png"));
    REQUIRE(png.has_value());
    g.write("Art/coverage.png", *png);
    g.write("UI/Bottom.interface.json", R"({"version":1,"persistent":true,"id":"bottom","visible":true,"order":10,
      "objects":[{"id":"bottom_target","name":"Bottom","position":[0,0],
                  "hit_area":{"type":"rectangle","position":[0,0],"size":[120,90]}}]})");
    g.write("UI/Top.interface.json", R"({"version":1,"persistent":true,"id":"top","visible":true,"order":10,"position":[20,10],
      "objects":[{"id":"top_target","name":"Top","position":[0,0],
                  "hit_area":{"type":"rectangle","position":[0,0],"size":[8,8]}}],
      "layers":[{"id":"cover","sprite":"Art/coverage.png","position":[0,10],"blocks_picking":true},
               {"id":"window","sprite":"Art/coverage.png","position":[10,10]}]})");
    g.write("Rooms/Kitchen.room.json", R"({"version":1,"id":"kitchen","size":{"width":200,"height":150},
      "script":"Rooms/Kitchen.sch","objects":[
       {"id":"mug","name":"Room mug","position":[0,0],"hit_area":{"type":"rectangle","position":[0,0],"size":[200,150]}},
       {"id":"oven","position":[0,0]}]})");
    g.build();
    g.newSession();
    g.enter("Rooms/Kitchen.room.json");
    auto& runtime = *g.runtime;
    runtime.configureInput({200, 150}, {400, 300}, {.virtualResolution = {200, 150}}, true, false);
    const auto pickName = [&](Vec2 point) -> std::string {
        const auto hit = runtime.context().resolve(runtime.context().entityAtScreen(point));
        return hit && hit->object != nullptr ? hit->object->name() : "";
    };
    CHECK_EQ(pickName({22, 12}), std::string("Top"));
    CHECK(pickName({20.5f, 20.5f}).empty());             // Opaque blocking layer.
    CHECK_EQ(pickName({22.5f, 20.5f}), std::string("Bottom")); // Transparent pixel in the same layer.
    CHECK_EQ(pickName({30.5f, 20.5f}), std::string("Bottom")); // Opaque pixel in a click-through layer.
    CHECK_EQ(pickName({150, 22}), std::string("Room mug"));
    runtime.collectInput(MouseMovedEvent{{22, 12}});
    g.frames();
    CHECK_EQ(g.joined(), std::string("Top\n"));
    REQUIRE(runtime.start("probe_positions").has_value());
    g.frames(2);
    CHECK_EQ(g.joined(), std::string("Room mug\nTop\nTop\n"));
    runtime.collectInput(MouseButtonEvent{MouseButton::Left, true, {20.5f, 20.5f}});
    g.frames();
    CHECK_EQ(g.joined(), std::string("vec2(20.5, 20.5)\nempty\n"));
    runtime.collectInput(MouseButtonEvent{MouseButton::Left, false, {22, 12}});
    g.frames();
    CHECK_EQ(g.joined(), std::string("Top\n"));

    REQUIRE(runtime.start("raise_bottom").has_value());
    g.frames(3);
    CHECK_EQ(g.joined(), std::string("Bottom\n"));
    REQUIRE(runtime.start("restore_bottom").has_value());
    g.frames(3);
    CHECK_EQ(g.joined(), std::string("Top\n"));
    REQUIRE(runtime.start("move_top").has_value());
    g.frames(3);
    CHECK_EQ(g.joined(), std::string("Bottom\n"));
    CHECK_EQ(pickName({42, 32}), std::string("Top"));
    REQUIRE(runtime.start("enable_modal").has_value());
    g.frames(3);
    CHECK_EQ(g.joined(), std::string("empty\n"));
    CHECK(pickName({150, 22}).empty()); // Empty modal space blocks the room too.
    CHECK_EQ(pickName({42, 32}), std::string("Top"));
    REQUIRE(runtime.start("hide_top").has_value());
    g.frames(3);
    CHECK_EQ(g.joined(), std::string("Bottom\n"));
    CHECK_EQ(pickName({150, 22}), std::string("Renamed room mug"));
    runtime.leaveRoom();
    runtime.collectInput(MouseButtonEvent{MouseButton::Left, true, {22, 12}});
    g.frames(3);
    CHECK_EQ(g.joined(), std::string("Bottom\n")); // The button is delivered without an active room.
}

SCHUIMM_TEST(Runtime_MouseButtonsCaptureTargetsBeforeTheSceneChanges)
{
    Camera2D camera({200, 100});
    camera.setPosition({100, 90});
    camera.setZoom(2.0f);
    Game g(R"(var old_mug: object
var panel_button: object

func remember():
	old_mug = get_object("mug")
	panel_button = get_interface_object(get_interface("panel"), "panel_mug")

func hide_panel():
	set_visible(get_interface("panel"), False)

func mouse_pressed(button: MouseButton, position: vec2, target: entity):
	print("press")
	print(position)
	print(target == old_mug)
	print(is_valid(target))
	print(target == get_object("mug"))
	wait(0.25)
	print(position)
	print(target == old_mug)

func mouse_released(button: MouseButton, position: vec2, target: entity):
	print("release")
	print(position)
	print(target == panel_button)
	print(is_valid(target))
	print(is_valid(get_mouse_over()))
)", &camera);
    g.write("Game.game.json", gameWithSettings(R"("interfaces":["UI/Panel.interface.json"])"));
    g.write("UI/Panel.interface.json", R"({"version":1,"persistent":true,"id":"panel","visible":true,"position":[118,48],
      "objects":[{"id":"panel_mug","position":[0,0],
                  "hit_area":{"type":"rectangle","position":[0,0],"size":[5,5]}}]})");
    g.write("Rooms/Kitchen.room.json", R"({"version":1,"id":"kitchen","size":{"width":400,"height":300},
      "script":"Rooms/Kitchen.sch","objects":[
       {"id":"mug","position":[100,90],"hit_area":{"type":"rectangle","position":[-4,-4],"size":[8,8]}},
       {"id":"oven","position":[0,0]}]})");
    g.build();
    g.newSession(&camera);
    g.enter("Rooms/Kitchen.room.json");
    camera.setZoom(2.0f); // Entering a room resets the camera; this test looks from here.
    camera.setPosition({100, 90});
    auto& runtime = *g.runtime;
    runtime.configureInput({300, 300}, {600, 600}, {.virtualResolution = {200, 100}}, true, false);
    REQUIRE(runtime.start("remember").has_value());
    g.frames();
    runtime.collectInput(MouseButtonEvent{MouseButton::Left, true, {150, 150}});
    camera.setPosition({130, 80});
    runtime.collectInput(MouseButtonEvent{MouseButton::Left, false, {180, 150}});
    camera.setPosition({160, 105});
    g.enter("Rooms/Kitchen.room.json");
    runtime.collectInput(MouseMovedEvent{{0, 10}}); // Letterboxed, without altering the earlier events.
    REQUIRE(runtime.start("hide_panel").has_value());
    g.frames(1, 0.0);
    CHECK_EQ(g.joined(), std::string("press\nvec2(100.0, 90.0)\nTrue\nFalse\nFalse\n"
                                     "release\nvec2(140.0, 80.0)\nTrue\nTrue\nFalse\n"));
    g.frames(1, 0.5);
    CHECK_EQ(g.joined(), std::string("vec2(100.0, 90.0)\nTrue\n"));
}

SCHUIMM_TEST(Runtime_ItemsDrawPickAndUseTheirOwnCursorArtwork)
{
    test::MockWindow window;
    test::FakeRenderer renderer;
    Game g(R"(
func place_item():
	var tool = get_item("key")
	set_interface(tool, get_interface("panel"))
	set_position(tool, vec2(10, 10))
	print(get_interface(tool) == get_interface("panel"))
	print(get_screen_size())
	print(get_screen_width())
	print(get_screen_height())
	print(get_width(tool))
	print(get_height(tool))
	print(get_hotspot(tool))
	print(get_size(get_actor("cook")))
	print(get_hotspot(get_actor("cook")))
	print(get_size(get_object("mug")))
	print(get_animation(tool) == "")
	pause_animation(tool)
	resume_animation(tool)
	stop_animation(tool)
	set_animation_speed(tool, 2.0)
	set_animation_speed(tool, 0.5, "any")
	print(get_animation_speed(tool, "any"))
	wait(play_animation(tool, "any"))
	print("wait finished")

func acquire():
	add_inventory(get_item("key"))

func select_item():
	var tool = get_item("key")
	set_cursor(tool)
	set_visible(tool, False)
	set_interactive(tool, False)
	remove_inventory(tool)
	print(get_cursor() == "")
	print(get_cursor_item() == tool)
	print(get_position(tool))

func restore_item():
	var tool = get_item("key")
	add_inventory(tool)
	set_visible(tool, True)
	set_interactive(tool, True)
	print(get_position(tool))

func move_item():
	set_interface(get_item("key"), get_interface("other"))

func detach_item():
	set_interface(get_item("key"), None)
	print(get_interface(get_item("key")) == None)
	var named_cursor = "plain"
	set_cursor(named_cursor)
	print(get_cursor_item() == None)
	print(get_cursor())

func mouse_pressed(button: MouseButton, position: vec2, target: entity):
	if is_valid(as_item(target)):
		print(get_name(target))
)");
    g.write("Game.game.json", gameWithSettings(R"(
      "items":["Items/Key.item.json"],
      "interfaces":["UI/Panel.interface.json","UI/Other.interface.json"],
      "cursors":[{"id":"plain","image":"Art/plain.png","hotspot":[0,0]}],"default_cursor":"plain","pixel_perfect":true)"));
    const auto png = test::testAssetLocator().readBytes(asset("Images/rgba_4x2.png"));
    REQUIRE(png.has_value());
    g.write("Art/key.png", *png);
    g.write("Art/plain.png", test::opaquePng(2, 2));
    g.write("Items/Key.item.json", R"({"version":1,"id":"key","name":"Brass key","sprite":"Art/key.png","hotspot":[1,1]})");
    g.write("UI/Panel.interface.json", R"({"version":1,"persistent":true,"id":"panel","position":[20,15],"visible":true,
        "objects":[{"id":"under","position":[0,0],"hit_area":{"type":"rectangle","position":[0,0],"size":[60,60]}}]})");
    g.write("UI/Other.interface.json", R"({"version":1,"persistent":true,"id":"other","position":[100,50],"visible":true})");
    g.build();
    g.newSession();
    g.enter("Rooms/Kitchen.room.json");
    auto& runtime = *g.runtime;
    ResourceCache<Image> images(*g.locator, loadImage);
    TextureCache textures(renderer, images);
    window.windowSize = {200, 150};
    window.pixelSize = {400, 300};
    window.pointer = Vec2{40.4f, 30.6f};
    REQUIRE(runtime.attachCursorDisplay(window, textures, {.virtualResolution = {200, 150}}).has_value());
    const auto run = [&](std::string_view name) { REQUIRE(runtime.start(name).has_value()); g.frames(); };
    run("place_item");
    CHECK_EQ(g.joined(), std::string("True\nvec2(200.0, 150.0)\n200\n150\n4\n2\nvec2(1.0, 1.0)\n"
                                     "vec2(16.0, 32.0)\nvec2(8.0, 32.0)\nvec2(0.0, 0.0)\nTrue\n1.0\nwait finished\n"));
    REQUIRE(runtime.drawInterfaces(renderer, textures).has_value());
    CHECK(renderer.sprites.empty());
    CHECK_EQ(renderer.texturesCreated, 1);
    const auto pick = [&](Vec2 point) { return runtime.context().entityAtScreen(point); };
    CHECK(pick({29.5f, 24.5f}).is(script::ScriptType::Object));

    run("acquire");
    REQUIRE(runtime.drawInterfaces(renderer, textures).has_value());
    REQUIRE(renderer.sprites.size() == 1);
    CHECK(renderer.sprites[0].destination == (RectF{29, 24, 4, 2}));
    CHECK_EQ(renderer.texturesCreated, 2);
    CHECK(pick({29.5f, 24.5f}).is(script::ScriptType::Item));
    CHECK(pick({31.5f, 24.5f}).is(script::ScriptType::Object)); // Transparent item pixel.
    runtime.collectInput(MouseButtonEvent{MouseButton::Left, true, {29.5f, 24.5f}});
    g.frames();
    CHECK_EQ(g.joined(), std::string("Brass key\n"));

    run("select_item");
    CHECK_EQ(g.joined(), std::string("True\nTrue\nvec2(10.0, 10.0)\n"));
    runtime.collectInput(MouseMovedEvent{{40.4f, 30.6f}});
    renderer.sprites.clear();
    REQUIRE(runtime.drawInterfaces(renderer, textures).has_value());
    CHECK(renderer.sprites.empty());
    runtime.drawCursor(renderer);
    REQUIRE(renderer.sprites.size() == 1);
    CHECK(renderer.sprites[0].destination == (RectF{39, 30, 4, 2}));
    CHECK_EQ(renderer.texturesCreated, 2);
    CHECK(pick({40.5f, 30.5f}).is(script::ScriptType::Object)); // Cursor artwork has no hit area.

    run("restore_item");
    CHECK_EQ(g.joined(), std::string("vec2(10.0, 10.0)\n"));
    CHECK(pick({29.5f, 24.5f}).is(script::ScriptType::Item));
    renderer.sprites.clear();
    REQUIRE(runtime.drawInterfaces(renderer, textures).has_value());
    runtime.drawCursor(renderer);
    REQUIRE(renderer.sprites.size() == 2);
    CHECK(renderer.sprites[0].texture == renderer.sprites[1].texture);

    run("move_item");
    CHECK(pick({29.5f, 24.5f}).is(script::ScriptType::Object));
    CHECK(pick({109.5f, 59.5f}).is(script::ScriptType::Item));
    run("detach_item");
    CHECK_EQ(g.joined(), std::string("True\nTrue\nplain\n"));
    CHECK(pick({109.5f, 59.5f}).asReference().isNull());
}

SCHUIMM_TEST(Items_ManualScaleDrawsPicksAndShowsTheCursorAboutTheHotspot)
{
    test::MockWindow window;
    test::FakeRenderer renderer;
    Game g(R"(
func place_item():
	var tool = get_item("key")
	set_interface(tool, get_interface("panel"))
	set_position(tool, vec2(10, 10))
	add_inventory(tool)
	print(get_scale(tool))
	print(get_effective_scale(tool))
	print(get_size(tool))
	print(get_hotspot(tool))

func uniform():
	set_scale(get_item("key"), 0.5)
	print(get_scale(get_item("key")))

func stretch():
	set_scale(get_item("key"), vec2(2, 3))

func select_item():
	var tool = get_item("key")
	set_cursor(tool)
	remove_inventory(tool)
)");
    g.write("Game.game.json", gameWithSettings(R"(
      "items":["Items/Key.item.json"], "interfaces":["UI/Panel.interface.json"], "pixel_perfect":true)"));
    const auto png = test::testAssetLocator().readBytes(asset("Images/rgba_4x2.png"));
    REQUIRE(png.has_value());
    g.write("Art/key.png", *png);
    g.write("Items/Key.item.json", R"({"version":1,"id":"key","sprite":"Art/key.png","hotspot":[1,1],"scale":[2,3]})");
    g.write("UI/Panel.interface.json", R"({"version":1,"persistent":true,"id":"panel","position":[20,15],"visible":true,
        "objects":[{"id":"under","position":[0,0],"hit_area":{"type":"rectangle","position":[0,0],"size":[60,60]}}]})");
    g.build();
    g.newSession();
    g.enter("Rooms/Kitchen.room.json");
    auto& runtime = *g.runtime;
    ResourceCache<Image> images(*g.locator, loadImage);
    TextureCache textures(renderer, images);
    window.windowSize = {200, 150};
    window.pixelSize = {400, 300};
    window.pointer = Vec2{40.4f, 30.6f};
    REQUIRE(runtime.attachCursorDisplay(window, textures, {.virtualResolution = {200, 150}}).has_value());
    const auto run = [&](std::string_view name) { REQUIRE(runtime.start(name).has_value()); g.frames(); };
    run("place_item");
    // The authored scale; the size and hotspot stay those of the artwork.
    CHECK_EQ(g.joined(), std::string("vec2(2.0, 3.0)\nvec2(2.0, 3.0)\nvec2(4.0, 2.0)\nvec2(1.0, 1.0)\n"));
    REQUIRE(runtime.drawInterfaces(renderer, textures).has_value());
    REQUIRE(renderer.sprites.size() == 1);
    // At (30, 25) on the screen, scaled about the hotspot (1, 1).
    CHECK(renderer.sprites[0].destination == (RectF{28, 22, 8, 6}));
    const auto pick = [&](Vec2 point) { return runtime.context().entityAtScreen(point); };
    CHECK(pick({29.0f, 23.0f}).is(script::ScriptType::Item));
    CHECK(pick({33.0f, 23.0f}).is(script::ScriptType::Object)); // Transparent pixel 2, twice as wide.
    CHECK(pick({36.5f, 23.0f}).is(script::ScriptType::Object)); // Beyond the scaled sprite.
    run("uniform");
    CHECK_EQ(g.joined(), std::string("vec2(0.5, 0.5)\n"));
    renderer.sprites.clear();
    REQUIRE(runtime.drawInterfaces(renderer, textures).has_value());
    REQUIRE(renderer.sprites.size() == 1);
    CHECK(renderer.sprites[0].destination == (RectF{30, 25, 2, 1})); // (29.5, 24.5), pixel snapped.
    run("stretch");
    run("select_item");
    runtime.collectInput(MouseMovedEvent{{40.4f, 30.6f}});
    renderer.sprites.clear();
    runtime.drawCursor(renderer);
    REQUIRE(renderer.sprites.size() == 1);
    // The cursor item: its hotspot on the (snapped) pointer at (40, 31), scaled about it.
    CHECK(renderer.sprites[0].destination == (RectF{38, 28, 8, 6}));
}

SCHUIMM_TEST(Items_ScaleResourceFormsAreChecked)
{
    for (const char* bad : {"0", "[1]", "[1, -2]", "[1, 1001]", "\"big\""}) {
        Game g;
        g.write("Game.game.json", gameWithSettings(R"("items":["Items/Key.item.json"])"));
        g.write("Items/Key.item.json", concat(R"({"version":1,"id":"key","sprite":"Art/sheet.png","scale":)", bad, "}"));
        const auto built = compileGame(*g.locator, asset("Game.game.json"));
        if (built.has_value()) {
            SCHUIMM_TEST_FAIL_(concat("item scale ", bad, " was accepted"), false);
            continue;
        }
        CHECK(built.error().message.contains("Key.item.json"));
        CHECK(built.error().message.contains("scale"));
    }
}

SCHUIMM_TEST(Runtime_InventoryChangesCoalesceAndUseTheNextSchedulerUpdate)
{
    Game g(R"(var notifications: int = 0

func inventory_changed():
	notifications += 1
	print(get_name(get_inventory_item(0)))
	if notifications == 1:
		set_name(get_inventory_item(0), "Updated key")

func acquire():
	var key = get_item("key")
	add_inventory(key)
	add_inventory(key)
	add_inventory(get_item("rope"))

func no_changes():
	var key = get_item("key")
	set_name(key, "Updated key")
	set_position(key, vec2(100, 100))
	set_visible(key, False)
	set_interactive(key, False)
	set_inventory(get_inventory())

func reorder():
	set_inventory([get_item("rope"), get_item("key")])

func remove_key():
	remove_inventory(get_item("key"))
	remove_inventory(get_item("key"))
	set_name(get_item("key"), "Unpossessed")
)");
    g.write("Game.game.json", gameWithSettings(R"("items":["Items/Key.item.json","Items/Rope.item.json"])"));
    g.write("Items/Key.item.json", R"({"version":1,"id":"key","sprite":"Art/sheet.png"})");
    g.write("Items/Rope.item.json", R"({"version":1,"id":"rope","sprite":"Art/sheet.png"})");
    g.build();
    g.newSession();
    REQUIRE(g.runtime->start("acquire").has_value());
    g.frames();
    CHECK_EQ(g.global("notifications"), 0);
    CHECK(g.joined().empty());
    g.frames();
    CHECK_EQ(g.joined(), std::string("key\n"));
    CHECK_EQ(g.global("notifications"), 1);
    g.frames();
    CHECK_EQ(g.joined(), std::string("Updated key\n"));
    REQUIRE(g.runtime->start("no_changes").has_value());
    g.frames(3);
    CHECK(g.joined().empty());
    CHECK_EQ(g.global("notifications"), 2);
    REQUIRE(g.runtime->start("reorder").has_value());
    g.frames(3);
    CHECK_EQ(g.joined(), std::string("rope\n"));
    REQUIRE(g.runtime->start("remove_key").has_value());
    g.frames(3);
    CHECK_EQ(g.joined(), std::string("rope\n"));
    CHECK_EQ(g.global("notifications"), 4);
}

SCHUIMM_TEST(Runtime_TypedEventsCaptureArgumentsAcrossApproaches)
{
    Game g(R"(var chosen: item
var payload = [1]
var shared_payload: array[int]
var evaluations: int = 0

func choose() -> item:
	evaluations += 1
	return chosen

func approach():
	chosen = get_item("key")
	shared_payload = payload
	print(interact(get_actor("cook"), get_object("oven"), "receive", choose(), payload, 3, Verb.LOOK))

func change_selection():
	chosen = get_item("rope")
	payload = [99]
	append(shared_payload, 2)

func persistent_targets():
	var cook = get_actor("cook")
	var target = get_item("key")
	var scene = get_interface("panel")
	var button = get_interface_object(scene, "button")
	walk_to_entity(cook, target)
	walk_to_entity(cook, button)
	print(interact(cook, target, "use_on", get_object("oven")))
	print(interact(cook, button, "click", target))
	print(trigger_event(scene, "notice", 9))
	print(trigger_event(scene, "missing", target, True))

func reject_downcast():
	var target: entity = get_item("key")
	var oven = get_object("oven")
	print(has_event(oven, "receive"))
	trigger_event(oven, "receive", target, [2], 3, Verb.LOOK)

func reject_array():
	interact(get_actor("cook"), get_object("oven"), "receive", get_item("key"), [2.5], 3, Verb.LOOK)
)");
    g.write("Game.game.json", gameWithSettings(R"(
        "items":["Items/Key.item.json","Items/Rope.item.json"],"interfaces":["UI/Panel.interface.json"])"));
    g.write("Items/Key.item.json", R"({"version":1,"id":"key","sprite":"Art/sheet.png","script":"Items/Key.sch"})");
    g.write("Items/Rope.item.json", R"({"version":1,"id":"rope","sprite":"Art/sheet.png"})");
    g.write("Items/Key.sch", R"(item:
	func use_on(other: entity):
		print(get_name(other))
		print(is_interacting(get_actor("cook")))
)");
    g.write("UI/Panel.interface.json", R"({"version":1,"persistent":true,"id":"panel","script":"UI/Panel.sch",
               "objects":[{"id":"button","position":[0,0]}]})");
    g.write("UI/Panel.sch", R"(interface:
	func notice(value: float):
		print(value)

object button:
	func click(tool: item):
		print(get_name(tool))
)");
    g.write("Rooms/Kitchen.sch", concat(kitchenScript, R"(

	func receive(tool: item, values: array[int], amount: float, verb: Verb):
		print(get_name(tool))
		print(values)
		print(amount)
		print(verb)
)"));
    g.build();
    g.newSession();
    enterApproachRoom(g);
    REQUIRE(g.runtime->start("approach").has_value());
    g.frames(1, 0.0);
    auto* actor = g.runtime->activeRoom()->actor("cook");
    REQUIRE(actor != nullptr);
    CHECK(actor->isWalking());
    REQUIRE(g.runtime->start("change_selection").has_value());
    g.frames(1, 0.0);
    g.frames(1, 4.0);
    g.frames(4, 0.0);
    CHECK_EQ(g.joined(), std::string("key\n[1, 2]\n3.0\nVerb.LOOK\nTrue\n"));
    CHECK_EQ(g.global("evaluations"), 1);

    const auto position = actor->position();
    const auto direction = actor->facing();
    const auto request = actor->movement().request;
    REQUIRE(g.runtime->start("persistent_targets").has_value());
    g.frames(12, 0.0);
    CHECK_EQ(g.joined(), std::string("oven\nTrue\nTrue\nkey\nTrue\n9.0\nTrue\nFalse\n"));
    CHECK(actor->position() == position);
    CHECK(actor->facing() == direction);
    CHECK_EQ(actor->movement().request, request);

    REQUIRE(g.runtime->start("reject_downcast").has_value());
    g.frames();
    REQUIRE(g.errors.size() == 1);
    CHECK(g.errors[0].message.contains("argument 1 expects item, got entity"));
    CHECK(g.output == std::vector<std::string>{"True"});
    g.errors.clear();
    g.output.clear();
    REQUIRE(g.runtime->start("reject_array").has_value());
    g.frames();
    REQUIRE(g.errors.size() == 1);
    CHECK(g.errors[0].message.contains("argument 2 expects array[int], got array[float]"));
    CHECK_EQ(actor->movement().request, request);
}

// --- Authored identifiers (Language.md, "Authored identifiers") -------------------------------

namespace {

// A game with an item and an interface besides the kitchen and the garden.
void addPersistentEntities(Game& g)
{
    g.write("Items/Cup.item.json", R"({"version":1,"id":"cup","sprite":"Art/sheet.png"})");
    g.write("UI/Panel.interface.json",
            R"({"version":1,"persistent":true,"id":"panel","objects":[{"id":"panel_button","position":[1,2],"sprite":"Art/sheet.png"}]})");
    g.write("Game.game.json", gameWithSettings(R"("items": ["Items/Cup.item.json"], "interfaces": ["UI/Panel.interface.json"])"));
}

std::vector<std::pair<std::string, script::ScriptType>> identitiesOf(const GameSources& sources)
{
    std::vector<std::pair<std::string, script::ScriptType>> out;
    for (const script::ExternalSymbol& symbol : sources.identities) out.emplace_back(symbol.name, symbol.type);
    return out;
}

} // namespace

SCHUIMM_TEST(Runtime_TheBuildDeclaresEveryAuthoredIdentityOnce)
{
    Game g;
    addPersistentEntities(g);
    auto sources = discoverGameSources(*g.locator, asset("Game.game.json"));
    REQUIRE(sources.has_value());
    using script::ScriptType;
    // The cook is placed in the kitchen and in the garden: one identity.
    using Identities = std::vector<std::pair<std::string, ScriptType>>;
    const Identities expected = {
                                        {"kitchen", ScriptType::Room},
                                        {"garden", ScriptType::Room},
                                        {"cook", ScriptType::Actor},
                                        {"cook_2", ScriptType::Actor},
                                        {"mug", ScriptType::Object},
                                        {"oven", ScriptType::Object},
                                        {"cup", ScriptType::Item},
                                        {"panel", ScriptType::Interface},
                                        {"panel_button", ScriptType::Object},
                                    };
    CHECK(identitiesOf(*sources) == expected);
    CHECK_EQ(sources->identities[0].origin, std::string("room 'kitchen' (Rooms/Kitchen.room.json)"));
    CHECK_EQ(sources->identities[2].origin, std::string("actor 'cook' (Rooms/Kitchen.room.json)"));
    CHECK_EQ(sources->identities[8].origin, std::string("interface object 'panel_button' (UI/Panel.interface.json)"));
}

// --- Rooms as authored identities, startup and interaction queries (Adventure.md) -------------

SCHUIMM_TEST(Rooms_AreAuthoredIdentitiesWhetherOrNotEntered)
{
    Game g;
    g.write("Scripts/Interface.sch", concat(interfaceScript, R"(
var saved: room

func rooms():
	print(kitchen == get_room("kitchen"))
	print(kitchen != garden)
	print(is_valid(garden))
	print(get_room("now" + "here") == None)
	print(is_valid(get_room("now" + "here")))
	saved = garden

func where():
	print(str(get_current_room() == kitchen) + " " + str(get_current_room() == garden) + " " + str(get_current_room() == None))
	print(str(get_previous_room() == kitchen) + " " + str(get_previous_room() == garden) + " " + str(get_previous_room() == None))
	print(is_transitioning())
)"));
    g.build();
    g.newSession();
    const auto run = [&](std::string_view f) {
        REQUIRE(g.runtime->start(f).has_value());
        g.frames(1, 0.0);
        return g.joined();
    };
    // Without a room: the rooms are all there, none is current.
    CHECK_EQ(run("rooms"), std::string("True\nTrue\nTrue\nTrue\nFalse\n"));
    CHECK_EQ(run("where"), std::string("False False True\nFalse False True\nFalse\n"));
    g.enter("Rooms/Kitchen.room.json");
    CHECK_EQ(run("where"), std::string("True False False\nFalse False True\nFalse\n"));
    g.enter("Rooms/Garden.room.json");
    CHECK_EQ(run("where"), std::string("False True False\nTrue False False\nFalse\n"));
    // Re-entering the same room: it is its own previous room.
    g.enter("Rooms/Garden.room.json");
    CHECK_EQ(run("where"), std::string("False True False\nFalse True False\nFalse\n"));
    // A room reference of an earlier session resolves to nothing in a new one.
    const script::Value saved = *g.runtime->globals()->find("saved");
    REQUIRE(g.runtime->context().findRoom(saved.asReference()) != nullptr);
    g.newSession();
    CHECK(g.runtime->context().findRoom(saved.asReference()) == nullptr);
    CHECK(g.runtime->context().findRoom("garden") != nullptr);
}

SCHUIMM_TEST(Rooms_TheBuildChecksRoomIdsAndLifecycleSignatures)
{
    Game g;
    const auto diagnostics = [&]() -> std::string {
        auto built = compileGame(*g.locator, asset("Game.game.json"));
        if (!built) return built.error().message;
        return (*built)->result.success ? std::string("success") : script::formatDiagnostics((*built)->result);
    };
    // A room id is a game-wide identity: an object may not share it.
    std::string kitchen(kitchenRoom);
    kitchen.replace(kitchen.find(R"("id": "mug")"), 11, R"("id": "garden")");
    g.write("Rooms/Kitchen.room.json", kitchen);
    CHECK(diagnostics().contains("object 'garden' (Rooms/Kitchen.room.json) has the same id as room 'garden'"));
    g.write("Rooms/Kitchen.room.json", kitchenRoom);
    // Unknown literal rooms, and lifecycle functions with the wrong signature.
    g.write("Scripts/Interface.sch", concat(interfaceScript, R"(
func start_game(level: int):
	var r = get_room("nowhere")
	var k = get_room("kitchen")

func entries():
	change_room(kitchen, "mug")
	change_room(kitchen, "sink")
	change_room(get_room("kitchen"), "drawer")
)"));
    g.write("Rooms/Garden.sch", "room:\n\tfunc init(x: int):\n\t\tpass\n\n\tfunc exit() -> int:\n\t\treturn 1\n");
    const std::string text = diagnostics();
    CHECK(text.contains("Unknown room 'nowhere' in game 'kitchen_game'."));
    CHECK(!text.contains("Unknown room 'kitchen'"));
    CHECK(text.contains("Invalid start_game signature."));
    CHECK(text.contains("The room 'kitchen' has no object 'sink' to enter by."));
    CHECK(text.contains("The room 'kitchen' has no object 'drawer' to enter by."));
    CHECK(!text.contains("'mug' to enter by"));
    CHECK(text.contains("The room handler 'init' must take no arguments and return nothing."));
    CHECK(text.contains("The room handler 'exit' must take no arguments and return nothing."));
}

SCHUIMM_TEST(Rooms_StartGameRunsOnceWithoutARoom)
{
    Game g;
    g.build();
    g.newSession();
    // A game without start_game() is valid.
    auto none = g.runtime->startGame();
    REQUIRE(none.has_value());
    CHECK(!*none);
    g.write("Scripts/Interface.sch", concat(interfaceScript, R"(
var starts: int = 0

func start_game():
	starts += 1
	print("menu " + str(starts) + " " + str(get_current_room() == None))
	wait(0.5)
	print("intro done")
)"));
    g.build();
    g.newSession();
    auto started = g.runtime->startGame();
    REQUIRE(started.has_value());
    CHECK(*started);
    auto again = g.runtime->startGame();
    REQUIRE(again.has_value());
    g.frames(1, 0.0);
    CHECK_EQ(g.joined(), std::string("menu 1 True\n"));
    g.frames(6, 0.1);
    CHECK_EQ(g.joined(), std::string("intro done\n"));
    CHECK(g.runtime->activeRoom() == nullptr);
}

// start_game()'s failure stops the session also when it fails after suspending: its coroutine
// record is released at the end of the update it fails in, before the runtime looks.
SCHUIMM_TEST(Rooms_AFailingStartGameStopsTheSession)
{
    for (const bool suspendFirst : {true, false}) {
        Game g;
        g.write("Scripts/Interface.sch", concat(interfaceScript, suspendFirst ? R"(
var zero: int = 0

func start_game():
	print("starting")
	wait(0.2)
	print(str(1 / zero))
	print("never")
)"
                                                                              : R"(
var zero: int = 0

func start_game():
	print(str(1 / zero))
)"));
        g.build();
        g.newSession();
        auto started = g.runtime->startGame();
        REQUIRE(started.has_value());
        g.frames(10, 0.1);
        REQUIRE(g.runtime->failure().has_value());
        CHECK(g.runtime->failure()->contains("start_game() failed"));
        CHECK(g.runtime->failure()->contains("zero"));
        CHECK(!g.joined().contains("never"));
    }
}

SCHUIMM_TEST(Rooms_InteractionPositionsAndDirectionsCanBeQueried)
{
    Game g;
    std::string kitchen(kitchenRoom);
    const std::string mug = R"({ "id": "mug", "position": [50, 50] })";
    kitchen.replace(kitchen.find(mug), mug.size(),
                    R"({ "id": "mug", "position": [50, 50], "interaction": { "offset": [10, 20], "direction": "west" } },
                       { "id": "door", "position": [80, 60], "interaction": { "offset": [0, 15] } },
                       { "id": "rug", "position": [90, 90], "interaction": { "direction": "north" } })");
    g.write("Rooms/Kitchen.room.json", kitchen);
    std::string cook(cookActor);
    cook.replace(cook.size() - 1, 1, R"(, "interaction": { "south": { "offset": [0, 30], "direction": "north" } } })");
    g.write("Actors/Cook.actor.json", cook);
    g.write("Scripts/Interface.sch", concat(interfaceScript, R"(
func show(target: entity):
	var text = ""
	if has_interaction_position(target):
		text += str(get_interaction_position(target).x) + "," + str(get_interaction_position(target).y)
	else:
		text += "no position"
	if has_interaction_direction(target):
		text += " " + str(get_interaction_direction(target) == Direction.WEST) + " " + str(get_interaction_direction(target) == Direction.NORTH)
	else:
		text += " no direction"
	print(text)

func queries():
	show(mug)
	show(door)
	show(rug)
	show(oven)
	show(cook)

func turn():
	set_direction(cook, Direction.EAST)
	show(cook)

func absent():
	print(get_interaction_direction(door))
)"));
    g.build();
    g.newSession();
    g.enter("Rooms/Kitchen.room.json");
    REQUIRE(g.runtime->start("queries").has_value());
    g.frames(1, 0.0);
    CHECK_EQ(g.joined(), std::string("60.0,70.0 True False\n80.0,75.0 no direction\nno position False True\n"
                                     "no position no direction\n100.0,130.0 False True\n"));
    // An actor's interaction comes from its current facing, without a fallback.
    REQUIRE(g.runtime->start("turn").has_value());
    g.frames(1, 0.0);
    CHECK_EQ(g.joined(), std::string("no position no direction\n"));
    REQUIRE(g.runtime->start("absent").has_value());
    g.frames(1, 0.0);
    CHECK(g.joined().contains("the entity has no interaction direction"));
}

// --- Room transitions (Adventure.md, "Room transitions") -----------------------------------------

namespace {

// The kitchen game with lifecycle handlers that report what runs, a garden with entry objects,
// and global functions that change rooms.
void addTransitions(Game& g, std::string_view kitchenExtra = {}, std::string_view gardenExtra = {})
{
    g.write("Rooms/Kitchen.sch", concat(R"(room:
	var visits: int = 0

	func init():
		visits += 1
		print("kitchen init " + str(visits) + " entry " + str(get_entry_point() != None))

	func ready():
		print("kitchen ready")

	func exit():
		print("kitchen exit")
		wait(0.3)
		print("kitchen exit done")

object mug:
	func use():
		change_room(garden)
		print("never: the mug's room is gone")
)", kitchenExtra));
    g.write("Rooms/Garden.room.json", R"({ "version": 1, "id": "garden", "size": { "width": 400, "height": 300 },
  "script": "Rooms/Garden.sch",
  "objects": [ { "id": "gate", "position": [380, 150], "interaction": { "offset": [-30, 10], "direction": "west" } },
               { "id": "path", "position": [200, 290] } ],
  "actors": [ { "id": "cook", "actor": "Actors/Cook.actor.json", "position": [50, 50] } ] })");
    g.write("Rooms/Garden.sch", concat(R"(room:
	func init():
		var entry = "none"
		if get_entry_point() == gate:
			entry = "gate at " + str(get_interaction_position(gate).x)
		elif get_entry_point() == path:
			entry = "path " + str(has_interaction_position(path))
		print("garden init from kitchen " + str(get_previous_room() == kitchen) + ", entry " + entry)

	func ready():
		print("garden ready")

	func exit():
		print("garden exit")
)", gardenExtra));
    g.write("Scripts/Interface.sch", concat(interfaceScript, R"(
var task: coroutine

func go(target: room):
	change_room(target)
	print("arrived " + str(get_current_room() == target) + " " + str(is_transitioning()))

func go_by(target: room, entry: string):
	change_room(target, entry)
	print("arrived by " + entry)

func start_go(target: room):
	task = spawn go(target)

func stop_it():
	cancel(task)

func state():
	print(str(is_transitioning()) + " " + str(get_current_room() == kitchen) + " " + str(get_current_room() == garden))
)"));
    g.build();
    g.newSession();
}

} // namespace

SCHUIMM_TEST(Transitions_RunTheRoomLifecycleInOrder)
{
    Game g;
    addTransitions(g);
    const auto call = [&](std::string_view f, std::vector<script::Value> args = {}) {
        REQUIRE(g.runtime->start(f, std::move(args)).has_value());
    };
    const script::Value kitchen = script::Value::fromRoom(g.runtime->context().findRoom("kitchen")->handle);
    const script::Value garden = script::Value::fromRoom(g.runtime->context().findRoom("garden")->handle);
    // From no room: there is no exit; init runs before the room is used, ready after the
    // transition, and the session's caller resumes (in the same update, ahead of ready).
    call("go", {kitchen});
    g.frames(1, 0.0); // The request.
    call("state");
    g.frames(1, 0.0);
    // (Coroutines run in start order: state() was started before ready() was scheduled.)
    CHECK_EQ(g.joined(), std::string("kitchen init 1 entry False\narrived True False\nFalse True False\nkitchen ready\n"));
    // To the garden: exit() suspends and the kitchen lives on meanwhile; the transition waits.
    call("go", {garden});
    g.frames(2, 0.1);
    call("state");
    g.frames(1, 0.0);
    CHECK_EQ(g.joined(), std::string("kitchen exit\nTrue True False\n"));
    CHECK_EQ(g.runtime->activeRoom()->resource().id, std::string("kitchen"));
    g.frames(4, 0.1); // exit() ends; the swap follows in the next update.
    CHECK_EQ(g.joined(), std::string("kitchen exit done\ngarden init from kitchen True, entry none\narrived True False\ngarden ready\n"));
    // The same room again: a fresh instance, entered by an object (no actor is moved).
    call("go_by", {garden, script::Value::fromString("gate")});
    g.frames(3, 0.0);
    CHECK_EQ(g.joined(), std::string("garden exit\ngarden init from kitchen False, entry gate at 350.0\narrived by gate\ngarden ready\n"));
    CHECK(g.runtime->context().previousRoom() == garden.asReference());
    CHECK_EQ(g.runtime->activeRoom()->actor("cook")->position().x, 50.0f);
    // An entry object without an interaction position.
    call("go_by", {garden, script::Value::fromString("path")});
    g.frames(3, 0.0);
    CHECK(g.joined().contains("entry path False"));
    const script::ObjectRef path = g.runtime->context().entryObject();
    CHECK(!path.isNull());
    // Back to the kitchen: the kitchen's room variables start again; the old entry object is gone.
    call("go", {kitchen});
    g.frames(3, 0.0);
    CHECK(g.joined().contains("kitchen init 1 entry False"));
    CHECK(g.runtime->context().entryObject().isNull());
}

SCHUIMM_TEST(Transitions_BelongToTheSessionAndTheFirstRequestWins)
{
    Game g;
    addTransitions(g);
    const script::Value kitchen = script::Value::fromRoom(g.runtime->context().findRoom("kitchen")->handle);
    const script::Value garden = script::Value::fromRoom(g.runtime->context().findRoom("garden")->handle);
    REQUIRE(g.runtime->start("go", {kitchen}).has_value());
    g.frames(3, 0.0);
    (void)g.joined();
    // A room-owned requester is cancelled with its room: its next statement never runs.
    g.handled(g.runtime->dispatchObject("mug", "use"));
    g.frames(8, 0.1);
    std::string text = g.joined();
    CHECK(text.contains("garden ready"));
    CHECK(!text.contains("never"));
    // Two requests in one update: the first is accepted, the second ignored (it returns at once).
    REQUIRE(g.runtime->start("go", {kitchen}).has_value());
    REQUIRE(g.runtime->start("go", {garden}).has_value());
    g.frames(1, 0.0);
    CHECK(g.joined().contains("arrived True True")); // The ignored one: still in the garden, transitioning.
    g.frames(3, 0.0);
    text = g.joined();
    CHECK(text.contains("kitchen init 1"));
    CHECK(text.contains("arrived True False"));
    CHECK(!text.contains("garden init"));
    // Cancelling the requester does not stop its transition.
    REQUIRE(g.runtime->start("start_go", {garden}).has_value());
    g.frames(2, 0.0);
    REQUIRE(g.runtime->start("stop_it").has_value());
    g.frames(8, 0.1);
    text = g.joined();
    CHECK(text.contains("garden ready"));
    CHECK(!text.contains("arrived"));
    // An unknown entry object fails the request before anything changes.
    REQUIRE(g.runtime->start("go_by", {kitchen, script::Value::fromString("ne" + std::string("ver"))}).has_value());
    g.frames(2, 0.0);
    CHECK(g.joined().contains("the room 'kitchen' has no object 'never' to enter by"));
    CHECK_EQ(g.runtime->activeRoom()->resource().id, std::string("garden"));
    CHECK(!g.runtime->isTransitioning());
    // Many transitions leave nothing behind.
    const std::size_t slots = g.host.scheduler().slotCapacity();
    for (int i = 0; i < 20; ++i) {
        REQUIRE(g.runtime->start("go", {i % 2 == 0 ? kitchen : garden}).has_value());
        g.frames(6, 0.1);
    }
    (void)g.joined();
    CHECK(g.host.scheduler().slotCapacity() <= slots + 4);
    CHECK_EQ(g.runtime->sessionCoroutineCount(), std::size_t{0});
    CHECK(!g.runtime->failure());
}

SCHUIMM_TEST(Transitions_LifecycleRulesAreEnforced)
{
    // Enters the kitchen, then the garden, with these room scripts; returns the session's failure
    // (or "no failure") and the room it ends in.
    const auto run = [](std::string_view kitchen, std::string_view garden) -> std::pair<std::string, std::string> {
        Game g;
        addTransitions(g);
        g.write("Rooms/Kitchen.sch", kitchen);
        g.write("Rooms/Garden.sch", garden);
        g.build();
        g.newSession();
        for (const char* id : {"kitchen", "garden"}) {
            const script::Value room = script::Value::fromRoom(g.runtime->context().findRoom(id)->handle);
            REQUIRE(g.runtime->start("go", {room}).has_value());
            g.frames(4, 0.1);
            if (g.runtime->failure()) break;
        }
        g.frames(4, 0.1);
        (void)g.joined();
        CHECK(!g.runtime->isTransitioning());
        return {g.runtime->failure().value_or("no failure"), g.runtime->activeRoom() ? g.runtime->activeRoom()->resource().id : "none"};
    };
    const std::string plain = "room:\n\tfunc ready():\n\t\tpass\n";
    // init() cannot suspend, not even in a function it calls: a fatal lifecycle error.
    auto [suspends, room1] = run(plain, "func pause_a_bit():\n\twait(0.1)\n\nroom:\n\tfunc init():\n\t\tpause_a_bit()\n");
    CHECK(suspends.contains("room 'garden': init() failed"));
    CHECK(suspends.contains("cannot suspend"));
    CHECK_EQ(room1, std::string("none")); // The session stopped: its room is gone.
    // init() and exit() cannot change rooms, also through a helper.
    auto [fromInit, room2] = run(plain, "func escape():\n\tchange_room(kitchen)\n\nroom:\n\tfunc init():\n\t\tescape()\n");
    CHECK(fromInit.contains("room 'garden': init() failed"));
    CHECK(fromInit.contains("change_room(): this handler cannot suspend")); // Refused before it runs.
    auto [fromExit, room3] = run("func escape():\n\tchange_room(garden)\n\nroom:\n\tfunc exit():\n\t\tescape()\n", plain);
    CHECK(fromExit.contains("room 'kitchen': exit() failed"));
    CHECK(fromExit.contains("cannot change rooms"));
    // ready() may: the transition it is part of has completed.
    auto [fromReady, room4] = run(plain, "room:\n\tfunc ready():\n\t\tchange_room(kitchen)\n");
    CHECK_EQ(fromReady, std::string("no failure"));
    CHECK_EQ(room4, std::string("kitchen"));
    // A failing ready() stops the session too.
    auto [readyFails, room5] = run(plain, "room:\n\tfunc ready():\n\t\twait(0.1)\n\t\tvar items: array[int] = []\n\t\tprint(items[3])\n");
    CHECK(readyFails.contains("room 'garden': ready() failed"));
    // Missing lifecycle handlers are fine.
    auto [none, room6] = run("", "");
    CHECK_EQ(none, std::string("no failure"));
    CHECK_EQ(room6, std::string("garden"));
}

// --- Room fades and the camera (Adventure.md, "Room fades", "The camera") -------------------------

namespace {

// Rooms without lifecycle delays, a fading game transition (1 s, #102030) and global helpers.
void addFades(Game& g, std::string_view kitchenRoomJson = kitchenRoom)
{
    addTransitions(g);
    g.write("Rooms/Kitchen.room.json", kitchenRoomJson);
    g.write("Rooms/Kitchen.sch", "room:\n\tfunc init():\n\t\tprint(\"kitchen init\")\n\n\tfunc ready():\n\t\tprint(\"kitchen ready\")\n");
    g.write("Rooms/Garden.sch", "room:\n\tfunc init():\n\t\tprint(\"garden init\")\n");
    g.write("Scripts/Interface.sch", concat(interfaceScript, R"(
var task: coroutine

func go(target: room):
	change_room(target)
	print("arrived")

func go_now(target: room):
	change_room(target, Transition.IMMEDIATE)
	print("arrived now")

func go_quick(target: room):
	change_room(target, Transition.FADE, 0.5, "#FFFFFF")
	print("arrived quick")

func cover(seconds: float):
	fade_out(seconds)
	print("covered")

func cover_white(seconds: float):
	fade_out(seconds, "#FFFFFF")
	print("covered white")

func reveal(seconds: float):
	fade_in(seconds)
	print("revealed")

func start_cover(seconds: float):
	task = spawn cover(seconds)

func errors():
	fade_out(-1.0)

func errors_2():
	fade_in(1.0, "nope")

func errors_3():
	change_room(kitchen, Transition.FADE, -1.0)

func errors_4():
	var huge = 10000000000.0 * 10000000000.0 * 10000000000.0 * 10000000000.0
	change_room(kitchen, Transition.FADE, huge)

func errors_5():
	fade_out(3600.5)

func errors_6():
	change_room(kitchen, Transition.FADE, 1.0, "#00000080")

func errors_7():
	fade_in(0.0, "#00000080")
	print("a translucent independent fade is fine")
)"));
    g.write("Game.game.json", gameWithSettings(R"("transition": {"effect": "fade", "duration": 1.0, "color": "#102030"})"));
    g.build();
    g.newSession();
}

} // namespace

SCHUIMM_TEST(Fades_TransitionsFadeTheRoomOutAndIn)
{
    Game g;
    addFades(g);
    const auto& fade = g.runtime->context().roomFade();
    const script::Value kitchen = script::Value::fromRoom(g.runtime->context().findRoom("kitchen")->handle);
    const script::Value garden = script::Value::fromRoom(g.runtime->context().findRoom("garden")->handle);
    const auto near = [](float a, float b) { return std::fabs(a - b) < 1e-3f; };
    // The game's default: fade out over 1 s, swap (init while covered), fade in over 1 s.
    REQUIRE(g.runtime->start("go", {kitchen}).has_value());
    g.frames(1, 0.0);
    g.frames(6, 0.1); // The first update starts the fade (and advances it).
    CHECK(near(fade.amount, 0.6f));
    CHECK_EQ(fade.color, 0x102030FFu);
    CHECK(g.runtime->activeRoom() == nullptr);
    CHECK(g.joined().empty());
    g.frames(6, 0.1);
    CHECK_EQ(g.joined(), std::string("kitchen init\n"));
    CHECK(fade.amount > 0.7f); // Fading in from covered.
    CHECK(g.runtime->isTransitioning());
    g.frames(11, 0.1);
    CHECK(near(fade.amount, 0.0f));
    g.frames(1, 0.0);
    CHECK_EQ(g.joined(), std::string("arrived\nkitchen ready\n"));
    CHECK(!g.runtime->isTransitioning());
    // Per-call options: immediate leaves the fade alone; a fade with its own duration and colour.
    REQUIRE(g.runtime->start("go_now", {garden}).has_value());
    g.frames(3, 0.0);
    CHECK_EQ(g.joined(), std::string("garden init\narrived now\n"));
    CHECK(near(fade.amount, 0.0f));
    REQUIRE(g.runtime->start("go_quick", {kitchen}).has_value());
    g.frames(1, 0.0);
    g.frames(4, 0.1);
    CHECK_EQ(fade.color, 0xFFFFFFFFu);
    CHECK(near(fade.amount, 0.6f) || near(fade.amount, 0.8f));
    g.frames(14, 0.1);
    CHECK(g.joined().contains("arrived quick"));
    // The overlay: the colour at the fade's strength, over the whole screen, in screen space.
    test::FakeRenderer renderer;
    const Transform2D world = Transform2D::translation({10, 20});
    renderer.setView(world);
    g.runtime->drawRoomFade(renderer);
    CHECK(renderer.sprites.empty()); // Fully shown: nothing drawn.
    REQUIRE(g.runtime->start("cover_white", {script::Value::fromFloat(1.0)}).has_value());
    g.frames(1, 0.0);
    g.frames(5, 0.1);
    g.runtime->drawRoomFade(renderer);
    REQUIRE(renderer.sprites.size() == 1);
    CHECK(renderer.sprites[0].texture == nullptr);
    CHECK(renderer.sprites[0].destination == (RectF{0, 0, 640, 360}));
    CHECK(std::fabs(renderer.sprites[0].tint.a - 0.5f) < 0.02f);
    CHECK(renderer.lastSpriteView == Transform2D::identity());
    CHECK(renderer.view() == world);
}

SCHUIMM_TEST(Fades_IndependentFadesShareTheStateWithTransitions)
{
    Game g;
    addFades(g);
    const auto& fade = g.runtime->context().roomFade();
    const script::Value kitchen = script::Value::fromRoom(g.runtime->context().findRoom("kitchen")->handle);
    const script::Value garden = script::Value::fromRoom(g.runtime->context().findRoom("garden")->handle);
    const auto near = [](float a, float b) { return std::fabs(a - b) < 1e-3f; };
    const auto run = [&](std::string_view f, std::vector<script::Value> args = {}) {
        REQUIRE(g.runtime->start(f, std::move(args)).has_value());
        g.frames(1, 0.0);
    };
    const auto seconds = [](double s) { return script::Value::fromFloat(s); };
    // Without a room, fading works; a fade already at its end completes at once.
    run("reveal", {seconds(1.0)});
    CHECK_EQ(g.joined(), std::string("revealed\n"));
    run("cover", {seconds(0.0)});
    CHECK_EQ(g.joined(), std::string("covered\n"));
    CHECK(near(fade.amount, 1.0f));
    // A fading transition from a covered room does not uncover it first: the swap follows at once.
    run("go", {kitchen});
    g.frames(1, 0.0);
    CHECK_EQ(g.joined(), std::string("kitchen init\n"));
    g.frames(11, 0.1);
    g.frames(1, 0.0);
    CHECK(g.joined().contains("arrived"));
    // An immediate transition keeps a fade the game made itself.
    run("cover", {seconds(0.0)});
    (void)g.joined();
    run("go_now", {garden});
    g.frames(2, 0.0);
    CHECK(near(fade.amount, 1.0f));
    (void)g.joined();
    run("reveal", {seconds(1.0)});
    g.frames(5, 0.1);
    CHECK(near(fade.amount, 0.5f));
    // The last request wins, from where the fade is: the cancelled fade's caller stops; the new
    // one takes its whole duration for the remaining distance.
    run("cover", {seconds(1.0)});
    CHECK(near(fade.amount, 0.5f));
    g.frames(5, 0.1);
    CHECK(near(fade.amount, 0.75f)); // The remaining half takes the whole second.
    g.frames(5, 0.1);
    CHECK(near(fade.amount, 1.0f));
    g.frames(1, 0.0);
    CHECK_EQ(g.joined(), std::string("covered\n")); // Not "revealed": that fade was replaced.
    // A transition takes over a fade in progress: its waiter is cancelled, the fade continues.
    run("reveal", {seconds(0.0)});
    (void)g.joined();
    run("start_cover", {seconds(2.0)});
    g.frames(5, 0.1);
    const float partly = fade.amount;
    CHECK(partly > 0.1f);
    CHECK(partly < 0.3f);
    run("go", {kitchen});
    g.frames(1, 0.0);
    CHECK(near(fade.amount, partly)); // Not reset.
    // While the transition owns the fade, fade_in()/fade_out() are ignored (and return at once).
    run("reveal", {seconds(5.0)});
    g.frames(20, 0.1);
    g.frames(1, 0.0);
    const std::string text = g.joined();
    CHECK(text.contains("revealed"));
    CHECK(!text.contains("covered"));
    CHECK(text.contains("arrived"));
    CHECK(near(fade.amount, 0.0f));
    // Invalid durations and colours are errors.
    run("errors");
    run("errors_2");
    run("errors_3");
    // Too long (a float would overflow to infinity) or translucent for a transition: refused
    // before anything changes.
    run("errors_4");
    run("errors_5");
    run("errors_6");
    run("errors_7");
    g.frames(2, 0.1);
    const std::string errors = g.joined();
    CHECK(errors.contains("fade_out(): the duration must be between 0 and 3600 seconds, not -1"));
    CHECK(errors.contains("fade_in(): 'nope' is not a colour"));
    CHECK(errors.contains("change_room(): the duration must be between 0 and 3600 seconds"));
    CHECK(errors.contains("fade_out(): the duration must be between 0 and 3600 seconds, not 3600.5"));
    CHECK(errors.contains("change_room(): a transition colour must be opaque"));
    CHECK(errors.contains("a translucent independent fade is fine"));
    CHECK(!errors.contains("arrived"));
    CHECK(!g.runtime->isTransitioning());
    CHECK(near(fade.amount, 0.0f));
}

SCHUIMM_TEST(Fades_TheGameTransitionSettingsAreValidated)
{
    Game g;
    addFades(g);
    const auto fails = [&](std::string_view setting, std::string_view message) {
        g.write("Game.game.json", gameWithSettings(setting));
        auto built = compileGame(*g.locator, asset("Game.game.json"));
        const std::string got = built ? std::string("success") : built.error().message;
        if (!got.contains(message)) std::fprintf(stderr, "  got: %s\n", got.c_str());
        return got.contains(message);
    };
    CHECK(fails(R"("transition": {"effect": "wipe"})", "transition.effect"));
    CHECK(fails(R"("transition": {"duration": -1})", "transition.duration"));
    CHECK(fails(R"("transition": {"color": "black"})", "transition.color"));
    CHECK(fails(R"("transition": {"color": "#00000080"})", "transition.color: a transition colour must be opaque"));
    CHECK(fails(R"("transition": {"duration": 3601})", "transition.duration"));
    CHECK(fails(R"("transition": {"speed": 1})", "speed"));
}

SCHUIMM_TEST(Camera_EveryRoomStartsWithItsOwnCamera)
{
    Camera2D camera({200, 100});
    Game g(std::string_view{}, &camera);
    std::string kitchen(kitchenRoom);
    kitchen.replace(kitchen.find(R"("size")"), 0, R"("camera": { "position": [300, 200], "zoom": 2.0 }, )");
    addFades(g, kitchen);
    g.write("Rooms/Garden.sch", "room:\n\tfunc init():\n\t\tset_camera_target(cook)\n");
    g.write("Game.game.json", game);
    g.build();
    g.newSession(&camera);
    const script::Value kitchenRoomValue = script::Value::fromRoom(g.runtime->context().findRoom("kitchen")->handle);
    const script::Value gardenRoomValue = script::Value::fromRoom(g.runtime->context().findRoom("garden")->handle);
    camera.setPosition({999, 999});
    camera.setZoom(3.0f);
    // The authored camera, whatever the camera was before.
    REQUIRE(g.runtime->start("go", {kitchenRoomValue}).has_value());
    g.frames(3, 0.0);
    CHECK(camera.position() == (Vec2{300, 200}));
    CHECK_EQ(camera.zoom(), 2.0f);
    REQUIRE(camera.bounds().has_value());
    CHECK(*camera.bounds() == (RectF{0, 0, 400, 300}));
    // The default: (0, 0) at zoom 1, kept inside the room; init() may change it (here: follow).
    REQUIRE(g.runtime->start("go", {gardenRoomValue}).has_value());
    g.frames(3, 0.0);
    CHECK_EQ(camera.zoom(), 1.0f);
    CHECK(camera.position() == (Vec2{100, 50})); // The cook at (50, 50), clamped to the room.
    // Following: the camera moves towards its target as it walks.
    room::ActorInstance* cook = g.runtime->activeRoom()->actor("cook");
    REQUIRE(cook != nullptr);
    REQUIRE(cook->setPosition({300, 200}).has_value());
    g.frames(10, 0.1);
    CHECK(camera.position().x > 150.0f);
    CHECK(camera.position().y > 100.0f);
    // Screen and room coordinates follow the reset camera.
    CHECK(g.runtime->context().screenToRoom(Vec2{100, 50}) == camera.screenToWorld(Vec2{100, 50}));
    // An invalid authored camera is a resource error.
    std::string bad(kitchenRoom);
    bad.replace(bad.find(R"("size")"), 0, R"("camera": { "zoom": 0 }, )");
    g.write("Rooms/Kitchen.room.json", bad);
    auto built = compileGame(*g.locator, asset("Game.game.json"));
    CHECK(!built || !(*built)->result.success);
}

// --- The interface lifecycle (Adventure.md, "Interface lifecycle") --------------------------------

namespace {

std::vector<std::byte> halfSecondWav();

// Persistent "hud" and "bar"; temporary "popup" and "bag"; an item; a recording; transitions.
void addInterfaceLifecycle(Game& g, std::string_view popupExit = "\t\tprint(\"popup exit\")\n")
{
    addTransitions(g);
    g.write("Audio/door.wav", halfSecondWav());
    g.write("Items/Cup.item.json", R"({"version":1,"id":"cup","name":"cup","sprite":"Art/sheet.png","script":"Items/Cup.sch"})");
    g.write("Items/Cup.sch", "item:\n\tvar polished: int = 0\n\n\tfunc use():\n\t\tpolished += 1\n");
    g.write("UI/Hud.interface.json", R"({"version":1,"persistent":true,"id":"hud","script":"UI/Hud.sch",
        "objects":[{"id":"hud_label","position":[1,1],"hit_area":{"type":"rectangle","position":[0,0],"size":[4,4]}}]})");
    g.write("UI/Hud.sch", "interface:\n\tvar loads: int = 0\n\n\tfunc init():\n\t\tloads += 1\n"
                          "\t\tprint(\"hud init \" + str(is_valid(bar)) + \" \" + str(is_valid(popup)))\n\n"
                          "\tfunc exit():\n\t\tprint(\"hud exit\")\n");
    g.write("UI/Bar.interface.json", R"({"version":1,"persistent":true,"id":"bar","script":"UI/Bar.sch"})");
    g.write("UI/Bar.sch", "interface:\n\tfunc init():\n\t\tprint(\"bar init\")\n");
    g.write("UI/Popup.interface.json", R"({"version":1,"id":"popup","visible":true,"script":"UI/Popup.sch",
        "objects":[{"id":"close_button","position":[50,50],"hit_area":{"type":"rectangle","position":[0,0],"size":[10,10]}}]})");
    g.write("UI/Popup.sch", concat("interface:\n\tvar clicks: int = 0\n\n\tfunc init():\n\t\tprint(\"popup init \" + str(clicks))\n\n"
                                   "\tfunc exit():\n", popupExit, "\n"
                                   "object close_button:\n\tfunc click():\n\t\tunload_interface(popup)\n\t\tprint(\"never: the popup is gone\")\n\n"
                                   "\tfunc count():\n\t\tprint(\"clicked\")\n\n"
                                   "\tfunc linger():\n\t\tspawn later()\n\n"
                                   "\tfunc later():\n\t\twait(0.5)\n\t\tprint(\"never: the popup's coroutine\")\n\n"
                                   "\tfunc hum():\n\t\tplay_sound(\"door\", True)\n\t\tsay(self, \"Buzz.\")\n"));
    g.write("UI/Bag.interface.json", R"({"version":1,"id":"bag","visible":true,"script":"UI/Bag.sch"})");
    g.write("UI/Bag.sch", "interface:\n\tfunc init():\n\t\tset_interface(cup, bag)\n\t\tset_position(cup, vec2(5, 6))\n\t\tprint(\"bag init\")\n");
    g.write("Scripts/Interface.sch", concat(interfaceScript, R"(
var kept: interface

func go(target: room):
	change_room(target)
	print("arrived")

func open_popup():
	kept = load_interface("popup")
	var again = load_interface("popup")
	print("loaded " + str(kept == again) + " " + str(popup == kept))

func close_popup():
	unload_interface(popup)
	print("unloaded " + str(popup == None) + " " + str(is_valid(kept)))

func close_hud():
	unload_interface(hud)
	print("hud unloaded " + str(hud == None))

func open_hud():
	load_interface("hud")

func nothing_to_close():
	unload_interface(kept)
	print("nothing to unload")

func wrong():
	var name = "pop" + "out"
	load_interface(name)

func items():
	print(str(get_interface(cup) == None) + " " + str(get_position(cup).x) + "," + str(get_position(cup).y) + " " + str(is_visible(cup)) + " " + str(has_inventory(cup)) + " " + get_name(cup))
)"));
    g.write("Game.game.json", gameWithSettings(R"("items": ["Items/Cup.item.json"],
        "interfaces": ["UI/Hud.interface.json", "UI/Bar.interface.json", "UI/Popup.interface.json", "UI/Bag.interface.json"],
        "audio": [{"id": "door", "file": "Audio/door.wav"}])"));
    g.build();
    g.newSession();
}

} // namespace

SCHUIMM_TEST(Interfaces_PersistentOnesStartWithTheGameInOrder)
{
    Game g;
    addInterfaceLifecycle(g);
    // Created with the session (before any init runs, so hud sees bar); temporary ones are absent.
    CHECK(g.runtime->interfaceScene("hud") != nullptr);
    CHECK(g.runtime->interfaceScene("bar") != nullptr);
    CHECK(g.runtime->interfaceScene("popup") == nullptr);
    CHECK(g.joined().empty());
    REQUIRE(g.runtime->startGame().has_value());
    CHECK_EQ(g.joined(), std::string("hud init True False\nbar init\n"));
    g.frames(2, 0.0);
    CHECK(g.joined().empty()); // Once only.
}

SCHUIMM_TEST(Interfaces_LoadAndUnloadOnRequest)
{
    Game g;
    addInterfaceLifecycle(g);
    REQUIRE(g.runtime->startGame().has_value());
    (void)g.joined();
    const auto run = [&](std::string_view f) {
        REQUIRE(g.runtime->start(f).has_value());
        g.frames(2, 0.0);
        return g.joined();
    };
    // Loaded with its init() before load_interface returns; loading it again changes nothing.
    CHECK_EQ(run("open_popup"), std::string("popup init 0\nloaded True True\n"));
    InterfaceScene* popup = g.runtime->interfaceScene("popup");
    REQUIRE(popup != nullptr);
    popup->setVisible(false);
    CHECK_EQ(run("open_popup"), std::string("loaded True True\n"));
    CHECK(!g.runtime->interfaceScene("popup")->visible()); // Its state was kept.
    // Unloaded between updates after its exit(); the (session) caller goes on; captured
    // references stay stale; the identifier names nothing.
    CHECK_EQ(run("close_popup"), std::string("popup exit\nunloaded True False\n"));
    CHECK(g.runtime->interfaceScene("popup") == nullptr);
    CHECK_EQ(run("nothing_to_close"), std::string("nothing to unload\n"));
    // A fresh instance after reloading: authored state again.
    CHECK_EQ(run("open_popup"), std::string("popup init 0\nloaded True True\n"));
    CHECK(g.runtime->interfaceScene("popup")->visible());
    // A handler of the popup unloading its own popup ends there; the popup's coroutines end too.
    const room::RoomObject* close = g.runtime->interfaceScene("popup")->object("close_button");
    REQUIRE(close != nullptr);
    g.handled(g.runtime->interfaceScene("popup")->dispatch(close, "linger"));
    g.handled(g.runtime->interfaceScene("popup")->dispatch(close, "click"));
    g.frames(10, 0.1);
    std::string text = g.joined();
    CHECK(text.contains("popup exit"));
    CHECK(!text.contains("never"));
    CHECK(g.runtime->interfaceScene("popup") == nullptr);
    // Persistent interfaces can be unloaded and loaded again, fresh.
    CHECK_EQ(run("close_hud"), std::string("hud exit\nhud unloaded True\n"));
    CHECK_EQ(run("open_hud"), std::string("hud init True False\n"));
    // Unknown interfaces are errors (a literal one at build time).
    CHECK(run("wrong").contains("unknown interface 'popout'"));
}

SCHUIMM_TEST(Interfaces_TemporaryOnesEndWithTheirRoom)
{
    Game g;
    addInterfaceLifecycle(g);
    REQUIRE(g.runtime->startGame().has_value());
    (void)g.joined();
    const script::Value kitchen = script::Value::fromRoom(g.runtime->context().findRoom("kitchen")->handle);
    const script::Value garden = script::Value::fromRoom(g.runtime->context().findRoom("garden")->handle);
    // Entering the first room from none destroys the temporary interfaces too.
    REQUIRE(g.runtime->start("open_popup").has_value());
    g.frames(1, 0.0);
    REQUIRE(g.runtime->start("go", {kitchen}).has_value());
    g.frames(3, 0.0);
    std::string text = g.joined();
    CHECK(text.contains("popup exit"));
    CHECK(g.runtime->interfaceScene("popup") == nullptr);
    CHECK(g.runtime->interfaceScene("hud") != nullptr); // Persistent: kept, with its state.
    // Re-entering the same room does it again; the popup's sounds and speech end with it.
    REQUIRE(g.runtime->start("open_popup").has_value());
    g.frames(1, 0.0);
    const room::RoomObject* close = g.runtime->interfaceScene("popup")->object("close_button");
    g.handled(g.runtime->interfaceScene("popup")->dispatch(close, "hum"));
    g.frames(1, 0.0);
    CHECK_EQ(g.runtime->audio().playbackCount(), std::size_t{1});
    CHECK_EQ(g.runtime->context().speechLineCount(), std::size_t{1});
    REQUIRE(g.runtime->start("go", {kitchen}).has_value());
    g.frames(6, 0.1); // The kitchen's exit() takes 0.3 s.
    CHECK(g.joined().contains("popup exit"));
    g.frames(1, 0.0);
    CHECK_EQ(g.runtime->audio().playbackCount(), std::size_t{0});
    CHECK_EQ(g.runtime->context().speechLineCount(), std::size_t{0});
    // A temporary interface's exit() cannot load another temporary one meanwhile: a lifecycle failure.
    Game h;
    addInterfaceLifecycle(h, "\t\tload_interface(\"bag\")\n");
    REQUIRE(h.runtime->startGame().has_value());
    REQUIRE(h.runtime->start("open_popup").has_value());
    h.frames(1, 0.0);
    const script::Value hGarden = script::Value::fromRoom(h.runtime->context().findRoom("garden")->handle);
    REQUIRE(h.runtime->start("go", {hGarden}).has_value());
    h.frames(3, 0.0);
    REQUIRE(h.runtime->failure().has_value());
    CHECK(h.runtime->failure()->contains("interface 'popup': exit() failed"));
    CHECK(h.runtime->failure()->contains("cannot be loaded while a room transition destroys the temporary interfaces"));
}

// load_interface() returns only an initialised interface: a persistent one not initialised yet is
// initialised first; one whose init() runs (a recursive load) or exit() runs is refused.
SCHUIMM_TEST(Interfaces_LoadReturnsOnlyInitialisedOnes)
{
    {
        // At startup the hud's init() loads the bar, declared after it: the bar's init() runs
        // then, once, and the startup order skips it later.
        Game g;
        addInterfaceLifecycle(g);
        g.write("UI/Hud.sch", "interface:\n\tfunc init():\n\t\tload_interface(\"bar\")\n\t\tprint(\"hud init\")\n");
        g.build();
        g.newSession();
        REQUIRE(g.runtime->startGame().has_value());
        CHECK_EQ(g.joined(), std::string("bar init\nhud init\n"));
        CHECK(!g.runtime->failure());
    }
    {
        // popup's init() loads bag, whose init() loads popup again: refused, and the failing
        // init()s stop the session.
        Game g;
        addInterfaceLifecycle(g);
        g.write("UI/Popup.sch", "interface:\n\tfunc init():\n\t\tload_interface(\"bag\")\n\t\tprint(\"never: popup\")\n");
        g.write("UI/Bag.sch", "interface:\n\tfunc init():\n\t\tload_interface(\"popup\")\n\t\tprint(\"never: bag\")\n");
        g.build();
        g.newSession();
        REQUIRE(g.runtime->startGame().has_value());
        REQUIRE(g.runtime->start("open_popup").has_value());
        g.frames(3, 0.0);
        REQUIRE(g.runtime->failure().has_value());
        CHECK(g.runtime->failure()->contains("cannot be loaded while its init() runs (a recursive load)"));
        CHECK(!g.joined().contains("never"));
    }
    {
        // A temporary interface's exit() at a room swap cannot load the same interface again.
        Game g;
        addInterfaceLifecycle(g, "\t\tload_interface(\"popup\")\n");
        REQUIRE(g.runtime->startGame().has_value());
        REQUIRE(g.runtime->start("open_popup").has_value());
        g.frames(1, 0.0);
        const script::Value garden = script::Value::fromRoom(g.runtime->context().findRoom("garden")->handle);
        REQUIRE(g.runtime->start("go", {garden}).has_value());
        g.frames(3, 0.0);
        REQUIRE(g.runtime->failure().has_value());
        CHECK(g.runtime->failure()->contains("interface 'popup': exit() failed"));
        CHECK(g.runtime->failure()->contains("the interface 'popup' is being unloaded"));
    }
}

// A fatal lifecycle error ends everything of the game, whoever owns it: a persistent
// interface's and an item's coroutines, music, sounds, speech and fades.
SCHUIMM_TEST(Interfaces_AFatalErrorStopsEveryOwner)
{
    Game g;
    addInterfaceLifecycle(g);
    g.write("UI/Hud.sch", R"(interface:
	func init():
		spawn tick()

	func tick():
		while True:
			wait(0.1)
			print("hud tick")

object hud_label:
	func busy():
		play_music("door")
		play_sound("door", True)
		spawn talk()
		spawn dim()
		spawn fade()

	func talk():
		say(self, "Still here.")

	func dim():
		fade_out(5.0)
		print("never: dimmed")

	func fade():
		fade_out(hud, 5.0)
		print("never: faded")
)");
    g.write("Items/Cup.sch", "item:\n\tfunc use():\n\t\twhile True:\n\t\t\twait(0.1)\n\t\t\tprint(\"cup tick\")\n");
    g.write("Rooms/Kitchen.sch", "var zero: int = 0\n\nroom:\n\tfunc init():\n\t\tprint(str(1 / zero))\n");
    g.build();
    g.newSession();
    REQUIRE(g.runtime->startGame().has_value());
    InterfaceScene* hud = g.runtime->interfaceScene("hud");
    REQUIRE(hud != nullptr);
    hud->setVisible(true);
    g.handled(hud->dispatch(hud->object("hud_label"), "busy"));
    g.handled(g.runtime->dispatchItem("cup", "use"));
    g.frames(3, 0.1);
    std::string text = g.joined();
    CHECK(text.contains("hud tick"));
    CHECK(text.contains("cup tick"));
    CHECK_EQ(g.runtime->music().voiceCount(), 1);
    CHECK_EQ(g.runtime->context().speechLineCount(), std::size_t{1});
    CHECK(g.runtime->context().roomFade().amount > 0.0f);
    CHECK(hud->opacity() < 1.0f);
    // The kitchen's init() fails: the session stops.
    const script::Value kitchen = script::Value::fromRoom(g.runtime->context().findRoom("kitchen")->handle);
    REQUIRE(g.runtime->start("go", {kitchen}).has_value());
    g.frames(2, 0.1);
    REQUIRE(g.runtime->failure().has_value());
    CHECK(g.runtime->failure()->contains("room 'kitchen': init() failed"));
    (void)g.joined();
    g.frames(10, 0.1);
    text = g.joined();
    CHECK(!text.contains("tick"));
    CHECK(!text.contains("never"));
    CHECK_EQ(g.host.scheduler().activeCount(), std::size_t{0});
    CHECK_EQ(g.runtime->music().voiceCount(), 0);
    CHECK_EQ(g.runtime->audio().playbackCount(), std::size_t{0});
    CHECK_EQ(g.runtime->context().speechLineCount(), std::size_t{0});
    CHECK(g.runtime->context().roomFade().amount == 0.0f);
    CHECK_EQ(hud->opacity(), 1.0f); // Its fade ended (restored, like set_visible).
    // The failed runtime stays for inspection, but runs nothing new.
    CHECK(g.runtime->interfaceScene("hud") != nullptr);
    CHECK(!g.runtime->start("go", {kitchen}).has_value());
    CHECK(!g.runtime->dispatchItem("cup", "use").has_value());
}

SCHUIMM_TEST(Interfaces_ItemsOutliveTheirInterface)
{
    Game g;
    addInterfaceLifecycle(g);
    g.write("Items/Cup.sch", "item:\n\tvar polished: int = 0\n\n\tfunc use():\n\t\tpolished += 1\n\n\tfunc report():\n\t\tprint(\"polished \" + str(polished))\n");
    g.write("Scripts/Global.sch", concat(globalScript, R"(
func prepare():
	add_inventory(cup)
	trigger_event(cup, "use")
	trigger_event(cup, "use")
	set_name(cup, "shiny cup")
	load_interface("bag")
	set_visible(cup, False)
	set_cursor(cup)

func reload_bag():
	load_interface("bag")
	print(get_interface(cup) == bag)
)"));
    g.build();
    g.newSession();
    REQUIRE(g.runtime->startGame().has_value());
    const auto run = [&](std::string_view f) {
        REQUIRE(g.runtime->start(f).has_value());
        g.frames(2, 0.0);
        return g.joined();
    };
    REQUIRE(g.runtime->start("prepare").has_value());
    g.frames(8, 0.0); // Each trigger_event waits for its handler.
    CHECK(g.joined().contains("bag init"));
    CHECK(run("items").contains("False 5.0,6.0 False True shiny cup"));
    // The bag goes with the room change; the cup stays, placed nowhere, back at its default
    // presentation, with its name, its possession, its variables and as the cursor.
    const script::Value kitchen = script::Value::fromRoom(g.runtime->context().findRoom("kitchen")->handle);
    REQUIRE(g.runtime->start("go", {kitchen}).has_value());
    g.frames(3, 0.0);
    (void)g.joined();
    CHECK(g.runtime->interfaceScene("bag") == nullptr);
    CHECK(run("items").contains("True 0.0,0.0 True True shiny cup"));
    g.handled(g.runtime->dispatchItem("cup", "report"));
    g.frames(1, 0.0);
    CHECK_EQ(g.joined(), std::string("polished 2\n"));
    CHECK(!g.runtime->context().cursorItem().isNull()); // Still the cup.
    // Reloaded, its init() places the cup again.
    CHECK_EQ(run("reload_bag"), std::string("bag init\nTrue\n"));
}

SCHUIMM_TEST(Interfaces_LifecycleRulesAndOwnership)
{
    // A persistent interface's handler that changes rooms continues in the new room; a temporary
    // interface's handler ends with its interface.
    {
        Game g;
        addInterfaceLifecycle(g);
        g.write("UI/Hud.sch", "interface:\n\tfunc init():\n\t\tpass\n\nobject hud_label:\n\tfunc click():\n"
                              "\t\tchange_room(kitchen)\n\t\tprint(\"hud continues\")\n");
        g.write("UI/Popup.sch", "object close_button:\n\tfunc click():\n\t\tchange_room(garden)\n\t\tprint(\"never: popup\")\n");
        g.build();
        g.newSession();
        REQUIRE(g.runtime->startGame().has_value());
        InterfaceScene* hud = g.runtime->interfaceScene("hud");
        g.handled(hud->dispatch(hud->object("hud_label"), "click"));
        g.frames(4, 0.1);
        CHECK(g.joined().contains("hud continues"));
        REQUIRE(g.runtime->start("open_popup").has_value());
        g.frames(1, 0.0);
        InterfaceScene* popup = g.runtime->interfaceScene("popup");
        g.handled(popup->dispatch(popup->object("close_button"), "click"));
        g.frames(10, 0.1);
        const std::string text = g.joined();
        CHECK(!text.contains("never"));
        CHECK_EQ(g.runtime->activeRoom()->resource().id, std::string("garden"));
    }
    // An init() that suspends fails the load and stops the session.
    {
        Game g;
        addInterfaceLifecycle(g);
        g.write("UI/Popup.sch", "interface:\n\tfunc init():\n\t\twait(0.1)\n");
        g.build();
        g.newSession();
        REQUIRE(g.runtime->startGame().has_value());
        REQUIRE(g.runtime->start("open_popup").has_value());
        g.frames(3, 0.0);
        CHECK(g.joined().contains("load_interface(): interface 'popup': init() failed"));
        REQUIRE(g.runtime->failure().has_value());
        CHECK(g.runtime->failure()->contains("cannot suspend"));
    }
    // An interface cannot unload itself while its init() runs (unloading waits: it cannot be
    // called there at all), and a failing persistent init() stops the game at startGame().
    {
        Game g;
        addInterfaceLifecycle(g);
        g.write("UI/Bar.sch", "interface:\n\tfunc init():\n\t\tunload_interface(bar)\n");
        g.build();
        g.newSession();
        auto started = g.runtime->startGame();
        CHECK(!started.has_value());
        REQUIRE(g.runtime->failure().has_value());
        CHECK(g.runtime->failure()->contains("interface 'bar': init() failed"));
    }
}

// --- Interface fades (Adventure.md, "Interface fades") -----------------------------------------

namespace {

// A hidden persistent "panel" with a sprite button, an opaque "top" above it, a temporary "note".
void addInterfaceFades(Game& g)
{
    g.write("UI/Panel.interface.json", R"({"version":1,"persistent":true,"id":"panel","order":1,
        "objects":[{"id":"knob","position":[10,10],"sprite":"Art/sheet.png",
          "hit_area":{"type":"rectangle","position":[0,0],"size":[20,20]}}]})");
    g.write("UI/Top.interface.json", R"({"version":1,"persistent":true,"id":"top","visible":true,"order":2,
        "layers":[{"id":"badge","position":[300,300],"sprite":"Art/sheet.png","blocks_picking":true}]})");
    g.write("UI/Note.interface.json", R"({"version":1,"id":"note","visible":true})");
    g.write("Game.game.json", gameWithSettings(R"("interfaces": ["UI/Panel.interface.json", "UI/Top.interface.json",
        "UI/Note.interface.json"])"));
    g.write("Scripts/Interface.sch", concat(interfaceScript, R"(
func show(seconds: float):
	fade_in(get_interface("panel"), seconds)
	print("shown " + str(is_visible(get_interface("panel"))))

func hide(seconds: float):
	fade_out(get_interface("panel"), seconds)
	print("hidden " + str(is_visible(get_interface("panel"))))

func pop():
	set_visible(get_interface("panel"), True)

func picked():
	print("picked " + str(get_entity_at_screen(vec2(15, 15)) != None))

func fade_note():
	load_interface("note")
	fade_out(note, 1.0)
	print("never: the note was unloaded")

func drop_note():
	unload_interface(note)
	print("note gone")

func errors():
	fade_in(get_interface("panel"), -1.0)

func dim(level: float, seconds: float):
	fade_to(get_interface("panel"), level, seconds)
	print("dimmed " + str(is_visible(get_interface("panel"))) + " " + str(get_opacity(get_interface("panel"))))

func panel_opacity(level: float):
	set_opacity(get_interface("panel"), level)
	print("opacity " + str(get_opacity(get_interface("panel"))))

func knob_opacity(level: float):
	set_opacity(get_interface_object(get_interface("panel"), "knob"), level)

func panel_modal():
	set_modal(get_interface("panel"), True)
)"));
    g.build();
    g.newSession();
}

} // namespace

SCHUIMM_TEST(Fades_InterfacesFadeInAndOut)
{
    Game g;
    addInterfaceFades(g);
    REQUIRE(g.runtime->startGame().has_value());
    InterfaceScene* panel = g.runtime->interfaceScene("panel");
    REQUIRE(panel != nullptr);
    const auto near = [](float a, float b) { return std::fabs(a - b) < 1e-3f; };
    const auto start = [&](std::string_view f, double seconds) {
        REQUIRE(g.runtime->start(f, {script::Value::fromFloat(seconds)}).has_value());
        g.frames(1, 0.0);
    };
    // Fading in shows the hidden interface at once, from transparent; the caller waits.
    CHECK(!panel->visible());
    start("show", 1.0);
    CHECK(panel->visible());
    CHECK(near(panel->opacity(), 0.0f));
    g.frames(5, 0.1);
    CHECK(near(panel->opacity(), 0.5f));
    CHECK(g.joined().empty());
    // Picking ignores opacity: the half-transparent knob is under the pointer.
    REQUIRE(g.runtime->start("picked").has_value());
    g.frames(1, 0.0);
    CHECK_EQ(g.joined(), std::string("picked True\n"));
    // A fade out replaces the fade in from where it is (the replaced caller does not continue);
    // the given duration covers the rest of the way, and the interface hides at the end.
    start("hide", 1.0);
    g.frames(5, 0.1);
    CHECK(near(panel->opacity(), 0.25f));
    CHECK(panel->visible());
    g.frames(6, 0.1);
    g.frames(1, 0.0);
    CHECK(!panel->visible());
    CHECK_EQ(g.joined(), std::string("hidden False\n"));
    // Fading out a hidden interface, and fading in one that is shown, finish at once.
    start("hide", 1.0);
    CHECK_EQ(g.joined(), std::string("hidden False\n"));
    start("show", 0.0);
    CHECK(near(panel->opacity(), 1.0f));
    start("show", 1.0);
    CHECK_EQ(g.joined(), std::string("shown True\nshown True\n"));
    // set_visible() ends a fade at full opacity; the fading caller does not continue.
    start("hide", 1.0);
    g.frames(3, 0.1);
    REQUIRE(g.runtime->start("pop").has_value());
    g.frames(3, 0.1);
    CHECK(panel->visible());
    CHECK(near(panel->opacity(), 1.0f));
    CHECK(g.joined().empty());
    // Unloading an interface ends its fade; the caller (owned by the session) does not continue.
    REQUIRE(g.runtime->start("fade_note").has_value());
    g.frames(3, 0.1);
    REQUIRE(g.runtime->start("drop_note").has_value());
    g.frames(12, 0.1);
    CHECK_EQ(g.joined(), std::string("note gone\n"));
    // A negative duration is an error.
    REQUIRE(g.runtime->start("errors").has_value());
    g.frames(1, 0.0);
    CHECK(g.joined().contains("fade_in"));
}

SCHUIMM_TEST(Fades_FadingInterfacesAreDrawnAsOneLayer)
{
    test::FakeRenderer renderer; // Outlives the session's textures and render target.
    Game g;
    addInterfaceFades(g);
    REQUIRE(g.runtime->startGame().has_value());
    ResourceCache<Image> images(*g.locator, loadImage);
    TextureCache textures(renderer, images);
    REQUIRE(g.runtime->start("show", {script::Value::fromFloat(1.0)}).has_value());
    g.frames(1, 0.0);
    g.frames(4, 0.1);
    // The fading panel goes into a screen-sized target, put on the screen at 40%; the opaque top
    // interface above it is drawn directly, after it.
    const Transform2D world = Transform2D::translation({10, 20});
    renderer.setView(world);
    REQUIRE(g.runtime->drawInterfaces(renderer, textures).has_value());
    REQUIRE(renderer.sprites.size() == 3);
    REQUIRE(renderer.spriteTargets[0] != nullptr);
    CHECK(renderer.spriteTargets[0]->size() == (Extent2D{640, 360}));
    CHECK(renderer.sprites[0].destination == (RectF{10, 10, 64, 64}));
    CHECK(renderer.sprites[0].tint == Color::white());
    CHECK(renderer.spriteTargets[1] == nullptr);
    CHECK(renderer.sprites[1].texture == &renderer.spriteTargets[0]->texture());
    CHECK(renderer.sprites[1].destination == (RectF{0, 0, 640, 360}));
    CHECK(std::fabs(renderer.sprites[1].tint.a - 0.4f) < 1e-3f);
    CHECK(renderer.sprites[1].tint.r == 1.0f);
    CHECK(renderer.spriteTargets[2] == nullptr);
    CHECK(renderer.sprites[2].destination == (RectF{300, 300, 64, 64}));
    CHECK(renderer.targetStack.empty());
    CHECK(renderer.view() == world);
    CHECK_EQ(renderer.clears, 1); // The target, cleared to transparent.
    // The target is made once and reused; once opaque, the panel is drawn directly again.
    renderer.sprites.clear();
    renderer.spriteTargets.clear();
    REQUIRE(g.runtime->drawInterfaces(renderer, textures).has_value());
    CHECK_EQ(renderer.renderTargetsCreated, 1);
    g.frames(7, 0.1);
    renderer.sprites.clear();
    renderer.spriteTargets.clear();
    REQUIRE(g.runtime->drawInterfaces(renderer, textures).has_value());
    REQUIRE(renderer.sprites.size() == 2);
    CHECK(renderer.spriteTargets[0] == nullptr);
    CHECK(renderer.sprites[0].destination == (RectF{10, 10, 64, 64}));
    // Released on request (before the graphics device goes); made again when needed.
    CHECK_EQ(renderer.internalTextures, 1);
    g.runtime->releaseRenderTargets();
    CHECK_EQ(renderer.internalTextures, 0);
}

// --- Quitting, restarting and the GameSession host (Adventure.md, "Quitting and restarting") ------

namespace {

// start_game() counts the starts in a global and enters the kitchen; a persistent "hud" can
// restart; the kitchen's exit waits (addTransitions), its mug restarts.
void addSessionGame(Game& g)
{
    addTransitions(g, "\n\tfunc talk():\n\t\trestart_game()\n\t\tprint(\"never: the room restarted\")\n");
    g.write("Audio/door.wav", halfSecondWav());
    g.write("UI/Hud.interface.json", R"({"version":1,"persistent":true,"id":"hud","visible":true,"script":"UI/Hud.sch",
        "objects":[{"id":"restart_button","position":[1,1],"hit_area":{"type":"rectangle","position":[0,0],"size":[4,4]}}]})");
    g.write("UI/Hud.sch", "interface:\n\tfunc init():\n\t\tprint(\"hud init\")\n\n"
                          "object restart_button:\n\tfunc click():\n\t\trestart_game()\n\t\tprint(\"never: the hud restarted\")\n");
    g.write("Scripts/Session.sch", R"(var starts: int = 0

func start_game():
	starts += 1
	print("start " + str(starts) + " score " + str(score))
	change_room(kitchen, Transition.IMMEDIATE)
	print("started")

func again():
	restart_game()
	print("never: restarted")

func leave():
	quit_game()
	print("never: quit")

func busy():
	award_points(5)
	play_sound("door", True)
	spawn say("Talking.")
	fade_out(5.0)

func preferences():
	set_volume(AudioBus.MUSIC, 0.25)
	set_volume(AudioBus.SPEECH, 0.5)
	set_speech_speed(7.0)
	set_speech_auto_advance(False)
	set_speech_text_enabled(False)

func walk_away():
	change_room(garden)
	print("never: walked away")
)");
    g.write("Game.game.json", R"({ "version": 1, "id": "kitchen_game", "program": "Scripts/Game.schb",
  "global_scripts": ["Scripts/Global.sch", "Scripts/Interface.sch", "Scripts/Session.sch"],
  "rooms": ["Rooms/Kitchen.room.json", "Rooms/Garden.room.json"],
  "interfaces": ["UI/Hud.interface.json"], "audio": [{"id": "door", "file": "Audio/door.wav"}] })");
    g.build();
    g.runtime.reset(); // The GameSession makes its own.
}

struct Session {
    Game& g;
    std::unique_ptr<GameSession> session;

    explicit Session(Game& owner, TextureCache* textures = nullptr, ResourceCache<Image>* images = nullptr,
                     Window* window = nullptr)
        : g(owner)
    {
        auto created = GameSession::create({.host = &g.host, .natives = &*g.natives, .assets = g.locator.get(),
                                            .game = asset("Game.game.json"), .images = images, .textures = textures,
                                            .window = window, .presentation = {.virtualResolution = {640, 360}},
                                            .saveDirectory = path::join(owner.root, "Saves")});
        if (!created) std::fprintf(stderr, "%s\n", created.error().message.c_str());
        REQUIRE(created.has_value());
        session = std::move(*created);
    }
    ~Session()
    {
        session.reset();
        g.host.stopAll();
    }
    AdventureRuntime& runtime() { return session->runtime(); }
    [[nodiscard]] std::int64_t global(std::string_view name) { return runtime().globals()->find(name)->asInt(); }
    void frames(int count = 1, double dt = 0.1)
    {
        for (int i = 0; i < count; ++i) {
            session->update(dt);
            g.host.update(dt);
        }
    }
    void start(std::string_view function)
    {
        REQUIRE(runtime().start(function).has_value());
    }
};

} // namespace

SCHUIMM_TEST(Sessions_RestartStartsAFreshGame)
{
    Game g;
    addSessionGame(g);
    Session s(g);
    // create() starts the game: the hud's init, then start_game().
    s.frames(2, 0.0);
    CHECK_EQ(g.joined(), std::string("hud init\nstart 1 score 0\nkitchen init 1 entry False\nstarted\nkitchen ready\n"));
    // From a global function, with a game running: speech, a looping sound, a room fade, points.
    s.start("busy");
    s.frames(3, 0.1);
    CHECK_EQ(s.runtime().context().speechLineCount(), 1u);
    CHECK_EQ(s.runtime().audio().playbackCount(), 1u);
    CHECK(s.runtime().context().roomFade().amount > 0.0f);
    CHECK_EQ(s.global("score"), 5);
    const script::ObjectRef oldKitchen = s.runtime().context().findRoom("kitchen")->handle;
    const script::ObjectRef oldHud = s.runtime().interfaceScene("hud")->handle();
    s.start("again");
    s.frames(1, 0.0);
    CHECK_EQ(s.runtime().sessionRequest(), AdventureContext::SessionRequest::Restart);
    s.frames(2, 0.0);
    // A fresh game: globals, rooms, interfaces and their init(), nothing left of the old one.
    CHECK_EQ(s.session->restarts(), 1u);
    CHECK_EQ(g.joined(), std::string("hud init\nstart 1 score 0\nkitchen init 1 entry False\nstarted\nkitchen ready\n"));
    CHECK_EQ(s.global("score"), 0);
    CHECK_EQ(s.runtime().sessionRequest(), AdventureContext::SessionRequest::None);
    CHECK_EQ(s.runtime().context().speechLineCount(), 0u);
    CHECK_EQ(s.runtime().audio().playbackCount(), 0u);
    CHECK(s.runtime().context().roomFade().amount == 0.0f);
    // Old references do not resolve in the new game.
    CHECK(s.runtime().context().findRoom("kitchen")->handle != oldKitchen);
    CHECK(s.runtime().interfaceScene("hud")->handle() != oldHud);
    CHECK(!s.runtime().context().resolve(script::Value::fromInterface(oldHud)).has_value());
    // From a room's handler and from an interface's: the caller does not continue.
    g.handled(s.runtime().dispatchObject("mug", "talk"));
    s.frames(3, 0.0);
    CHECK_EQ(s.session->restarts(), 2u);
    InterfaceScene* hud = s.runtime().interfaceScene("hud");
    g.handled(hud->dispatch(hud->object("restart_button"), "click"));
    s.frames(3, 0.0);
    CHECK_EQ(s.session->restarts(), 3u);
    const std::string text = g.joined();
    CHECK(!text.contains("never"));
    CHECK(text.contains("start 1 score 0"));
    // In the middle of a transition (the kitchen's exit() waits).
    s.start("walk_away");
    s.frames(2, 0.1);
    CHECK(s.runtime().isTransitioning());
    s.start("again");
    s.frames(3, 0.1);
    CHECK_EQ(s.session->restarts(), 4u);
    CHECK(!s.runtime().isTransitioning());
    CHECK_EQ(s.runtime().activeRoom()->resource().id, std::string("kitchen"));
    s.frames(5, 0.1);
    CHECK(!g.joined().contains("never"));
    CHECK(s.session->failure() == std::nullopt);
}

SCHUIMM_TEST(Sessions_RestartKeepsThePlayersPreferences)
{
    Game g;
    addSessionGame(g);
    Session s(g);
    s.frames(2, 0.0);
    s.start("preferences");
    s.frames(1, 0.0);
    s.start("again");
    s.frames(3, 0.0);
    REQUIRE(s.session->restarts() == 1u);
    const AdventureRuntime::Preferences kept = s.runtime().preferences();
    CHECK(kept.busVolumes[static_cast<std::size_t>(ScriptAudioBus::Music)] == 0.25f);
    CHECK(kept.busVolumes[static_cast<std::size_t>(ScriptAudioBus::Speech)] == 0.5f);
    CHECK(kept.busVolumes[static_cast<std::size_t>(ScriptAudioBus::Master)] == 1.0f);
    CHECK(kept.speech.speed == 7.0);
    CHECK(!kept.speech.autoAdvance);
    CHECK(!kept.speech.text);
    CHECK(kept.speech.voice);
}

SCHUIMM_TEST(Sessions_QuitStopsTheGame)
{
    Game g;
    addSessionGame(g);
    Session s(g);
    s.frames(2, 0.0);
    (void)g.joined();
    // Quitting wins over a restart asked for in the same update; neither caller continues.
    s.start("again");
    s.start("leave");
    s.start("again");
    s.frames(1, 0.0);
    CHECK_EQ(s.runtime().sessionRequest(), AdventureContext::SessionRequest::Quit);
    s.frames(3, 0.1);
    CHECK(s.session->quitRequested());
    CHECK_EQ(s.session->restarts(), 0u);
    CHECK(g.joined().empty());
    // The game no longer advances.
    s.start("busy");
    s.frames(3, 0.1);
    CHECK(s.runtime().context().roomFade().amount == 0.0f);
}

SCHUIMM_TEST(Sessions_RepeatedRestartsLeaveNothingBehind)
{
    Game g;
    addSessionGame(g);
    Session s(g);
    s.frames(2, 0.0);
    const std::size_t coroutines = g.host.activeCount();
    for (int i = 0; i < 20; ++i) {
        s.start("busy");
        s.frames(2, 0.1);
        s.start("again");
        s.frames(3, 0.0);
    }
    CHECK_EQ(s.session->restarts(), 20u);
    CHECK_EQ(g.host.activeCount(), coroutines);
    CHECK_EQ(s.runtime().context().speechLineCount(), 0u);
    CHECK_EQ(s.runtime().context().pendingWalks(), 0u);
    CHECK_EQ(s.runtime().context().pendingPlaybacks(), 0u);
    CHECK_EQ(s.runtime().audio().playbackCount(), 0u);
    CHECK(s.session->failure() == std::nullopt);
}

SCHUIMM_TEST(Sessions_AFailingLifecycleHandlerStopsTheGame)
{
    Game g;
    addSessionGame(g);
    g.write("Rooms/Garden.sch", "room:\n\tfunc init():\n\t\twait(0.1)\n");
    g.build();
    Session s(g);
    s.frames(2, 0.0);
    s.start("walk_away");
    s.frames(10, 0.1);
    REQUIRE(s.session->failure().has_value());
    CHECK(s.session->failure()->contains("init()"));
    // A restart (the host's choice) starts the game again.
    REQUIRE(s.session->restart().has_value());
    CHECK(s.session->failure() == std::nullopt);
    s.frames(2, 0.0);
    CHECK_EQ(s.runtime().activeRoom()->resource().id, std::string("kitchen"));
}

SCHUIMM_TEST(Sessions_DrawTheRoomThenTheOverlay)
{
    test::FakeRenderer renderer;
    Game g;
    addSessionGame(g);
    ResourceCache<Image> images(*g.locator, loadImage);
    TextureCache textures(renderer, images);
    Session s(g, &textures, &images);
    s.frames(2, 0.0);
    s.session->camera().setPosition({100, 50});
    REQUIRE(s.session->draw(renderer).has_value());
    // The room's sprites in the camera's view, then the overlay in screen space.
    REQUIRE(!renderer.sprites.empty());
    CHECK(!(renderer.lastSpriteView == Transform2D::identity()));
    CHECK(renderer.view() == Transform2D::identity());
    const int created = renderer.texturesCreated;
    REQUIRE(s.session->draw(renderer).has_value());
    CHECK_EQ(renderer.texturesCreated, created); // Prepared once per room.
    // Released with the graphics; a restart prepares them again.
    s.session->releaseGraphics();
    s.start("again");
    s.frames(3, 0.0);
    renderer.sprites.clear();
    REQUIRE(s.session->draw(renderer).has_value());
    CHECK(!renderer.sprites.empty());
}

SCHUIMM_TEST(Runtime_TwoEntitiesCannotShareAnId)
{
    Game g;
    const auto fails = [&](std::string_view message) {
        auto built = compileGame(*g.locator, asset("Game.game.json"));
        if (built || !built.error().message.contains(message)) {
            std::fprintf(stderr, "  got: %s\n", built ? "success" : built.error().message.c_str());
            return false;
        }
        return true;
    };
    // An object of the garden with the id of a kitchen object.
    g.write("Rooms/Garden.room.json", R"({ "version": 1, "id": "garden", "size": { "width": 400, "height": 300 },
        "script": "Rooms/Garden.sch", "objects": [ { "id": "mug", "position": [5, 5] } ] })");
    CHECK(fails("object 'mug' (Rooms/Garden.room.json) has the same id as object 'mug' (Rooms/Kitchen.room.json)"));
    // An actor with the id of an object.
    g.write("Rooms/Garden.room.json", R"({ "version": 1, "id": "garden", "size": { "width": 400, "height": 300 },
        "script": "Rooms/Garden.sch", "actors": [ { "id": "oven", "actor": "Actors/Cook.actor.json", "position": [5, 5] } ] })");
    CHECK(fails("actor 'oven' (Rooms/Garden.room.json) has the same id as object 'oven' (Rooms/Kitchen.room.json)"));
    // A recurring actor must be the same actor.
    g.write("Actors/Other.actor.json", cookActor);
    g.write("Rooms/Garden.room.json", R"({ "version": 1, "id": "garden", "size": { "width": 400, "height": 300 },
        "script": "Rooms/Garden.sch", "actors": [ { "id": "cook", "actor": "Actors/Other.actor.json", "position": [5, 5] } ] })");
    CHECK(fails("actor 'cook' (Rooms/Garden.room.json) uses the actor resource 'Actors/Other.actor.json', but actor 'cook' "
                "(Rooms/Kitchen.room.json) uses 'Actors/Cook.actor.json'"));
    g.write("Rooms/Garden.room.json", gardenRoom);
    // An item, an interface and an interface object.
    addPersistentEntities(g);
    g.write("Items/Cup.item.json", R"({"version":1,"id":"panel","sprite":"Art/sheet.png"})");
    CHECK(fails("interface 'panel' (UI/Panel.interface.json) has the same id as item 'panel' (Items/Cup.item.json)"));
    g.write("Items/Cup.item.json", R"({"version":1,"id":"oven","sprite":"Art/sheet.png"})");
    CHECK(fails("item 'oven' (Items/Cup.item.json) has the same id as object 'oven' (Rooms/Kitchen.room.json)"));
    g.write("Items/Cup.item.json", R"({"version":1,"id":"cup","sprite":"Art/sheet.png"})");
    g.write("UI/Panel.interface.json",
            R"({"version":1,"persistent":true,"id":"panel","objects":[{"id":"cook_2","position":[1,2],"sprite":"Art/sheet.png"}]})");
    CHECK(fails("interface object 'cook_2' (UI/Panel.interface.json) has the same id as actor 'cook_2' (Rooms/Kitchen.room.json)"));
    // A keyword as an id is a diagnostic of the compiler.
    g.write("UI/Panel.interface.json",
            R"({"version":1,"persistent":true,"id":"panel","objects":[{"id":"while","position":[1,2],"sprite":"Art/sheet.png"}]})");
    auto keyword = compileGame(*g.locator, asset("Game.game.json"));
    REQUIRE(keyword.has_value());
    CHECK(!(*keyword)->result.success);
    CHECK(script::formatDiagnostics((*keyword)->result)
              .contains("'while' (interface object 'while' (UI/Panel.interface.json)) cannot be used as a script identifier."));
}

SCHUIMM_TEST(Runtime_ScriptDeclarationsCannotReuseAnAuthoredId)
{
    Game g;
    g.write("Scripts/Interface.sch", concat(interfaceScript, "\nvar oven: int = 0\n\nfunc cook():\n\tpass\n"));
    auto built = compileGame(*g.locator, asset("Game.game.json"));
    REQUIRE(built.has_value());
    CHECK(!(*built)->result.success);
    const std::string text = script::formatDiagnostics((*built)->result);
    CHECK(text.contains("Global variable 'oven' has the same name as an authored identifier."));
    CHECK(text.contains("'oven' is the authored identifier of object 'oven' (Rooms/Kitchen.room.json)"));
    CHECK(text.contains("Function 'cook' has the same name as an authored identifier."));
}

SCHUIMM_TEST(Runtime_AuthoredIdentifiersNameTheEntityThatExistsNow)
{
    Game g;
    g.write("Scripts/Interface.sch", concat(interfaceScript, R"(
var captured_cook: actor
var captured_mug: object

func capture():
	captured_cook = cook
	captured_mug = mug

func check():
	print(str(is_valid(cook)) + " " + str(is_valid(mug)) + " " + str(captured_cook == cook) + " " + str(is_valid(captured_cook)))

func persistent():
	print(str(is_valid(cup)) + " " + str(is_valid(panel)) + " " + str(is_valid(panel_button)))
	print(get_name(cup) + " " + str(panel_button == get_interface_object(panel, "panel_button")))
	print(cup == get_item("cup"))

func greet():
	trigger_event(cook, "talk_to")
	set_visible(cook_2, False)
	print(is_visible(get_actor("cook_2")))
)"));
    addPersistentEntities(g);
    g.build();
    g.newSession();
    const auto run = [&](std::string_view function) {
        REQUIRE(g.runtime->start(function).has_value());
        g.frames(3);
    };
    // No room yet: the room's entities do not exist (two null references are equal); the
    // persistent ones do.
    run("check");
    run("persistent");
    CHECK_EQ(g.joined(), std::string("False False True False\nTrue True True\ncup True\nTrue\n"));
    g.enter("Rooms/Kitchen.room.json");
    run("capture");
    run("check");
    run("greet");
    CHECK_EQ(g.joined(), std::string("True True True True\nGood morning!\nconversations 1\nFalse\n"));
    // The garden has a cook too (the same actor), but a new instance; it has no mug.
    g.enter("Rooms/Garden.room.json");
    run("check");
    run("persistent");
    CHECK_EQ(g.joined(), std::string("True False False False\nTrue True True\ncup True\nTrue\n"));
    // A new kitchen: new entities. The captured references stay stale.
    g.enter("Rooms/Kitchen.room.json");
    run("check");
    CHECK_EQ(g.joined(), std::string("True True False False\n"));
    REQUIRE(g.runtime->start("capture").has_value());
    g.frames();
    g.runtime->leaveRoom();
    run("check");
    CHECK_EQ(g.joined(), std::string("False False False False\n"));
}

// --- Text objects (Text.md) -----------------------------------------------------------------

namespace {

constexpr std::string_view fontsSetting = R"("fonts": [{"id": "ui", "file": "Fonts/Noto.ttf", "size": 20},
                                                    {"id": "big", "file": "Fonts/Noto.ttf", "size": 40}])";

// The kitchen with a text object "label" (and the mug and oven), and the game's fonts.
void addTextObjects(Game& g, std::string_view labelText = R"("value": "Hello", "font": "ui")")
{
    auto font = fs::readFile(path::join(SCHUIMM_DEMO_ASSET_DIR, "Fonts/NotoSans-Regular.ttf"));
    REQUIRE(font.has_value());
    g.write("Fonts/Noto.ttf", *font);
    std::string kitchen(kitchenRoom);
    kitchen.replace(kitchen.find(R"({ "id": "oven")"), 0,
                    concat(R"({ "id": "label", "position": [100, 200], "text": {)", labelText, R"(} }, )"));
    g.write("Rooms/Kitchen.room.json", kitchen);
    g.write("Game.game.json", gameWithSettings(fontsSetting));
}

// The width the label's text has with font size `size`, as the engine lays it out.
float layoutWidth(Game& g, std::string_view text, int size = 20, TextBlockSettings settings = {})
{
    auto face = loadFontFace(*g.locator, asset("Fonts/Noto.ttf"));
    REQUIRE(face.has_value());
    auto metrics = GlyphMetricsCache::create(std::make_shared<const FontFace>(std::move(*face)), size);
    REQUIRE(metrics.has_value());
    return layoutTextBlock(**metrics, text, settings).size.x;
}

} // namespace

SCHUIMM_TEST(Runtime_TheBuildChecksFontsAndTextObjects)
{
    Game g;
    addTextObjects(g, R"("value": "Hello", "font": "missing")");
    auto unknown = compileGame(*g.locator, asset("Game.game.json"));
    REQUIRE(!unknown.has_value());
    CHECK(unknown.error().message.contains("Rooms/Kitchen.room.json: objects[1] ('label'): text.font: unknown font 'missing'"));
    // Font resources: a file that is no font, a size out of range, a duplicate id.
    addTextObjects(g);
    g.write("Fonts/Noto.ttf", "not a font");
    auto broken = compileGame(*g.locator, asset("Game.game.json"));
    REQUIRE(!broken.has_value());
    CHECK(broken.error().message.contains("Game.game.json: fonts[0].file:"));
    const auto decode = [](std::string_view fonts) {
        return decodeGameResource(bytesOf(gameWithSettings(fonts)), "Game.game.json");
    };
    CHECK(decode(R"("fonts": [{"id": "ui", "file": "a.ttf", "size": 0}])").error().message.contains("fonts[0].size"));
    CHECK(decode(R"("fonts": [{"id": "ui", "file": "a.ttf", "size": 257}])").error().message.contains("fonts[0].size"));
    CHECK(decode(R"("fonts": [{"id": "ui", "file": "a.ttf", "size": 9}, {"id": "ui", "file": "b.ttf", "size": 9}])")
              .error()
              .message.contains("duplicate"));
    CHECK(decode(R"("fonts": [{"id": "ui", "size": 9}])").error().message.contains("fonts[0].file"));
    CHECK(decode(concat(fontsSetting, R"(, "speech": {"font": "none"})")).error().message.contains("speech.font: unknown font 'none'"));
    CHECK(decode(concat(fontsSetting, R"(, "speech": {"speed": 0})")).error().message.contains("speech.speed"));
    CHECK(decode(concat(fontsSetting, R"(, "speech": {"margin": -1})")).error().message.contains("speech.margin"));
    CHECK(decode(concat(fontsSetting, R"(, "speech": {"auto_advance": "yes"})")).error().message.contains("speech.auto_advance"));
    auto speech = decode(concat(fontsSetting, R"(, "speech": {"font": "big", "color": "#FFFFFF", "outline_color": "#000000",
        "outline_width": 2, "max_width": 600, "margin": 20, "speed": 20, "auto_advance": false})"));
    REQUIRE(speech.has_value());
    CHECK(speech->speech.font == std::optional<std::string>("big"));
    CHECK(!speech->speech.autoAdvance);
    CHECK(speech->speech.maxWidth == 600.0f);
    // An entity's speech font must be declared too.
    addTextObjects(g);
    g.write("Actors/Cook.actor.json", concat(cookActor.substr(0, cookActor.size() - 1), R"(, "speech": {"font": "gone"}})"));
    auto badSpeechFont = compileGame(*g.locator, asset("Game.game.json"));
    REQUIRE(!badSpeechFont.has_value());
    CHECK(badSpeechFont.error().message.contains("Actors/Cook.actor.json: speech.font: unknown font 'gone'"));
    g.write("Actors/Cook.actor.json", cookActor);
    auto good = decode(fontsSetting);
    REQUIRE(good.has_value());
    REQUIRE(good->fonts.size() == 2);
    CHECK_EQ(good->fonts[1].size, 40);
    CHECK(good->findFont("big") == &good->fonts[1]);
    CHECK(good->findFont("none") == nullptr);
}

SCHUIMM_TEST(Runtime_TextObjectsAreMeasuredRightAfterAChange)
{
    Game g;
    g.write("Scripts/Interface.sch", concat(interfaceScript, R"(
func measure():
	print(get_width(label))
	set_text(label, "Hello there, all of you")
	print(get_width(label))
	set_text_max_width(label, 120)
	print(get_height(label))
	set_visible(label, False)
	print(get_height(label))
	set_text(label, "")
	print(get_size(label))
	set_text(label, "Hi")
	set_text_font(label, "big")
	print(get_width(label))
	print(get_text(label) + " " + get_text_font(label))

func style():
	set_text_color(label, "#ff000080")
	set_text_outline_color(label, "#00FF00")
	set_text_outline_width(label, 3)
	set_text_line_spacing(label, 6.5)
	set_text_horizontal_alignment(label, HorizontalAlignment.RIGHT)
	set_text_vertical_alignment(label, VerticalAlignment.BOTTOM)
	print(get_text_color(label) + " " + get_text_outline_color(label) + " " + str(get_text_outline_width(label)))
	print(get_text_line_spacing(label))
	print(get_text_horizontal_alignment(label) == HorizontalAlignment.RIGHT)
	print(get_text_vertical_alignment(label) == VerticalAlignment.BOTTOM)
	print(get_hotspot(label) == get_size(label))

func misuse_font():
	set_text_font(label, "nope")

func misuse_color():
	set_text_color(label, "red")

func misuse_outline():
	set_text_outline_width(label, 40)

func misuse_object():
	print(get_text(mug))
)"));
    addTextObjects(g);
    g.build();
    g.newSession();
    g.enter("Rooms/Kitchen.room.json");
    REQUIRE(g.runtime->start("measure").has_value());
    g.frames();
    const auto ceilWidth = [&](std::string_view text, int size = 20, TextBlockSettings settings = {}) {
        return std::to_string(static_cast<int>(std::ceil(layoutWidth(g, text, size, settings))));
    };
    const std::string output = g.joined();
    std::vector<std::string> lines;
    for (std::size_t start = 0, end; (end = output.find('\n', start)) != std::string::npos; start = end + 1) {
        lines.push_back(output.substr(start, end - start));
    }
    REQUIRE(lines.size() == 7);
    CHECK_EQ(lines[0], ceilWidth("Hello"));
    CHECK_EQ(lines[1], ceilWidth("Hello there, all of you"));
    CHECK(std::stoi(lines[2]) > 40); // Wrapped onto several lines of about 27 pixels.
    CHECK_EQ(lines[3], lines[2]);    // Hidden objects measure the same.
    CHECK_EQ(lines[4], std::string("vec2(0.0, 0.0)"));
    CHECK_EQ(lines[5], ceilWidth("Hi", 40));
    CHECK_EQ(lines[6], std::string("Hi big"));

    REQUIRE(g.runtime->start("style").has_value());
    g.frames();
    CHECK_EQ(g.joined(), std::string("#FF000080 #00FF00 3\n6.5\nTrue\nTrue\nTrue\n"));
    for (const auto* function : {"misuse_font", "misuse_color", "misuse_outline", "misuse_object"}) {
        REQUIRE(g.runtime->start(function).has_value());
    }
    g.frames();
    REQUIRE(g.errors.size() == 4);
    CHECK(g.errors[0].message.contains("unknown font 'nope'"));
    CHECK(g.errors[1].message.contains("'red' is not a colour"));
    CHECK(g.errors[2].message.contains("the outline width must be between 0 and 32 pixels, not 40"));
    CHECK(g.errors[3].message.contains("object 'mug' has no text appearance"));
    g.errors.clear();
}

SCHUIMM_TEST(Runtime_TextObjectsArePickedByTheirRectangle)
{
    Game g;
    g.write("Scripts/Interface.sch", concat(interfaceScript, R"(
func lengthen():
	set_text(label, "Hello there")

func empty():
	set_text(label, "")
)"));
    addTextObjects(g, R"("value": "W W", "font": "ui", "horizontal_alignment": "center", "vertical_alignment": "middle")");
    g.build();
    g.newSession();
    g.enter("Rooms/Kitchen.room.json");
    room::RoomInstance& room = *g.runtime->activeRoom();
    const auto label = room.object("label")->handle();
    const auto bounds = room.object("label")->textBounds(room.textMetrics(), {100, 200});
    REQUIRE(bounds.has_value());
    CHECK(std::fabs(bounds->x + bounds->width * 0.5f - 100.0f) < 0.01f); // Centred on its position.
    CHECK(std::fabs(bounds->y + bounds->height * 0.5f - 200.0f) < 0.01f);
    // The space between the two letters picks the text, not what is behind it.
    CHECK(room.entityAt({100, 200}).asReference() == label);
    CHECK(room.entityAt({bounds->x + 0.5f, bounds->y + 0.5f}).asReference() == label);
    CHECK(room.entityAt({bounds->x - 1.0f, 200}).asReference().isNull());
    // A longer text reaches further right.
    const float right = bounds->x + bounds->width;
    CHECK(room.entityAt({right + 20.0f, 200}).asReference().isNull());
    REQUIRE(g.runtime->start("lengthen").has_value());
    g.frames();
    CHECK(room.entityAt({right + 20.0f, 200}).asReference() == label);
    // Empty text has no area.
    REQUIRE(g.runtime->start("empty").has_value());
    g.frames();
    CHECK(room.entityAt({100, 200}).asReference().isNull());
    // Not interactive or hidden: not picked.
    room.object("label")->setVisible(false);
    CHECK(room.entityAt({100, 200}).asReference().isNull());

    // An authored hit area replaces the text rectangle.
    addTextObjects(g, R"("value": "W W", "font": "ui"}, "hit_area": {"type": "rectangle", "position": [-50, -50], "size": [10, 10])");
    g.build();
    g.newSession();
    g.enter("Rooms/Kitchen.room.json");
    room::RoomInstance& shaped = *g.runtime->activeRoom();
    CHECK(shaped.entityAt({55, 155}).asReference() == shaped.object("label")->handle());
    CHECK(shaped.entityAt({105, 205}).asReference().isNull());
}

SCHUIMM_TEST(Runtime_TextObjectsAreDrawnInRoomsAndInterfaces)
{
    test::FakeRenderer renderer;
    Game g;
    addTextObjects(g, R"("value": "Hi", "font": "ui", "color": "#FFFF00", "outline_width": 2)");
    g.write("UI/Panel.interface.json", R"({"version":1,"persistent":true,"id":"panel","visible":true,"position":[10.25,20.5],
       "objects":[{"id":"caption","position":[5.5,3.25],"text":{"value":"Go","font":"big","color":"#FFFFFF80"}}]})");
    for (const bool pixelPerfect : {false, true}) {
        g.write("Game.game.json", gameWithSettings(concat(fontsSetting, R"(, "interfaces": ["UI/Panel.interface.json"], "pixel_perfect": )",
                                                          pixelPerfect ? "true" : "false")));
        g.build();
        g.newSession();
        g.enter("Rooms/Kitchen.room.json");
        ResourceCache<Image> images(*g.locator, loadImage);
        TextureCache textures(renderer, images);
        // The room: the label's outlines (black) under its fill (yellow), at room coordinates.
        renderer.sprites.clear();
        auto prepared = room::RoomTextures::prepare(textures, g.runtime->library().load(asset("Rooms/Kitchen.room.json")).value());
        REQUIRE(prepared.has_value());
        REQUIRE(room::drawRoom(renderer, g.runtime->activeRoom()->drawList(), *prepared, 0, g.runtime->fontLookup(renderer))
                    .has_value());
        std::vector<Sprite> text;
        for (const Sprite& sprite : renderer.sprites) {
            if (sprite.tint != Color::white()) text.push_back(sprite);
        }
        REQUIRE(text.size() == 4);
        CHECK(text[0].tint == Color::black());
        CHECK(text[2].tint == (Color{1, 1, 0, 1}));
        CHECK(text[2].destination.x >= 100.0f);
        CHECK(text[2].destination.y >= 200.0f);
        // The interface: its caption, translucent, at the scene's position (snapped with pixel_perfect).
        renderer.sprites.clear();
        REQUIRE(g.runtime->drawInterfaces(renderer, textures).has_value());
        REQUIRE(renderer.sprites.size() == 2);
        CHECK(renderer.sprites[0].tint == (Color{1, 1, 1, 128.0f / 255.0f}));
        InterfaceScene* scene = g.runtime->interfaceScene("panel");
        REQUIRE(scene != nullptr);
        const auto bounds = scene->textScreenBounds(*scene->object("caption"));
        REQUIRE(bounds.has_value());
        CHECK_EQ(std::floor(bounds->x) == bounds->x, pixelPerfect);
        CHECK(bounds->x == (pixelPerfect ? 16.0f : 15.75f));
        // Picking uses the same rectangle as drawing.
        const auto caption = scene->object("caption")->handle();
        CHECK(g.runtime->context().entityAtScreen({bounds->x + 0.25f, bounds->y + 0.25f}).asReference() == caption);
        CHECK(g.runtime->context().entityAtScreen({bounds->x - 0.25f, bounds->y + 0.25f}).asReference() != caption);
        g.runtime->fonts().releaseDrawingFonts();
    }
}

SCHUIMM_TEST(Interfaces_ScaledTextKeepsItsLayout)
{
    test::FakeRenderer renderer;
    Game g;
    g.write("UI/Panel.interface.json", R"({"version":1,"persistent":true,"id":"panel","visible":true,"position":[10,20],
       "objects":[{"id":"caption","position":[5,3],"scale":[2,3],"text":{"value":"Go","font":"big"}}]})");
    addTextObjects(g, R"("value": "Hi", "font": "ui")");
    g.write("Game.game.json", gameWithSettings(concat(fontsSetting, R"(, "interfaces": ["UI/Panel.interface.json"])")));
    g.build();
    g.newSession();
    g.enter("Rooms/Kitchen.room.json");
    ResourceCache<Image> images(*g.locator, loadImage);
    TextureCache textures(renderer, images);
    InterfaceScene* scene = g.runtime->interfaceScene("panel");
    REQUIRE(scene != nullptr);
    const room::RoomObject& caption = *scene->object("caption");
    const auto layout = scene->textScreenBounds(caption);
    const auto scaled = scene->scaledTextScreenBounds(caption);
    REQUIRE((layout.has_value() && scaled.has_value()));
    // The layout (font size, wrapping) is the authored one; drawing and picking scale it.
    const Vec2 anchor{15, 23};
    CHECK(std::fabs(scaled->width - 2.0f * layout->width) < 1e-4f);
    CHECK(std::fabs(scaled->height - 3.0f * layout->height) < 1e-4f);
    CHECK(std::fabs((scaled->x - anchor.x) - 2.0f * (layout->x - anchor.x)) < 1e-4f);
    CHECK(std::fabs((scaled->y - anchor.y) - 3.0f * (layout->y - anchor.y)) < 1e-4f);
    const auto handle = caption.handle();
    CHECK(g.runtime->context().entityAtScreen({scaled->x + scaled->width - 0.25f, scaled->y + scaled->height - 0.25f})
              .asReference() == handle);
    CHECK(g.runtime->context().entityAtScreen({scaled->x + scaled->width + 0.25f, scaled->y + 0.25f}).asReference() != handle);
    renderer.sprites.clear();
    renderer.spriteViews.clear();
    REQUIRE(g.runtime->drawInterfaces(renderer, textures).has_value());
    REQUIRE(!renderer.sprites.empty());
    // Glyphs laid out unscaled, in a view that scales them about the anchor.
    const Sprite& glyph = renderer.sprites.front();
    CHECK(glyph.destination.x >= layout->x - 1e-4f);
    CHECK(glyph.destination.x + glyph.destination.width <= layout->x + layout->width + 1e-4f);
    const Transform2D& view = renderer.spriteViews.front();
    const Vec2 corner = view.apply({layout->x, layout->y});
    CHECK(std::fabs(corner.x - scaled->x) < 1e-3f);
    CHECK(std::fabs(corner.y - scaled->y) < 1e-3f);
    g.runtime->fonts().releaseDrawingFonts();
}

SCHUIMM_TEST(Runtime_HoverFollowsTextChangesUnderAStillPointer)
{
    Camera2D camera({400, 300});
    camera.setPosition({200, 150}); // Screen and room coordinates coincide.
    Game g({}, &camera);
    g.write("Scripts/Interface.sch", concat(interfaceScript, R"(
func mouse_over_changed(target: entity):
	if is_valid(target):
		print("over " + get_name(target))
	else:
		print("over nothing")

func lengthen():
	set_text(label, "Hi, a much longer text")

func shorten():
	set_text(label, "Hi")
)"));
    addTextObjects(g, R"("value": "Hi", "font": "ui")");
    g.build();
    g.newSession(&camera);
    auto& runtime = *g.runtime;
    runtime.configureInput({400, 300}, {400, 300}, {.virtualResolution = {400, 300}}, true, false);
    g.enter("Rooms/Kitchen.room.json");
    runtime.collectInput(MouseMovedEvent{{160, 210}}); // Right of "Hi".
    g.frames();
    CHECK_EQ(g.joined(), std::string());
    REQUIRE(runtime.start("lengthen").has_value());
    g.frames(2);
    CHECK_EQ(g.joined(), std::string("over label\n"));
    REQUIRE(runtime.start("shorten").has_value());
    g.frames(2);
    CHECK_EQ(g.joined(), std::string("over nothing\n"));
}

// --- Speech (Speech.md) -----------------------------------------------------------------------

namespace {

std::vector<std::byte> halfSecondWav();

// A game with the fonts, speech settings, a talking cook (yellow) and an item that can speak;
// the screen is 640 x 360 and the camera shows room coordinates 1:1.
struct SpeechGame {
    Camera2D camera{{640, 360}};
    std::optional<Game> game;

    explicit SpeechGame(std::string_view script, std::string_view speech = R"("max_width": 300, "margin": 20, "speed": 10)",
                        std::string_view kitchen = {})
    {
        camera.setPosition({320, 180});
        game.emplace(std::string_view{}, &camera);
        Game& g = *game;
        g.write("Scripts/Interface.sch", concat(interfaceScript, "\n", script));
        addTextObjects(g);
        if (!kitchen.empty()) g.write("Rooms/Kitchen.room.json", kitchen);
        g.write("Actors/Cook.actor.json", concat(cookActor.substr(0, cookActor.size() - 1),
                                                  R"(, "speech": {"color": "#FFFF80", "outline_width": 1}})"));
        g.write("Items/Cup.item.json", R"({"version":1,"id":"cup","sprite":"Art/sheet.png","speech":{"color":"#80FFFF"}})");
        g.write("UI/Panel.interface.json",
                R"({"version":1,"persistent":true,"id":"panel","visible":true,"position":[400,300],
                    "objects":[{"id":"panel_button","position":[10,10],"sprite":"Art/sheet.png"}]})");
        g.write("Audio/door.wav", halfSecondWav());
        auto blip = fs::readFile(path::join(SCHUIMM_TEST_ASSET_DIR, "Audio/tone_stereo_22050_quarter.ogg"));
        REQUIRE(blip.has_value());
        g.write("Audio/blip.ogg", *blip);
        g.write("Game.game.json", gameWithSettings(concat(fontsSetting, R"(, "items": ["Items/Cup.item.json"],
            "interfaces": ["UI/Panel.interface.json"], "speech": {"font": "ui", )", speech, R"(},
            "audio": [{"id": "door", "file": "Audio/door.wav"}, {"id": "blip", "file": "Audio/blip.ogg"}])")));
        g.build();
        g.newSession(&camera);
        g.runtime->configureInput({640, 360}, {640, 360}, {.virtualResolution = {640, 360}}, true, false);
        g.enter("Rooms/Kitchen.room.json");
        // Entering a room resets the camera (bounds included); these tests look at the room 1:1.
        camera.setBounds(std::nullopt);
        camera.setPosition({320, 180});
    }

    Game& operator*() { return *game; }
    Game* operator->() { return &*game; }
    std::vector<AdventureContext::SpeechView> views() { return game->runtime->context().speechViews(); }
    void start(std::string_view function)
    {
        REQUIRE(game->runtime->start(function).has_value());
        game->frames(2, 0.0); // Spawned lines start on the following update.
    }
};

} // namespace

SCHUIMM_TEST(Speech_SayWaitsForItsLineAndLinesFollowEachOther)
{
    SpeechGame g(R"(
func conversation():
	say(cook, "Hello.")
	print("first done")
	say(cook_2, "Hi there, cook.")
	print("second done")
	say("Several hours later...", 0.25)
	print("all done")
)");
    g.start("conversation");
    auto views = g.views();
    REQUIRE(views.size() == 1);
    CHECK(views[0].speaker == g->runtime->activeRoom()->actor("cook")->handle());
    CHECK_EQ(views[0].text, std::string("Hello."));
    // 6 characters at 10 per second plus 0.5 s: 1.1 s.
    g->frames(10, 0.1);
    CHECK_EQ(g->joined(), std::string());
    g->frames(2, 0.1);
    CHECK_EQ(g->joined(), std::string("first done\n"));
    const auto second = g.views();
    REQUIRE(second.size() == 1);
    CHECK_EQ(second[0].text, std::string("Hi there, cook."));
    g->frames(21, 0.1); // 15 characters: 2.0 s.
    CHECK_EQ(g->joined(), std::string("second done\n"));
    REQUIRE(g.views().size() == 1);
    CHECK(g.views().at(0).speaker.isNull());
    g->frames(4, 0.1);
    CHECK_EQ(g->joined(), std::string("all done\n"));
    CHECK(g.views().empty());
}

SCHUIMM_TEST(Speech_EverythingCanSpeakAtOnceAndASecondLineReplacesTheFirst)
{
    SpeechGame g(R"(
func chorus():
	spawn say(cook, "One")
	spawn say(mug, "Two")
	spawn say(cup, "Three")
	spawn say(panel_button, "Four")
	spawn say("Five")

func interrupted():
	say(cook, "I was saying...")
	print("not printed")

func interrupt():
	say(cook, "Never mind.", 0.5)
	print("interrupt done")

func speaking():
	print(str(is_speaking()) + " " + str(is_speaking(cook)) + " " + str(is_speaking(oven)))
)");
    g.start("chorus");
    CHECK_EQ(g.views().size(), std::size_t{5});
    g.start("speaking");
    CHECK_EQ(g->joined(), std::string("True True False\n"));
    // A line replaces the same speaker's line; the replaced say() is cancelled.
    g.start("interrupted");
    g.start("interrupt");
    CHECK_EQ(g.views().size(), std::size_t{5});
    g->frames(6, 0.1);
    CHECK_EQ(g->joined(), std::string("interrupt done\n"));
    g->frames(30, 0.1);
    CHECK(g.views().empty());
    CHECK_EQ(g->joined(), std::string());
}

SCHUIMM_TEST(Perspective_ScalesObjectSpeechAndText)
{
    // A constant perspective of 2; the mug's 64 x 64 sprite has its top-left on its position.
    SpeechGame g(R"(
func mug_line():
	spawn say(get_object("mug"), "Mug")

func mug_offset():
	set_speech_offset(get_object("mug"), vec2(0, -20))

func flat_mug():
	set_perspective_scaling(get_object("mug"), False)
)", R"("max_width": 300, "margin": 20, "speed": 10)", R"({ "version": 1, "id": "kitchen", "size": { "width": 400, "height": 300 },
  "script": "Rooms/Kitchen.sch",
  "scale_map": { "type": "linear", "points": [ { "y": 0, "scale": 2 }, { "y": 300, "scale": 2 } ] },
  "objects": [ { "id": "mug", "position": [50, 150], "sprite": "Art/sheet.png", "perspective_scale": true },
               { "id": "label", "position": [100, 260], "text": { "value": "W W", "font": "ui" }, "perspective_scale": true },
               { "id": "oven", "position": [200, 50] } ],
  "actors": [ { "id": "cook", "actor": "Actors/Cook.actor.json", "position": [300, 100] },
              { "id": "cook_2", "actor": "Actors/Cook.actor.json", "position": [300, 200] } ] })");
    room::RoomInstance& room = *g->runtime->activeRoom();
    g.start("mug_line");
    const auto line = [&] {
        const auto views = g.views();
        REQUIRE(views.size() == 1);
        return views[0].bounds;
    };
    // Automatic placement: centred above the scaled artwork (x 50 to 178).
    const RectF automatic = line();
    CHECK(std::fabs(automatic.x + automatic.width * 0.5f - 114.0f) < 1.0f);
    // An offset is scaled like an actor's: 20 pixels up become 40.
    g.start("mug_offset");
    const float scaledBottom = line().y + line().height;
    g.start("flat_mug");
    const float flatBottom = line().y + line().height;
    CHECK(std::fabs(flatBottom - scaledBottom - 20.0f) < 0.5f);
    CHECK(std::fabs(line().x + line().width * 0.5f - 50.0f) < 1.0f);
    // Text objects: the laid-out text scales about the position, for drawing and picking.
    const room::RoomObject& label = *room.object("label");
    const auto authored = label.textBounds(room.textMetrics(), label.position());
    const auto scaled = room.objectTextBounds(label);
    REQUIRE(authored.has_value() && scaled.has_value());
    CHECK(std::fabs(scaled->width - 2.0f * authored->width) < 1e-3f);
    CHECK(std::fabs((scaled->x - 100.0f) - 2.0f * (authored->x - 100.0f)) < 1e-3f);
    CHECK(room.entityAt({scaled->x + 0.5f, scaled->y + 0.5f}).asReference() == label.handle());
    CHECK(room.entityAt({scaled->x - 0.5f, scaled->y + 0.5f}).asReference().isNull());
    bool found = false;
    for (const room::RoomDrawItem& item : room.drawList().items) {
        if (item.text && item.kind == room::RoomDrawKind::Object && &room.objects()[item.index] == &label) {
            CHECK((item.textScale == Vec2{2.0f, 2.0f}));
            CHECK(item.anchor == label.position());
            found = true;
        }
    }
    CHECK(found);
}

SCHUIMM_TEST(Speech_LinesStandAboveTheirSpeakersInsideTheScreen)
{
    SpeechGame g(R"(
func lines():
	spawn say(cook, "Hello.")
	spawn say(panel_button, "Click")
	spawn say(cup, "I am in no scene")

func offsets():
	set_speech_offset(cook, vec2(0, -100))
	print(get_speech_offset(cook))
	print(has_speech_offset(cook))

func automatic():
	clear_speech_offset(cook)
	print(has_speech_offset(cook))

func scaled():
	set_speech_offset(cook, vec2(0, -20))
	set_scale(cook, 2.0)

func unscaled():
	set_scale(cook, 1.0)
	clear_speech_offset(cook)

func turned():
	set_rotation(cook, 90.0)

func turned_offset():
	set_speech_offset(cook, vec2(0, -20))

func unturned():
	set_rotation(cook, 0.0)
	clear_speech_offset(cook)

func anchored():
	set_speech_position(cook, vec2(300, 200), SpeechSpace.SCREEN)
	set_narration_position(vec2(100, 300), SpeechSpace.ROOM)
	spawn say("Narrator")

func long_line():
	say(cook_2, "This line is far too long to fit on one line of three hundred pixels, so it wraps onto several.")
)");
    g.start("lines");
    const auto find = [&](std::string_view text) {
        for (const auto& view : g.views()) {
            if (view.text == text) return view.bounds;
        }
        CHECK(!"no such line");
        return RectF{};
    };
    // The cook's frame is 16 x 32 with its feet at (100, 100): the line stands centred above it.
    RectF cook = find("Hello.");
    CHECK(std::fabs(cook.x + cook.width * 0.5f - 100.0f) < 1.0f);
    CHECK(std::fabs(cook.y + cook.height - 62.0f) < 1.0f);
    // The panel's button (8 x 8 sprite image area of the sheet's 64 x 64) is at (410, 310):
    // above it, but moved inside the bottom margin? It fits above.
    const RectF button = find("Click");
    CHECK(button.y + button.height <= 340.0f);
    // An item in no visible scene speaks where lines without a speaker do (upper third).
    const RectF cup = find("I am in no scene");
    CHECK(std::fabs(cup.x + cup.width * 0.5f - 320.0f) < 1.0f);
    CHECK(std::fabs(cup.y + cup.height - 120.0f) < 1.0f);
    // The camera moves and zooms: the line follows the cook on screen; its size stays.
    g.camera.setPosition({300, 180});
    RectF moved = find("Hello.");
    CHECK(std::fabs(moved.x - (cook.x + 20.0f)) < 1.0f);
    CHECK(moved.width == cook.width);
    g.camera.setZoom(2.0f);
    moved = find("Hello.");
    CHECK(moved.width == cook.width); // Speech is not scaled by the zoom.
    g.camera.setZoom(1.0f);
    g.camera.setPosition({320, 180});
    // An explicit offset from the cook's feet.
    g.start("offsets");
    CHECK_EQ(g->joined(), std::string("vec2(0.0, -100.0)\nTrue\n"));
    cook = find("Hello.");
    CHECK(cook.y == 20.0f); // The anchor 100 - 100 = 0 would put it off screen: pushed below the top margin.
    g.start("automatic");
    CHECK_EQ(g->joined(), std::string("False\n"));
    CHECK(std::fabs(find("Hello.").y + find("Hello.").height - 62.0f) < 1.0f);
    // An actor's offset grows with its effective scale; the text keeps its size.
    const float width = find("Hello.").width;
    g.start("scaled");
    CHECK(std::fabs(find("Hello.").y + find("Hello.").height - 60.0f) < 1.0f); // 100 - 20 x 2.
    CHECK(find("Hello.").width == width);
    g.start("unscaled");
    // A turned speaker: above its turned artwork (16 x 32 from (100, 100) turned clockwise is
    // x 100 to 132, y 92 to 108); the text stays upright and keeps its size.
    g.start("turned");
    RectF turned = find("Hello.");
    CHECK(std::fabs(turned.x + turned.width * 0.5f - 116.0f) < 1.0f);
    CHECK(std::fabs(turned.y + turned.height - 86.0f) < 1.0f);
    CHECK(turned.width == width);
    // An explicit offset is never turned: straight above the feet.
    g.start("turned_offset");
    turned = find("Hello.");
    CHECK(std::fabs(turned.x + turned.width * 0.5f - 100.0f) < 1.0f);
    CHECK(std::fabs(turned.y + turned.height - 80.0f) < 1.0f);
    g.start("unturned");
    // Explicit positions.
    g.start("anchored");
    cook = find("Hello.");
    CHECK(std::fabs(cook.x + cook.width * 0.5f - 300.0f) < 1.0f);
    CHECK(std::fabs(cook.y + cook.height - 200.0f) < 1.0f);
    const RectF narrator = find("Narrator");
    CHECK(std::fabs(narrator.x + narrator.width * 0.5f - 100.0f) < 1.0f);
    // A long line wraps at the game's maximum width and stays inside the margins.
    g.start("long_line");
    const RectF wrapped = find("This line is far too long to fit on one line of three hundred pixels, so it wraps onto several.");
    CHECK(wrapped.width <= 300.0f);
    CHECK(wrapped.height > 40.0f);
    CHECK(wrapped.x >= 20.0f);
    CHECK(wrapped.y >= 20.0f);
}

SCHUIMM_TEST(Speech_TheScreenNarrowsTheMaximumWidthAndPushesLinesInside)
{
    SpeechGame g(R"(
func edge():
	set_position(cook, vec2(5, 340))
	spawn say(cook, "Right at the edge of the screen, and long enough to wrap twice or more.")
)", R"("max_width": 1000, "margin": 30)");
    g.start("edge");
    const auto views = g.views();
    REQUIRE(views.size() == 1);
    CHECK(views[0].bounds.width <= 640.0f - 60.0f);
    CHECK(views[0].bounds.x == 30.0f); // Pushed right of the margin.
    CHECK(views[0].bounds.y + views[0].bounds.height <= 330.0f);
}

SCHUIMM_TEST(Speech_TimingSpeedAndManualAdvancement)
{
    SpeechGame g(R"(
func timed():
	say(cook, "Twenty characters !!", 0.3)
	print("explicit")
	set_speech_speed(40)
	say(cook, "Twenty characters !!")
	print("faster")

func manual():
	set_speech_auto_advance(False)
	print(get_speech_auto_advance())
	say(cook, "Wait for me.")
	print("skipped")
	set_speech_auto_advance(True)
	say(cook, "Two", 0.2)
	print("timed again")

func skip_all():
	skip_speech()

func skip_cook():
	skip_speech(cook)

func skip_nobody():
	skip_speech()
	skip_speech(oven)

func bad_speed():
	set_speech_speed(0)

func bad_duration():
	say(cook, "x", -1.0)
)");
    g.start("skip_nobody"); // Harmless without speech.
    g.start("timed");
    g->frames(3, 0.1);
    CHECK_EQ(g->joined(), std::string("explicit\n"));
    g->frames(10, 0.1); // 20 / 40 + 0.5 = 1.0 s.
    CHECK_EQ(g->joined(), std::string());
    g->frames(2, 0.1);
    CHECK_EQ(g->joined(), std::string("faster\n"));
    // Manual advancement: a line stays until skipped, then the next one is timed again.
    g.start("manual");
    g->frames(100, 0.1);
    CHECK_EQ(g->joined(), std::string("False\n"));
    g.start("skip_cook");
    g->frames(1, 0.0);
    CHECK_EQ(g->joined(), std::string("skipped\n"));
    g->frames(3, 0.1);
    CHECK_EQ(g->joined(), std::string("timed again\n"));
    g.start("bad_speed");
    g.start("bad_duration");
    REQUIRE(g->errors.size() == 2);
    CHECK(g->errors[0].message.contains("the speed must be between 1 and 1000"));
    CHECK(g->errors[1].message.contains("the duration must be a finite number of seconds"));
    g->errors.clear();
}

SCHUIMM_TEST(Speech_OneSkipEndsOnlyTheLinesSpeakingNow)
{
    SpeechGame g(R"(
func conversation():
	say(cook, "First")
	say(cook, "Second")
	print("both done")

func skip_all():
	skip_speech()
)");
    g.start("conversation");
    g.start("skip_all");
    g->frames(1, 0.0);
    const auto next = g.views();
    REQUIRE(next.size() == 1);
    CHECK_EQ(next[0].text, std::string("Second"));
    g.start("skip_all");
    g->frames(1, 0.0);
    CHECK_EQ(g->joined(), std::string("both done\n"));
}

SCHUIMM_TEST(Speech_CancellingOrLosingTheSpeakerEndsOnlyItsLine)
{
    SpeechGame g(R"(
var talk: coroutine

func start_talk():
	talk = spawn say(cook, "Mine")
	spawn say(cook_2, "Yours")
	spawn say(cup, "The cup goes everywhere")

func stop_talk():
	cancel(talk)
)");
    const auto tokens = script::CompletionToken::liveCount();
    g.start("start_talk");
    CHECK_EQ(g.views().size(), std::size_t{3});
    g.start("stop_talk");
    g->frames(1, 0.0);
    auto views = g.views();
    REQUIRE(views.size() == 2);
    CHECK_EQ(views[0].text, std::string("Yours"));
    // Leaving the room ends its entities' lines; the item's line goes on.
    g->enter("Rooms/Garden.room.json");
    views = g.views();
    REQUIRE(views.size() == 1);
    CHECK_EQ(views[0].text, std::string("The cup goes everywhere"));
    g->frames(40, 0.1);
    CHECK(g.views().empty());
    CHECK_EQ(script::CompletionToken::liveCount(), tokens);
}

SCHUIMM_TEST(Speech_LooksComeFromTheGameTheResourceAndTheScript)
{
    test::FakeRenderer renderer;
    SpeechGame g(R"(
func looks():
	print(get_speech_color(cook) + " " + get_speech_color(oven) + " " + get_speech_color(cup))
	print(str(get_speech_outline_width(cook)) + " " + str(get_speech_outline_width(oven)) + " " + get_speech_font(oven))
	set_speech_color(oven, "#FF8080")
	set_speech_font(oven, "big")
	set_speech_outline_color(cup, "#0000FF")
	set_speech_outline_width(oven, 0)
	print(get_speech_color(oven) + " " + get_speech_font(oven) + " " + get_speech_outline_color(cup))

func speak():
	spawn say(cook, "Yellow")
	spawn say(oven, "Red")

func bad_font():
	set_speech_font(cook, "nope")
)");
    g.start("looks");
    CHECK_EQ(g->joined(), std::string("#FFFF80 #FFFFFF #80FFFF\n1 2 ui\n#FF8080 big #0000FF\n"));
    g.start("speak");
    g->runtime->drawSpeech(renderer);
    bool yellow = false;
    bool red = false;
    for (const Sprite& sprite : renderer.sprites) {
        yellow = yellow || sprite.tint == (Color{1.0f, 1.0f, 128.0f / 255.0f, 1.0f});
        red = red || sprite.tint == (Color{1.0f, 128.0f / 255.0f, 128.0f / 255.0f, 1.0f});
    }
    CHECK(yellow);
    CHECK(red);
    g.start("bad_font");
    REQUIRE(g->errors.size() == 1);
    CHECK(g->errors[0].message.contains("unknown font 'nope'"));
    g->errors.clear();
    // A room entity's settings go with it; an item keeps its own.
    g->enter("Rooms/Garden.room.json");
    g->enter("Rooms/Kitchen.room.json");
    g.start("looks");
    CHECK_EQ(g->joined(), std::string("#FFFF80 #FFFFFF #80FFFF\n1 2 ui\n#FF8080 big #0000FF\n"));
    g->runtime->fonts().releaseDrawingFonts();
}

// --- Sounds (Audio.md) ------------------------------------------------------------------------

namespace {

// Renders the device by hand, so tests decide when the audio thread runs.
class ManualAudioBackend final : public AudioBackend {
public:
    Status start(RenderCallback callback, void* user) override
    {
        callback_ = callback;
        user_ = user;
        return {};
    }
    void stop() override { callback_ = nullptr; }
    int sampleRate() const override { return 22050; }
    std::string backendName() const override { return "Manual"; }
    std::string deviceName() const override { return "test"; }
    // Renders `frames` frames; returns the loudest sample.
    float render(std::uint32_t frames)
    {
        std::vector<float> out(frames * 2);
        if (callback_ != nullptr) callback_(user_, out.data(), frames);
        float peak = 0.0f;
        for (const float sample : out) peak = std::max(peak, std::abs(sample));
        return peak;
    }

private:
    RenderCallback callback_ = nullptr;
    void* user_ = nullptr;
};

// A mono WAV at 8000 Hz of `frames` frames.
std::vector<std::byte> monoWav(std::uint32_t frames)
{
    std::vector<std::byte> out;
    const auto u32 = [&](std::uint32_t v) {
        for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
    };
    const auto u16 = [&](std::uint16_t v) {
        out.push_back(static_cast<std::byte>(v & 0xFF));
        out.push_back(static_cast<std::byte>(v >> 8));
    };
    const auto tag = [&](const char* t) {
        for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::byte>(t[i]));
    };
    tag("RIFF");
    u32(36 + frames * 2);
    tag("WAVE");
    tag("fmt ");
    u32(16);
    u16(1);
    u16(1);
    u32(8000);
    u32(16000);
    u16(2);
    u16(16);
    tag("data");
    u32(frames * 2);
    for (std::uint32_t i = 0; i < frames; ++i) u16(static_cast<std::uint16_t>((i % 40) * 400));
    return out;
}

// A 0.5 s mono WAV at 8000 Hz.
std::vector<std::byte> halfSecondWav() { return monoWav(4000); }

// The kitchen game with recordings: "door" (0.5 s WAV), "blip" (0.25 s Ogg) and "tune" (2 s Ogg).
void addRecordings(Game& g, std::string_view script)
{
    g.write("Audio/door.wav", halfSecondWav());
    for (const auto& [name, file] : {std::pair{"Audio/blip.ogg", "tone_stereo_22050_quarter.ogg"},
                                     std::pair{"Audio/tune.ogg", "tone_stereo_44100_2s.ogg"}}) {
        auto bytes = fs::readFile(path::join(SCHUIMM_TEST_ASSET_DIR, concat("Audio/", file)));
        REQUIRE(bytes.has_value());
        g.write(name, *bytes);
    }
    g.write("Scripts/Interface.sch", concat(interfaceScript, "\n", script));
    g.write("Game.game.json", gameWithSettings(R"("audio": [{"id": "door", "file": "Audio/door.wav"},
        {"id": "blip", "file": "Audio/blip.ogg"}, {"id": "tune", "file": "Audio/tune.ogg"}])"));
    g.build();
}

} // namespace

SCHUIMM_TEST(Sound_ASoundSavedAtItsEndLoadsWithoutTheDevice)
{
    // 4001 frames at 8000 Hz become 11028 frames at the device's 22050 Hz: a little longer than the
    // recording. A playback saved as it ends is at the recording's own end, which a process
    // without audio (or with another device rate) accepts.
    const std::string directory = test::makeScratchDirectory("sound-end");
    REQUIRE(fs::writeFile(path::join(directory, "odd.wav"), monoWav(4001)).has_value());
    const AssetLocator locator = AssetLocator::create(directory).value();
    const std::vector<AudioDefinition> recordings{{"odd", AssetPath::parse("odd.wav").value()}};
    const double length = 4001.0 / 8000.0;

    Logger logger{LogLevel::Off};
    auto backend = std::make_unique<ManualAudioBackend>();
    ManualAudioBackend& manual = *backend;
    auto device = AudioDevice::create(std::move(backend), logger);
    REQUIRE(device.has_value());
    GameAudio heard(locator, recordings, device->get());
    auto played = heard.play("odd", script::noExecutionOwner, {});
    REQUIRE(played.has_value());
    CHECK(heard.isAudible(*played));
    manual.render(12000); // Past the end: the voice ends on the audio thread.
    const auto saved = heard.capture();
    REQUIRE(saved.size() == std::size_t{1});
    CHECK_NEAR(saved[0].position, length, 1e-9);
    CHECK_NEAR(heard.recordingDuration("odd").value(), length, 1e-9);

    GameAudio silent(locator, recordings, nullptr);
    const auto duration = silent.recordingDuration("odd");
    REQUIRE(duration.has_value());
    CHECK_NEAR(*duration, length, 1e-9);
    CHECK(saved[0].position <= *duration + 1e-6);
    REQUIRE(silent.restore(saved[0]).has_value());
}

SCHUIMM_TEST(Sound_PlaybacksAreHandlesThatEndOnTheGameClockWithoutADevice)
{
    Game g;
    addRecordings(g, R"(
var effect: sound
var second: sound

func open_door():
	effect = play_sound("door")
	second = play_sound("door")
	print(effect == second)
	print(is_playing(effect))
	wait(effect)
	print("door open")
	print(is_playing(effect))
	print(get_volume(effect))
	wait(effect)
	print("again at once")

func also_wait():
	wait(effect)
	print("second waiter")

func both():
	wait(play_sound("blip"))
	print("blip done")
)");
    g.newSession();
    REQUIRE(g.runtime->start("open_door").has_value());
    REQUIRE(g.runtime->start("also_wait").has_value());
    g.frames(1, 0.0);
    CHECK_EQ(g.joined(), std::string("False\nTrue\n"));
    g.frames(4, 0.1);
    CHECK_EQ(g.joined(), std::string());
    g.frames(2, 0.1); // 0.5 s: the recording's duration.
    CHECK_EQ(g.joined(), std::string("door open\nFalse\n0.0\nagain at once\nsecond waiter\n"));
    REQUIRE(g.runtime->start("both").has_value());
    g.frames(4, 0.1);
    CHECK_EQ(g.joined(), std::string("blip done\n"));
    CHECK_EQ(g.runtime->audio().playbackCount(), std::size_t{0}); // Ended playbacks are forgotten.
}

SCHUIMM_TEST(Sound_StopPauseLoopAndCancelledWaiters)
{
    Game g;
    addRecordings(g, R"(
var effect: sound
var task: coroutine

func start_effect():
	effect = play_sound("door")

func waiter():
	wait(effect)
	print("ended")

func start_waiter():
	task = spawn waiter()

func stop_waiter():
	cancel(task)

func pause_it():
	pause_sound(effect)
	print(is_playing(effect))
	print(is_paused(effect))

func resume_it():
	resume_sound(effect)

func stop_it():
	stop_sound(effect)

func loop():
	effect = play_sound("blip", True)
	wait(effect)

func misuse():
	var nothing: sound
	stop_sound(nothing)

func unknown():
	var s = play_sound("miss" + "ing") # Computed: only the runtime can check it.

func loud():
	set_volume(effect, 1.5)

func far():
	set_pan(effect, -2.0)
)");
    g.newSession();
    const auto run = [&](std::string_view f) {
        REQUIRE(g.runtime->start(f).has_value());
        g.frames(2, 0.0);
    };
    // Pausing holds the wait; resuming lets the clock run on.
    run("start_effect");
    run("start_waiter");
    run("pause_it");
    CHECK_EQ(g.joined(), std::string("False\nTrue\n"));
    g.frames(10, 0.1);
    CHECK_EQ(g.joined(), std::string());
    run("resume_it");
    g.frames(6, 0.1);
    CHECK_EQ(g.joined(), std::string("ended\n"));
    // Cancelling a waiter leaves the sound playing; stopping completes the remaining waits.
    run("start_effect");
    run("start_waiter");
    run("stop_waiter");
    CHECK(g.runtime->audio().playbackCount() == 1);
    run("start_waiter");
    run("stop_it");
    g.frames(2, 0.0);
    CHECK_EQ(g.joined(), std::string("ended\n"));
    // Errors: waiting for a loop, a null handle, an unknown recording, values out of range.
    run("loop");
    run("misuse");
    run("unknown");
    run("start_effect");
    run("loud");
    run("far");
    REQUIRE(g.errors.size() == 5);
    CHECK(g.errors[0].message.contains("a looping sound never ends by itself"));
    CHECK(g.errors[1].message.contains("the sound reference is null"));
    CHECK(g.errors[2].message.contains("unknown audio 'missing'"));
    CHECK(g.errors[3].message.contains("the volume must be between 0 and 1"));
    CHECK(g.errors[4].message.contains("the pan must be between -1 and 1"));
    g.errors.clear();
}

SCHUIMM_TEST(Sound_PlaybacksStopWithTheirOwner)
{
    Game g;
    addRecordings(g, R"(
var session_sound: sound

func session_loop():
	session_sound = play_sound("tune", True)
	print(is_playing(session_sound))

func check_session():
	print(is_playing(session_sound))
)");
    // The kitchen's room script plays a loop; the room's coroutine waits on a one-shot.
    g.write("Rooms/Kitchen.sch", concat(kitchenScript, R"(
var room_loop: sound

func room_ambience():
	room_loop = play_sound("blip", True)
	wait(play_sound("tune"))
	print("never")
)"));
    g.build();
    g.newSession();
    g.enter("Rooms/Kitchen.room.json");
    REQUIRE(g.runtime->activeRoom()->start("room_ambience").has_value());
    REQUIRE(g.runtime->start("session_loop").has_value());
    g.frames(2, 0.0);
    CHECK_EQ(g.runtime->audio().playbackCount(), std::size_t{3});
    // Leaving the room stops its sounds (and cancels its waits); the session's loop plays on.
    g.enter("Rooms/Garden.room.json");
    g.frames(2, 0.0);
    CHECK_EQ(g.runtime->audio().playbackCount(), std::size_t{1});
    REQUIRE(g.runtime->start("check_session").has_value());
    g.frames(2, 0.0);
    CHECK_EQ(g.joined(), std::string("True\nTrue\n"));
    // The session's end stops it.
    g.runtime.reset();
}

SCHUIMM_TEST(Sound_TheDeviceHearsVolumePanBusesAndStreams)
{
    Logger logger{LogLevel::Error};
    auto backend = std::make_unique<ManualAudioBackend>();
    ManualAudioBackend& manual = *backend;
    auto device = AudioDevice::create(std::move(backend), logger);
    REQUIRE(device.has_value());
    Game g;
    addRecordings(g, R"(
var effect: sound

func start():
	effect = play_sound("door")
	set_volume(effect, 0.25)
	set_pan(effect, 0.5)
	set_volume(AudioBus.EFFECTS, 0.5)
	set_volume(AudioBus.MASTER, 0.75)
	print(str(get_volume(effect)) + " " + str(get_pan(effect)) + " " + str(get_volume(AudioBus.EFFECTS)) + " " + str(get_volume(AudioBus.MASTER)))
	wait(effect)
	print("heard")
)");
    g.newSession(nullptr, device->get());
    REQUIRE(g.runtime->start("start").has_value());
    g.frames(2, 0.0);
    CHECK_EQ(g.joined(), std::string("0.25 0.5 0.5 0.75\n"));
    AudioDevice& audio = **device;
    CHECK_EQ(audio.busVolume(AudioBus::Effects), 0.5f);
    CHECK_EQ(audio.masterVolume(), 0.75f);
    CHECK_EQ(audio.activeVoiceCount(), 1);
    // The playback ends when the device has played it (0.5 s at 22050 Hz), not by the game clock.
    g.frames(10, 0.1);
    CHECK_EQ(g.joined(), std::string());
    manual.render(11025);
    manual.render(100);
    g.frames(2, 0.0);
    CHECK_EQ(g.joined(), std::string("heard\n"));
    // A streamed recording: only a buffer of it is decoded at a time.
    auto streamed = g.runtime->audio().play("tune", g.runtime->sessionOwner(), {.stream = true});
    REQUIRE(streamed.has_value());
    const SoundInstance instance = g.runtime->audio().instance(*streamed);
    REQUIRE(instance.isValid());
    for (int period = 0; period < 50 && audio.state(instance) != PlaybackState::Stopped; ++period) {
        manual.render(2205);
        audio.update();
    }
    CHECK(audio.state(instance) == PlaybackState::Stopped);
    CHECK_EQ(audio.underruns(instance), 0u);
    g.runtime.reset();
    audio.update();
    CHECK_EQ(audio.activeVoiceCount(), 0);
}

SCHUIMM_TEST(Sound_TheBuildChecksRecordings)
{
    Game g;
    const auto fails = [&](std::string_view setting, std::string_view message) {
        g.write("Game.game.json", gameWithSettings(setting));
        auto built = compileGame(*g.locator, asset("Game.game.json"));
        const std::string got = built ? std::string("success") : built.error().message;
        if (!got.contains(message)) {
            std::fprintf(stderr, "  got: %s\n", got.c_str());
            return false;
        }
        return true;
    };
    g.write("Audio/broken.ogg", "not audio");
    g.write("Audio/broken.wav", "not audio");
    CHECK(fails(R"("audio": [{"id": "a", "file": "Audio/missing.ogg"}])", "audio[0] ('a'):"));
    CHECK(fails(R"("audio": [{"id": "a", "file": "Audio/broken.ogg"}])", "audio[0] ('a'): Audio/broken.ogg: not a valid Ogg Vorbis file"));
    CHECK(fails(R"("audio": [{"id": "a", "file": "Audio/broken.wav"}])", "audio[0] ('a'): cannot decode WAV 'Audio/broken.wav'"));
    CHECK(fails(R"("audio": [{"id": "a", "file": "Audio/a.mp3"}])", "audio[0].file: expected a WAV (.wav) or Ogg Vorbis (.ogg) file"));
    CHECK(fails(R"("audio": [{"id": "a", "file": "Audio/a.ogg"}, {"id": "a", "file": "Audio/b.ogg"}])", "duplicate"));
}

// --- Music (Audio.md, "Music") ---------------------------------------------------------------

namespace {

constexpr std::string_view musicScript = R"(
func music(id: string, fade: float):
	play_music(id, fade)

func stop(fade: float):
	stop_music(fade)

func show():
	print("music '" + get_music() + "'")
)";

bool near(float a, float b) { return std::abs(a - b) < 1e-4f; }

} // namespace

SCHUIMM_TEST(Music_OneLoopingTrackThatOutlivesRooms)
{
    Game g;
    addRecordings(g, concat(musicScript, R"(
func theme():
	play_music("tune")

func from_the_start():
	restart_music()
)"));
    g.newSession();
    g.enter("Rooms/Kitchen.room.json");
    MusicPlayer& music = g.runtime->music();
    REQUIRE(g.runtime->start("theme").has_value());
    REQUIRE(g.runtime->start("show").has_value());
    g.frames(1, 0.0);
    CHECK_EQ(g.joined(), std::string("music 'tune'\n"));
    REQUIRE(music.incoming().has_value());
    const script::ObjectRef first = music.incoming()->sound;
    CHECK(near(music.incoming()->gain, 1.0f));
    // It loops (the recording is 2 s long) and plays on in the next room.
    g.frames(30, 0.1);
    g.enter("Rooms/Garden.room.json");
    g.frames(2, 0.1);
    CHECK(g.runtime->audio().isActive(first));
    // Asking for it again (the next room does the same) does not restart it.
    REQUIRE(g.runtime->start("theme").has_value());
    g.frames(1, 0.0);
    CHECK(music.incoming()->sound == first);
    CHECK_EQ(music.voiceCount(), 1);
    // restart_music() starts it again from the beginning.
    REQUIRE(g.runtime->start("from_the_start").has_value());
    g.frames(1, 0.0);
    CHECK(music.incoming()->sound != first);
    CHECK(!g.runtime->audio().isActive(first));
    CHECK_EQ(music.voiceCount(), 1);
    // Stopping at once: no track, no playback left.
    REQUIRE(g.runtime->start("stop", {script::Value::fromFloat(0.0)}).has_value());
    REQUIRE(g.runtime->start("show").has_value());
    g.frames(2, 0.0);
    CHECK_EQ(g.joined(), std::string("music ''\n"));
    CHECK_EQ(music.voiceCount(), 0);
    CHECK_EQ(g.runtime->audio().playbackCount(), std::size_t{0});
}

SCHUIMM_TEST(Music_FadesCrossfadesAndInterruptedTransitions)
{
    Game g;
    addRecordings(g, std::string(musicScript));
    g.newSession();
    MusicPlayer& music = g.runtime->music();
    const auto request = [&](std::string_view id, double fade) {
        REQUIRE(g.runtime->start("music", {script::Value::fromString(std::string(id)), script::Value::fromFloat(fade)}).has_value());
        g.frames(1, 0.0);
    };
    const auto stop = [&](double fade) {
        REQUIRE(g.runtime->start("stop", {script::Value::fromFloat(fade)}).has_value());
        g.frames(1, 0.0);
    };
    // Fade-in from silence.
    request("tune", 1.0);
    CHECK(near(music.incoming()->gain, 0.0f));
    g.frames(5, 0.1);
    CHECK(near(music.incoming()->gain, 0.5f));
    // The same track during its fade-in: the fade goes on undisturbed.
    const script::ObjectRef tune = music.incoming()->sound;
    request("tune", 3.0);
    CHECK(music.incoming()->sound == tune);
    g.frames(5, 0.1);
    CHECK(near(music.incoming()->gain, 1.0f));
    // A crossfade: two voices, one logical track (the new one).
    request("blip", 2.0);
    CHECK_EQ(music.track(), std::string("blip"));
    CHECK_EQ(music.voiceCount(), 2);
    g.frames(10, 0.1);
    CHECK(near(music.incoming()->gain, 0.5f));
    CHECK(near(music.outgoing()->gain, 0.5f));
    CHECK(music.outgoing()->sound == tune);
    // Interrupted by a third track: the quieter voice goes at once (on a tie, the one fading
    // out), never a third voice; the other fades out from where it was.
    const script::ObjectRef blip = music.incoming()->sound;
    request("door", 1.0);
    CHECK_EQ(music.voiceCount(), 2);
    CHECK(!g.runtime->audio().isActive(tune));
    CHECK(music.outgoing()->sound == blip);
    CHECK(near(music.outgoing()->gain, 0.5f));
    CHECK(near(music.incoming()->gain, 0.0f));
    g.frames(1, 0.0);
    CHECK_EQ(g.runtime->audio().playbackCount(), std::size_t{2});
    // A fade takes the time asked for, from wherever it is: blip, at 0.5, reaches 0 after 1 s.
    g.frames(2, 0.1);
    CHECK(near(music.outgoing()->gain, 0.4f));
    CHECK(near(music.incoming()->gain, 0.2f));
    // Back to the track that is fading out: it returns from its gain, not from the start, and
    // reaches full volume in the second asked for.
    request("blip", 1.0);
    CHECK(music.incoming()->sound == blip);
    CHECK(near(music.incoming()->gain, 0.4f));
    const std::string fading = music.outgoing()->track; // A copy: outgoing() returns a temporary.
    CHECK_EQ(fading, std::string("door"));
    CHECK(near(music.outgoing()->gain, 0.2f));
    g.frames(5, 0.1);
    CHECK(near(music.incoming()->gain, 0.7f));
    CHECK(near(music.outgoing()->gain, 0.1f));
    // A faded-out voice is stopped and released.
    g.frames(5, 0.1);
    CHECK_EQ(music.voiceCount(), 1);
    CHECK(near(music.incoming()->gain, 1.0f));
    g.frames(1, 0.0);
    CHECK_EQ(g.runtime->audio().playbackCount(), std::size_t{1});
    // Stopping in the middle of a crossfade fades both voices out from where they are.
    request("door", 2.0);
    g.frames(5, 0.1); // blip 0.75, door 0.25
    stop(1.0);
    CHECK_EQ(music.track(), std::string());
    CHECK_EQ(music.voiceCount(), 2);
    g.frames(5, 0.1);
    CHECK_EQ(music.voiceCount(), 2);
    CHECK(near(music.outgoing()->gain, 0.375f)); // blip, the louder, halfway down
    g.frames(5, 0.1);
    CHECK_EQ(music.voiceCount(), 0);
    request("blip", 0.0);
    const script::ObjectRef again = music.incoming()->sound;
    CHECK(again != blip); // It had faded out completely: a new playback.
    // A fade-out: no logical track at once; the same track asked for again fades back in.
    stop(2.0);
    CHECK_EQ(music.track(), std::string());
    g.frames(10, 0.1);
    CHECK(near(music.outgoing()->gain, 0.5f));
    request("blip", 0.0);
    CHECK(music.incoming()->sound == again);
    CHECK(near(music.incoming()->gain, 1.0f));
    CHECK_EQ(music.voiceCount(), 1);
    // Zero durations are immediate.
    request("tune", 0.0);
    CHECK_EQ(music.voiceCount(), 1);
    CHECK(near(music.incoming()->gain, 1.0f));
    CHECK(!g.runtime->audio().isActive(again));
    stop(1.0);
    g.frames(10, 0.1);
    CHECK_EQ(music.voiceCount(), 0);
    // The voices are ordinary playbacks: their volume is the fade gain.
    request("door", 1.0);
    g.frames(4, 0.1);
    CHECK(near(g.runtime->audio().volume(music.incoming()->sound), 0.4f));
}

SCHUIMM_TEST(Music_PauseAndResumeHoldBothVoices)
{
    Game g;
    addRecordings(g, std::string(musicScript));
    g.newSession();
    MusicPlayer& music = g.runtime->music();
    GameAudio& audio = g.runtime->audio();
    music.update(0.0);
    REQUIRE(music.play("tune", 0.0).has_value());
    REQUIRE(music.play("blip", 1.0).has_value());
    g.frames(3, 0.1);
    music.pause();
    CHECK(audio.isPaused(music.incoming()->sound));
    CHECK(audio.isPaused(music.outgoing()->sound));
    // Paused: the fades wait, and asking for the same track changes nothing.
    g.frames(5, 0.1);
    CHECK(near(music.incoming()->gain, 0.3f));
    REQUIRE(music.play("blip", 0.0).has_value());
    CHECK(music.isPaused());
    CHECK(near(music.incoming()->gain, 0.3f));
    music.resume();
    CHECK(audio.isPlaying(music.incoming()->sound));
    CHECK(audio.isPlaying(music.outgoing()->sound));
    g.frames(2, 0.1);
    CHECK(near(music.incoming()->gain, 0.5f));
    // restart_music() while paused plays the track from the beginning at full gain.
    music.pause();
    REQUIRE(music.restart().has_value());
    CHECK(!music.isPaused());
    CHECK_EQ(music.voiceCount(), 1);
    CHECK(near(music.incoming()->gain, 1.0f));
    // Another track while paused resumes and crossfades.
    music.pause();
    REQUIRE(music.play("door", 1.0).has_value());
    CHECK(!music.isPaused());
    CHECK(audio.isPlaying(music.outgoing()->sound));
    CHECK(audio.isPlaying(music.incoming()->sound));
}

SCHUIMM_TEST(Music_PlaysOnTheMusicBusWithAtMostTwoVoices)
{
    Logger logger{LogLevel::Error};
    auto backend = std::make_unique<ManualAudioBackend>();
    ManualAudioBackend& manual = *backend;
    auto device = AudioDevice::create(std::move(backend), logger);
    REQUIRE(device.has_value());
    Game g;
    addRecordings(g, std::string(musicScript));
    g.newSession(nullptr, device->get());
    AudioDevice& audio = **device;
    MusicPlayer& music = g.runtime->music();
    const auto listen = [&] {
        audio.update();
        (void)manual.render(512); // Gain changes ramp over one buffer.
        float peak = 0.0f;
        for (int i = 0; i < 4; ++i) {
            audio.update(); // Keeps the stream's buffer filled.
            peak = std::max(peak, manual.render(512));
        }
        return peak;
    };
    REQUIRE(music.play("tune", 0.0).has_value());
    CHECK(listen() > 0.05f);
    // The music bus silences it; the effects bus does not.
    g.runtime->audio().setBusVolume(ScriptAudioBus::Effects, 0.0f);
    CHECK(listen() > 0.05f);
    g.runtime->audio().setBusVolume(ScriptAudioBus::Music, 0.0f);
    CHECK(listen() == 0.0f);
    // A fade during a bus change: the device gain is the fade's, the bus multiplies it.
    g.runtime->audio().setBusVolume(ScriptAudioBus::Music, 1.0f);
    REQUIRE(music.play("blip", 1.0).has_value());
    g.frames(5, 0.1);
    g.runtime->audio().setBusVolume(ScriptAudioBus::Music, 0.5f);
    g.frames(2, 0.1);
    CHECK(near(audio.volume(g.runtime->audio().instance(music.incoming()->sound)), 0.7f));
    CHECK(near(audio.volume(g.runtime->audio().instance(music.outgoing()->sound)), 0.3f));
    CHECK_EQ(audio.busVolume(AudioBus::Music), 0.5f);
    CHECK(listen() > 0.0f);
    // Request after request in the middle of crossfades: never more than two voices.
    for (int i = 0; i < 12; ++i) {
        REQUIRE(music.play(i % 3 == 0 ? "tune" : i % 3 == 1 ? "blip" : "door", 0.5).has_value());
        g.frames(2, 0.1);
        (void)listen();
        CHECK(music.voiceCount() <= 2);
        CHECK(audio.activeVoiceCount() <= 2);
    }
    // The session's end stops the music.
    g.runtime.reset();
    (void)manual.render(512);
    audio.update();
    CHECK_EQ(audio.activeVoiceCount(), 0);
}

SCHUIMM_TEST(Music_ARequestWithoutAFreeVoiceIsRefusedAndChangesNothing)
{
    Logger logger{LogLevel::Off};
    auto backend = std::make_unique<ManualAudioBackend>();
    ManualAudioBackend& manual = *backend;
    auto device = AudioDevice::create(std::move(backend), logger);
    REQUIRE(device.has_value());
    Game g;
    addRecordings(g, std::string(musicScript));
    g.newSession(nullptr, device->get());
    MusicPlayer& music = g.runtime->music();
    GameAudio& audio = g.runtime->audio();
    REQUIRE(music.play("tune", 0.0).has_value());
    REQUIRE(music.play("blip", 1.0).has_value());
    g.frames(3, 0.1); // tune 0.7, blip 0.3
    // Effects take every other voice.
    std::vector<script::ObjectRef> effects;
    for (;;) {
        auto effect = audio.play("door", g.runtime->sessionOwner(), {.loop = true});
        REQUIRE(effect.has_value());
        if (!audio.isAudible(*effect)) break;
        effects.push_back(*effect);
    }
    CHECK_EQ(static_cast<int>(effects.size()), Mixer::voiceCount - 2);
    // A new track, and a restart, cannot get a voice: refused, and nothing changes.
    const auto before = music.incoming()->sound;
    auto refused = music.play("door", 1.0);
    REQUIRE(!refused.has_value());
    CHECK(refused.error().message.contains("no free audio voice for 'door'"));
    CHECK_EQ(music.track(), std::string("blip"));
    CHECK_EQ(music.voiceCount(), 2);
    CHECK(music.incoming()->sound == before);
    CHECK(near(music.incoming()->gain, 0.3f));
    CHECK(near(music.outgoing()->gain, 0.7f));
    CHECK(!music.restart().has_value());
    CHECK(music.incoming()->sound == before);
    g.frames(2, 0.1); // The crossfade goes on: blip 0.5, tune 0.5.
    CHECK(near(music.incoming()->gain, 0.5f));
    // One voice freed (the mixer must let go of it first): the request succeeds, the quieter
    // voice (on a tie, the one fading out) goes, and there are never more than two.
    audio.stop(effects.back());
    (void)manual.render(256);
    (void)device->get()->activeVoiceCount();
    REQUIRE(music.play("door", 1.0).has_value());
    CHECK_EQ(music.track(), std::string("door"));
    CHECK_EQ(music.voiceCount(), 2);
    CHECK(music.outgoing()->sound == before);
    CHECK(audio.isAudible(music.incoming()->sound));
    g.runtime.reset();
}

SCHUIMM_TEST(Music_ChecksItsArguments)
{
    Game g;
    addRecordings(g, concat(musicScript, R"(
func unknown():
	play_music("the" + "me")

func none():
	restart_music()
	pause_music()
	resume_music()
	stop_music()
	print("nothing to do")
)"));
    g.newSession();
    REQUIRE(g.runtime->start("music", {script::Value::fromString("tune"), script::Value::fromFloat(-1.0)}).has_value());
    REQUIRE(g.runtime->start("stop", {script::Value::fromFloat(std::numeric_limits<double>::infinity())}).has_value());
    REQUIRE(g.runtime->start("stop", {script::Value::fromFloat(3601.0)}).has_value());
    REQUIRE(g.runtime->start("unknown").has_value());
    REQUIRE(g.runtime->start("none").has_value());
    g.frames(2, 0.0);
    const std::string text = g.joined();
    CHECK(text.contains("nothing to do\n"));
    CHECK(text.contains("Native function error in 'music': play_music(): the fade must be between 0 and 3600 seconds, not -1\n"));
    CHECK(text.contains("in 'stop': stop_music(): the fade must be between 0 and 3600 seconds, not inf"));
    CHECK(text.contains("in 'stop': stop_music(): the fade must be between 0 and 3600 seconds, not 3601"));
    CHECK(text.contains("in 'unknown': play_music(): unknown audio 'theme'"));
    CHECK_EQ(g.runtime->music().voiceCount(), 0);
}

// --- Voiced speech and talking animations (Speech.md) --------------------------------------

namespace {

// The speech game with recordings ("door": 0.5 s, "blip": 0.25 s) and a cook that talks with a
// directional "talk" animation (south: frame x 32, north: x 48).
void addVoices(SpeechGame& speech)
{
    Game& g = *speech;
    g.write("Art/cook.anim.json", R"({ "version": 1, "clips": {
      "idle": { "fps": 60, "loop": true, "frames": [ { "image": "Art/sheet.png", "source": [0, 0, 16, 32], "pivot": [8, 32], "hold": 30 } ] },
      "walk": { "fps": 60, "loop": true, "frames": [ { "image": "Art/sheet.png", "source": [16, 0, 16, 32], "pivot": [8, 32], "hold": 6 } ] },
      "talk_south": { "fps": 60, "loop": true, "frames": [ { "image": "Art/sheet.png", "source": [32, 0, 16, 32], "pivot": [8, 32], "hold": 6 } ] },
      "talk_north": { "fps": 60, "loop": true, "frames": [ { "image": "Art/sheet.png", "source": [48, 0, 16, 32], "pivot": [8, 32], "hold": 6 } ] },
      "wave": { "fps": 60, "loop": true, "frames": [ { "image": "Art/sheet.png", "source": [0, 32, 16, 32], "pivot": [8, 32], "hold": 6 } ] }
    } })");
    g.write("Actors/Cook.actor.json", R"({ "version": 1, "id": "cook", "script": "Actors/Cook.sch",
      "animation_resources": { "main": "Art/cook.anim.json" },
      "animations": { "idle": { "any": { "resource": "main", "clip": "idle" } },
                      "walk": { "any": { "resource": "main", "clip": "walk" } },
                      "wave": { "any": { "resource": "main", "clip": "wave" } },
                      "talk": { "south": { "resource": "main", "clip": "talk_south" },
                                "north": { "resource": "main", "clip": "talk_north" }, "fallback": "south" } },
      "default_animation": "idle", "default_facing": "south", "perspective_scale": false,
      "movement": { "speed": 100, "walk_animation": "walk", "idle_animation": "idle", "perspective_speed": false },
      "speech": { "color": "#FFFF80", "animation": "talk" } })");
    std::string manifest = gameWithSettings(concat(fontsSetting, R"(, "items": ["Items/Cup.item.json"],
        "interfaces": ["UI/Panel.interface.json"], "speech": {"font": "ui", "max_width": 300, "speed": 10},
        "audio": [{"id": "door", "file": "Audio/door.wav"}, {"id": "blip", "file": "Audio/blip.ogg"}])"));
    g.write("Game.game.json", manifest);
    g.build();
    g.newSession(&speech.camera);
    g.runtime->configureInput({640, 360}, {640, 360}, {.virtualResolution = {640, 360}}, true, false);
    g.enter("Rooms/Kitchen.room.json");
    speech.camera.setBounds(std::nullopt);
    speech.camera.setPosition({320, 180});
}

int frameX(Game& g, std::string_view actor)
{
    return g.runtime->activeRoom()->actor(actor)->player().currentSprite().source.x;
}

} // namespace

SCHUIMM_TEST(Voice_AVoicedLineLastsAsLongAsItsRecording)
{
    SpeechGame g(R"(
func voiced():
	say(cook, "A very long line that would take many seconds to read at ten characters a second.", "door")
	print("voiced done")

func two_voices():
	spawn say(cook, "One", "door")
	spawn say(cook_2, "Two", "blip")

func narration():
	say("And so it began.", "blip")
	print("narration done")

func computed():
	say(cook, "Hi", "do" + "or2")
)");
    addVoices(g);
    g.start("voiced");
    CHECK_EQ(g->runtime->audio().playbackCount(), std::size_t{1});
    g->frames(7, 0.1); // The recording's 0.5 s, not the text's 8 s.
    CHECK_EQ(g->joined(), std::string("voiced done\n"));
    CHECK_EQ(g->runtime->audio().playbackCount(), std::size_t{0});
    // Several speakers with their own voices at once.
    g.start("two_voices");
    CHECK_EQ(g->runtime->audio().playbackCount(), std::size_t{2});
    CHECK_EQ(g.views().size(), std::size_t{2});
    g->frames(7, 0.1);
    CHECK(g.views().empty());
    g.start("narration");
    g->frames(4, 0.1);
    CHECK_EQ(g->joined(), std::string("narration done\n"));
    // An unknown recording: a build error for a literal (tested below), a runtime error otherwise.
    g.start("computed");
    REQUIRE(g->errors.size() == 1);
    CHECK(g->errors[0].message.contains("unknown audio 'door2'"));
    g->errors.clear();
}

SCHUIMM_TEST(Voice_TextAndVoicePreferences)
{
    SpeechGame g(R"(
func text_only():
	set_speech_voice_enabled(False)
	say(cook, "Text only.", "door")
	print("text done")
	set_speech_voice_enabled(True)

func voice_only():
	set_speech_text_enabled(False)
	spawn say(cook, "Voice only.", "door")
	spawn say(cook_2, "No recording, so shown.")

func neither():
	set_speech_voice_enabled(False)
	spawn say(cook, "Shown anyway.", "door")

func prefs():
	print(str(is_speech_text_enabled()) + " " + str(is_speech_voice_enabled()))
)");
    addVoices(g);
    // Text only: no voice; the text's duration (10 characters at 10 per second + 0.5 s).
    g.start("text_only");
    CHECK_EQ(g->runtime->audio().playbackCount(), std::size_t{0});
    REQUIRE(g.views().size() == 1);
    g->frames(14, 0.1);
    CHECK_EQ(g->joined(), std::string());
    g->frames(3, 0.1);
    CHECK_EQ(g->joined(), std::string("text done\n"));
    // Voice only, in a session without an audio device: the recording runs (simulated) but
    // nobody hears it, so its text is shown too, like the line without a recording.
    g.start("voice_only");
    CHECK_EQ(g->runtime->audio().playbackCount(), std::size_t{1});
    auto views = g.views();
    REQUIRE(views.size() == 2);
    g.start("prefs");
    CHECK_EQ(g->joined(), std::string("False True\n"));
    g->frames(40, 0.1);
    // Neither: the text is shown rather than nothing.
    g.start("neither");
    views = g.views();
    REQUIRE(views.size() == 1);
    CHECK_EQ(views[0].text, std::string("Shown anyway."));
    CHECK_EQ(g->runtime->audio().playbackCount(), std::size_t{0});
}

SCHUIMM_TEST(Voice_ManualAdvanceSkipAndCancelStopTheVoice)
{
    SpeechGame g(R"(
var task: coroutine

func manual():
	set_speech_auto_advance(False)
	say(cook, "Wait.", "door")
	print("skipped")
	set_speech_auto_advance(True)

func skip_all():
	skip_speech()

func cancellable():
	task = spawn say(cook, "Cut off.", "door")

func cut():
	cancel(task)
)");
    addVoices(g);
    g.start("manual");
    g->frames(10, 0.1); // The recording ends; the line stays.
    CHECK_EQ(g->runtime->audio().playbackCount(), std::size_t{0});
    CHECK_EQ(g.views().size(), std::size_t{1});
    CHECK_EQ(g->joined(), std::string());
    g.start("skip_all");
    g->frames(1, 0.0);
    CHECK_EQ(g->joined(), std::string("skipped\n"));
    // Skipping a line stops its voice at once.
    g.start("cancellable");
    CHECK_EQ(g->runtime->audio().playbackCount(), std::size_t{1});
    g.start("skip_all");
    g->frames(1, 0.0);
    CHECK_EQ(g->runtime->audio().playbackCount(), std::size_t{0});
    // So does cancelling its caller.
    g.start("cancellable");
    g.start("cut");
    g->frames(1, 0.0);
    CHECK(g.views().empty());
    CHECK_EQ(g->runtime->audio().playbackCount(), std::size_t{0});
}

SCHUIMM_TEST(Voice_AVoiceOnlyLineShowsItsTextWhenItsRecordingIsNotHeard)
{
    Logger logger{LogLevel::Off};
    auto backend = std::make_unique<ManualAudioBackend>();
    auto device = AudioDevice::create(std::move(backend), logger);
    REQUIRE(device.has_value());
    SpeechGame g(R"(
func voice_only():
	set_speech_text_enabled(False)
	spawn say(cook, "Heard, not shown.", "door")

func busy_voice():
	set_speech_text_enabled(False)
	spawn say(cook, "No voice left: shown.", "door")

func skip_all_lines():
	skip_speech()
)");
    addVoices(g);
    g->newSession(&g.camera, device->get());
    g->enter("Rooms/Kitchen.room.json");
    // A heard recording: its text is hidden.
    g.start("voice_only");
    CHECK(g.views().empty());
    g.start("skip_all_lines");
    g->frames(2, 0.0);
    // Every device voice busy: the line cannot be heard, so it is shown, timed by its recording.
    for (int i = 0; i < Mixer::voiceCount; ++i) {
        REQUIRE(g->runtime->audio().play("blip", g->runtime->sessionOwner(), {.loop = true}).has_value());
    }
    g.start("busy_voice");
    const auto views = g.views();
    REQUIRE(views.size() == 1);
    CHECK_EQ(views[0].text, std::string("No voice left: shown."));
    g->frames(6, 0.1); // 0.5 s: the recording's duration (simulated).
    CHECK(g.views().empty());
    g->runtime.reset();
}

SCHUIMM_TEST(Voice_AFailedReplacementLeavesTheCurrentLine)
{
    SpeechGame g(R"(
func first():
	say(cook, "I am still talking.")
	print("first done")

func second():
	say(cook, "This one fails.", "door")
	print("never")
)");
    addVoices(g);
    g.start("first");
    // The recording disappears after the build: the replacement cannot load it.
    REQUIRE(fs::remove(path::join(g->root, "Audio/door.wav")).has_value());
    g.start("second");
    auto views = g.views();
    REQUIRE(views.size() == 1);
    CHECK_EQ(views[0].text, std::string("I am still talking."));
    g->frames(30, 0.1);
    const std::string text = g->joined();
    CHECK(text.contains("first done"));
    CHECK(text.contains("Audio/door.wav"));
    CHECK(!text.contains("never"));
}

SCHUIMM_TEST(Voice_ALineOwnsItsTalkingAnimationSelection)
{
    SpeechGame g(R"(
var task: coroutine

func talk_long():
	task = spawn say(cook, "A long line to turn around in, really quite long.")

func turn_north():
	set_direction(cook, Direction.NORTH)

func talk_again():
	play_animation(cook, "talk")

func wave_now():
	play_animation(cook, "wave")

func end_line():
	skip_speech()

func back_to_idle():
	play_animation(cook, "idle")
)");
    addVoices(g);
    room::ActorInstance* cook = g->runtime->activeRoom()->actor("cook");
    const auto endLine = [&] {
        g.start("end_line");
        g->frames(1, 0.0);
    };
    // A facing change is not a new request: the talking animation goes on in the new facing
    // (another clip), and the line still ends it.
    g.start("talk_long");
    CHECK_EQ(frameX(*g, "cook"), 32);
    g.start("turn_north");
    CHECK_EQ(cook->animation(), std::string("talk"));
    CHECK_EQ(frameX(*g, "cook"), 48);
    endLine();
    CHECK_EQ(cook->animation(), std::string("idle"));
    // Another animation, then the talking animation again: both are the designer's requests, so
    // the line's end leaves the talking alone (the latest request wins).
    g.start("talk_long");
    g.start("wave_now");
    CHECK_EQ(cook->animation(), std::string("wave"));
    g.start("talk_again");
    CHECK_EQ(cook->animation(), std::string("talk"));
    endLine();
    CHECK_EQ(cook->animation(), std::string("talk"));
    // Requesting the talking animation while the line's plays is a no-op, not a new request:
    // the line still ends it.
    g.start("back_to_idle");
    g.start("talk_long");
    g.start("talk_again");
    endLine();
    CHECK_EQ(cook->animation(), std::string("idle"));
    // The talking animation selected by the designer before the line: the line's request is a
    // no-op, the line owns nothing, and the talking stays after it.
    g.start("talk_again");
    g.start("talk_long");
    endLine();
    CHECK_EQ(cook->animation(), std::string("talk"));
}

SCHUIMM_TEST(Voice_TalkingAnimationsBelongToTheirLine)
{
    SpeechGame g(R"(
var task: coroutine

func talk():
	say(cook, "Hello there.")

func talk_north():
	set_direction(cook, Direction.NORTH)
	say(cook, "Up here.")

func walk_while_talking():
	spawn say(cook, "Walking and talking for quite a while.")
	walk_to(cook, vec2(300, 200))

func talk_while_walking():
	spawn walk_to(cook, vec2(150, 150))
	say(cook, "I keep walking.")

func wave_while_talking():
	task = spawn say(cook, "Watch this wave, it lasts.")

func wave():
	play_animation(cook, "wave")

func stop_talk():
	cancel(task)

func skip_all():
	skip_speech()
)");
    addVoices(g);
    room::ActorInstance* cook = g->runtime->activeRoom()->actor("cook");
    // Idle -> talk (the directional clip for its facing) -> idle.
    g.start("talk");
    CHECK_EQ(cook->animation(), std::string("talk"));
    CHECK_EQ(frameX(*g, "cook"), 32);
    g.start("skip_all");
    g->frames(1, 0.0);
    CHECK_EQ(cook->animation(), std::string("idle"));
    g.start("talk_north");
    CHECK_EQ(frameX(*g, "cook"), 48);
    g->frames(30, 0.1);
    CHECK_EQ(cook->animation(), std::string("idle"));
    // Walking during speech: the walk replaces the talking, speech goes on, the walk ends in
    // idle, and the talking does not come back.
    g.start("walk_while_talking");
    CHECK_EQ(cook->animation(), std::string("walk"));
    CHECK_EQ(g.views().size(), std::size_t{1});
    g->frames(30, 0.1);
    CHECK(!cook->isWalking());
    CHECK_EQ(cook->animation(), std::string("idle"));
    g->frames(30, 0.1);
    CHECK_EQ(cook->animation(), std::string("idle"));
    // Speech never stops a walk, nor replaces its animation.
    g.start("talk_while_walking");
    CHECK(cook->isWalking());
    CHECK_EQ(cook->animation(), std::string("walk"));
    g->frames(40, 0.1);
    CHECK_EQ(cook->animation(), std::string("idle"));
    // Another animation replaces the talking; neither the end nor a cancellation of the line
    // touches it.
    g.start("wave_while_talking");
    CHECK_EQ(cook->animation(), std::string("talk"));
    g.start("wave");
    CHECK_EQ(cook->animation(), std::string("wave"));
    g.start("stop_talk");
    g->frames(1, 0.0);
    CHECK(g.views().empty());
    CHECK_EQ(cook->animation(), std::string("wave"));
    // Objects and lines without a speaker have no talking animation.
    CHECK(g->errors.empty());
}

namespace {

// addVoices' cook with an animation channel "speech" for its talking animation: "talk" loops
// facing south (2 frames) and, unless northLoops, does not loop facing north (one long frame).
void addTalkingChannel(SpeechGame& speech, bool northLoops = true)
{
    addVoices(speech);
    Game& g = *speech;
    g.write("Art/cook.anim.json", concat(R"({ "version": 1, "clips": {
      "idle": { "fps": 60, "loop": true, "frames": [ { "image": "Art/sheet.png", "source": [0, 0, 16, 32], "pivot": [8, 32], "hold": 30 } ] },
      "walk": { "fps": 60, "loop": true, "frames": [ { "image": "Art/sheet.png", "source": [16, 0, 16, 32], "pivot": [8, 32], "hold": 6 } ] },
      "talk_south": { "fps": 60, "loop": true, "frames": [ { "image": "Art/sheet.png", "source": [32, 0, 16, 32], "pivot": [8, 32], "hold": 6 },
                                                          { "image": "Art/sheet.png", "source": [48, 0, 16, 32], "pivot": [8, 32], "hold": 6 } ] },
      "talk_north": { "fps": 60, "loop": )", northLoops ? "true" : "false", R"(, "frames": [ { "image": "Art/sheet.png", "source": [48, 0, 16, 32], "pivot": [8, 32], "hold": 600 } ] },
      "wave": { "fps": 60, "loop": true, "frames": [ { "image": "Art/sheet.png", "source": [0, 32, 16, 32], "pivot": [8, 32], "hold": 6 } ] }
    } })"));
    auto actor = fs::readFile(path::join(g.root, "Actors/Cook.actor.json"));
    REQUIRE(actor.has_value());
    std::string text(reinterpret_cast<const char*>(actor->data()), actor->size());
    const std::string_view from = R"("speech": { "color": "#FFFF80", "animation": "talk" })";
    REQUIRE(text.find(from) != std::string::npos);
    text.replace(text.find(from), from.size(), R"("speech": { "color": "#FFFF80", "animation": "talk", "channel": "speech" })");
    text.replace(text.find(R"("animation_resources")"), 0, R"("channels": ["speech"], )");
    g.write("Actors/Cook.actor.json", text);
    g.build();
    g.newSession(&speech.camera);
    g.runtime->configureInput({640, 360}, {640, 360}, {.virtualResolution = {640, 360}}, true, false);
    g.enter("Rooms/Kitchen.room.json");
    speech.camera.setBounds(std::nullopt);
    speech.camera.setPosition({320, 180});
}

const room::AnimationChannels::Channel& speechChannel(Game& g)
{
    return g.runtime->activeRoom()->actor("cook")->channels().channel(1);
}

// addVoices' cook whose "talk" and "smile" are two logical animations of one clip ("face"),
// talking on a "speech" channel when `channel` (else on base). The clip loops unless `loops` is
// false: then it lasts 0.2 s, long before a line ends. "talk" ends with `talkEnd`, "smile"
// releases. "idle" and "walk" share the clip "stand" (walking continuity on a shared clip).
void addSharedClipCook(SpeechGame& speech, bool channel, bool loops, std::string_view talkEnd)
{
    addVoices(speech);
    Game& g = *speech;
    g.write("Art/cook.anim.json", concat(R"({ "version": 1, "clips": {
      "stand": { "fps": 60, "loop": true, "frames": [ { "image": "Art/sheet.png", "source": [0, 0, 16, 32], "pivot": [8, 32], "hold": 30 },
                                                     { "image": "Art/sheet.png", "source": [16, 0, 16, 32], "pivot": [8, 32], "hold": 30 } ] },
      "face": { "fps": 60, "loop": )", loops ? "true" : "false", R"(, "frames": [ { "image": "Art/sheet.png", "source": [32, 0, 16, 32], "pivot": [8, 32], "hold": 6 },
                                                          { "image": "Art/sheet.png", "source": [48, 0, 16, 32], "pivot": [8, 32], "hold": 6 } ] }
    } })"));
    g.write("Actors/Cook.actor.json", concat(R"({ "version": 1, "id": "cook", "script": "Actors/Cook.sch",
      "animation_resources": { "main": "Art/cook.anim.json" },)", channel ? R"( "channels": ["speech"],)" : "", R"(
      "animations": { "idle": { "any": { "resource": "main", "clip": "stand" } },
                      "walk": { "any": { "resource": "main", "clip": "stand" } },
                      "talk": { "any": { "resource": "main", "clip": "face" }, "on_finish": ")", talkEnd, R"(" },
                      "smile": { "any": { "resource": "main", "clip": "face" }, "on_finish": "release" } },
      "default_animation": "idle", "default_facing": "south", "perspective_scale": false,
      "movement": { "speed": 100, "walk_animation": "walk", "idle_animation": "idle", "perspective_speed": false },
      "speech": { "color": "#FFFF80", "animation": "talk")", channel ? R"(, "channel": "speech")" : "", R"( } })"));
    g.build();
    g.newSession(&speech.camera);
    g.runtime->configureInput({640, 360}, {640, 360}, {.virtualResolution = {640, 360}}, true, false);
    g.enter("Rooms/Kitchen.room.json");
    speech.camera.setBounds(std::nullopt);
    speech.camera.setPosition({320, 180});
}

// The cook's talking channel: "speech" (1) or base (0).
const room::AnimationChannels::Channel& talkingChannel(Game& g, bool channel)
{
    return g.runtime->activeRoom()->actor("cook")->channels().channel(channel ? 1 : 0);
}

} // namespace

SCHUIMM_TEST(Voice_TalkingOnAChannelOfItsOwn)
{
    SpeechGame g(R"(
var task: coroutine

func talk():
	task = spawn say(cook, "Hello there.")

func two_lines():
	say(cook, "First line.")
	say(cook, "Second line.")
	print("both said")

func talk_while_walking():
	spawn walk_to(cook, vec2(150, 150))
	say(cook, "I keep walking.")

func gesture_then_talk():
	play_animation(cook, "wave")
	say(cook, "Waving and talking.")

func stop_talk():
	cancel(task)

func skip_all():
	skip_speech()
)");
    addTalkingChannel(g);
    room::ActorInstance* cook = g->runtime->activeRoom()->actor("cook");
    REQUIRE(speechChannel(*g).name == "speech");
    // The line plays its talking animation on its channel; base stays idle. When it ends (after
    // the frame's scripts) the channel stops, and base was never touched.
    g.start("talk");
    CHECK_EQ(speechChannel(*g).animation, std::string("talk"));
    CHECK(speechChannel(*g).player.status() == animation::PlaybackStatus::Playing);
    CHECK_EQ(cook->animation(), std::string("idle"));
    const std::uint64_t selection = cook->animationSelection();
    g.start("skip_all");
    g->frames(1, 0.0);
    CHECK(speechChannel(*g).player.status() == animation::PlaybackStatus::Stopped);
    CHECK_EQ(cook->animation(), std::string("idle"));
    CHECK_EQ(cook->animationSelection(), selection);
    // Cancelled: the same.
    g.start("talk");
    g.start("stop_talk");
    g->frames(1, 0.0);
    CHECK(speechChannel(*g).player.status() == animation::PlaybackStatus::Stopped);
    // Consecutive lines: the second takes the first one's playback over (no restart), and the
    // channel stops after the last.
    g.start("two_lines");
    const std::uint64_t generation = speechChannel(*g).player.playbackGeneration();
    g->frames(16, 0.1); // The first line's 1.6 s.
    CHECK_EQ(g.views().size(), std::size_t{1});
    CHECK(speechChannel(*g).player.status() == animation::PlaybackStatus::Playing);
    CHECK_EQ(speechChannel(*g).player.playbackGeneration(), generation);
    g->frames(20, 0.1);
    CHECK_EQ(g->joined(), std::string("both said\n"));
    CHECK(speechChannel(*g).player.status() == animation::PlaybackStatus::Stopped);
    // While walking: the walk goes on on base and the talking plays on its channel.
    g.start("talk_while_walking");
    CHECK(cook->isWalking());
    CHECK_EQ(cook->animation(), std::string("walk"));
    CHECK(speechChannel(*g).player.status() == animation::PlaybackStatus::Playing);
    g->frames(40, 0.1);
    CHECK(speechChannel(*g).player.status() == animation::PlaybackStatus::Stopped);
    CHECK_EQ(cook->animation(), std::string("idle"));
    // While a gesture plays on base: both play, and the line's end leaves the gesture alone.
    g.start("gesture_then_talk");
    CHECK_EQ(cook->animation(), std::string("wave"));
    CHECK(speechChannel(*g).player.status() == animation::PlaybackStatus::Playing);
    g->frames(30, 0.1);
    CHECK_EQ(cook->animation(), std::string("wave"));
    CHECK(speechChannel(*g).player.status() == animation::PlaybackStatus::Stopped);
    CHECK(g->errors.empty());
}

SCHUIMM_TEST(Voice_ALineOwnsOnlyThePlaybackItStartedOnItsChannel)
{
    SpeechGame g(R"(
var task: coroutine

func talk():
	task = spawn say(cook, "A long line to do things in, really quite long.")

func wave_there():
	play_animation(cook, "wave", "speech")

func talk_there():
	play_animation(cook, "talk", "speech")

func replay_there():
	stop_animation(cook, "speech")
	play_animation(cook, "talk", "speech")

func stop_there():
	stop_animation(cook, "speech")

func turn_north():
	set_direction(cook, Direction.NORTH)

func turn_south():
	set_direction(cook, Direction.SOUTH)

func end_line():
	skip_speech()
)");
    addTalkingChannel(g, false);
    const auto endLine = [&] {
        g.start("end_line");
        g->frames(1, 0.0);
    };
    const auto status = [&] { return speechChannel(*g).player.status(); };
    // A script replaces the talking on the channel: the line's end leaves the channel alone.
    g.start("talk");
    g.start("wave_there");
    endLine();
    CHECK_EQ(speechChannel(*g).animation, std::string("wave"));
    CHECK(status() == animation::PlaybackStatus::Playing);
    g.start("stop_there");
    // A script stops and plays the talking again (a new playback, the script's): the same.
    g.start("talk");
    g.start("replay_there");
    endLine();
    CHECK(status() == animation::PlaybackStatus::Playing);
    g.start("stop_there");
    // A script plays the talking animation while the line's plays: a no-op, the line still owns it.
    g.start("talk");
    g.start("talk_there");
    endLine();
    CHECK(status() == animation::PlaybackStatus::Stopped);
    // The talking animation playing before the line: the line's request is a no-op and it owns
    // nothing; the talking goes on after the line.
    g.start("talk_there");
    g.start("talk");
    endLine();
    CHECK(status() == animation::PlaybackStatus::Playing);
    g.start("stop_there");
    // A script stops the talking: stopped it stays (the line's end does not restart anything).
    g.start("talk");
    g.start("stop_there");
    endLine();
    CHECK(status() == animation::PlaybackStatus::Stopped);
    // Turning to a clip that does not loop ends the playback ("replaced") and a new one goes on:
    // the line owns that instead and stops it at its end.
    g.start("talk");
    const std::uint64_t before = speechChannel(*g).player.playbackGeneration();
    g.start("turn_north");
    CHECK_EQ(speechChannel(*g).player.playbackGeneration(), before + 1);
    CHECK(status() == animation::PlaybackStatus::Playing);
    endLine();
    CHECK(status() == animation::PlaybackStatus::Stopped);
    // Turning back and forth while talking: compatible clips keep the playback, incompatible ones
    // hand it on; the line follows.
    g.start("turn_south");
    g.start("talk");
    g.start("turn_north");
    g.start("turn_south");
    CHECK(status() == animation::PlaybackStatus::Playing);
    endLine();
    CHECK(status() == animation::PlaybackStatus::Stopped);
    CHECK(g->errors.empty());
}

SCHUIMM_TEST(Voice_LogicalAnimationsSharingAClipArePlaybacksOfTheirOwn)
{
    constexpr std::string_view script = R"(
var task: coroutine

func talk():
	task = spawn say(cook, "A long line to do things in, really quite long.")

func wait_talk_there():
	wait(play_animation(cook, "talk", "speech"))
	print("talk ended")

func talk_there():
	play_animation(cook, "talk", "speech")

func smile_there():
	play_animation(cook, "smile", "speech")

func stop_there():
	stop_animation(cook, "speech")

func fast_there():
	set_animation_speed(cook, 2.0, "speech")

func smile_base():
	play_animation(cook, "smile")

func walk_there():
	walk_to(cook, vec2(150, 150))
	print("walked")

func force_there():
	force_walk_to(cook, vec2(200, 150))
	print("forced")

func end_line():
	skip_speech()
)";
    for (const bool loops : {true, false}) {
        SpeechGame g(script);
        addSharedClipCook(g, true, loops, "hold");
        const auto& speech = [&]() -> const room::AnimationChannels::Channel& { return talkingChannel(*g, true); };
        const auto endLine = [&] {
            g.start("end_line");
            g->frames(1, 0.0);
        };
        // An explicit request for another logical animation on the clip that is playing is a
        // playback of its own: from the beginning, the next generation, the newest precedence,
        // the old playback replaced (its waiter cancelled), the channel's speed kept.
        const auto waiter = g->runtime->start("wait_talk_there");
        REQUIRE(waiter.has_value());
        g->frames(1, 0.0);
        g.start("fast_there");
        g->frames(3, 0.02);
        REQUIRE(speech().player.position() > 0);
        const std::uint64_t generation = speech().player.playbackGeneration();
        const std::uint64_t precedence = speech().precedence;
        g.start("smile_there");
        CHECK_EQ(speech().animation, std::string("smile"));
        CHECK_EQ(speech().player.playbackGeneration(), generation + 1);
        CHECK(speech().precedence > precedence);
        CHECK_EQ(speech().player.position(), std::uint64_t{0});
        CHECK(speech().player.status() == animation::PlaybackStatus::Playing);
        CHECK_EQ(speech().player.speed(), animation::playbackSpeedOne * 2);
        CHECK(speech().end == room::AnimationEnd::Release);
        g->frames(1, 0.0);
        const auto state = g->host.scheduler().state(*waiter);
        CHECK(!state.has_value() || *state == script::CoroutineState::Cancelled);
        CHECK(!g->joined().contains("talk ended"));
        // The same logical animation again: redundant.
        g->frames(2, 0.02);
        const std::uint64_t smiling = speech().player.playbackGeneration();
        const std::uint64_t position = speech().player.position();
        g.start("smile_there");
        CHECK_EQ(speech().player.playbackGeneration(), smiling);
        CHECK_EQ(speech().player.position(), position);
        if (!loops) {
            // Its own completion: "smile" releases at its end, "talk" holds.
            g->frames(20, 0.1);
            CHECK(speech().player.status() == animation::PlaybackStatus::Finished);
            CHECK(speech().end == room::AnimationEnd::Release);
            // Finished: played again.
            g.start("smile_there");
            CHECK(speech().player.status() == animation::PlaybackStatus::Playing);
            CHECK_EQ(speech().player.playbackGeneration(), smiling + 1);
            g->frames(20, 0.1);
            g.start("talk_there");
            CHECK(speech().end == room::AnimationEnd::Hold);
        }
        // Stopped: played again.
        g.start("stop_there");
        const std::uint64_t stopped = speech().player.playbackGeneration();
        g.start("smile_there");
        CHECK(speech().player.status() == animation::PlaybackStatus::Playing);
        CHECK_EQ(speech().player.playbackGeneration(), stopped + 1);
        g.start("stop_there");
        // A line talking on its channel; the script smiles there (the same clip): the line owns
        // nothing any more, and its end leaves the smile alone.
        g.start("talk");
        CHECK_EQ(speech().animation, std::string("talk"));
        g.start("smile_there");
        endLine();
        CHECK_EQ(speech().animation, std::string("smile"));
        CHECK(speech().player.status() != animation::PlaybackStatus::Stopped);
        g.start("stop_there");
        // A script playing the talking animation itself during the line stays redundant: the
        // line keeps it and stops it at its end.
        g.start("talk");
        g.start("talk_there");
        endLine();
        CHECK(speech().player.status() == animation::PlaybackStatus::Stopped);
        // Walking on a clip shared by idle and walk: neither a new walk, nor walking on, nor
        // arriving restarts it, and turning keeps the precedence.
        room::ActorInstance& cook = *g->runtime->activeRoom()->actor("cook");
        const std::uint64_t base = cook.channels().base().player.playbackGeneration();
        const std::uint64_t basePrecedence = cook.channels().base().precedence;
        g.start("walk_there");
        CHECK_EQ(cook.animation(), std::string("walk"));
        g->frames(3, 0.1);
        g.start("force_there");
        g->frames(30, 0.1);
        CHECK(g->joined().contains("forced"));
        CHECK_EQ(cook.animation(), std::string("idle"));
        CHECK_EQ(cook.channels().base().player.playbackGeneration(), base);
        CHECK(cook.channels().base().precedence >= basePrecedence);
        CHECK(g->errors.empty());
    }
    // The same on base: a line talking on base, the script smiles (the same clip): a new
    // playback, and the line's end leaves it.
    SpeechGame g(script);
    addSharedClipCook(g, false, true, "hold");
    room::ActorInstance& cook = *g->runtime->activeRoom()->actor("cook");
    g.start("talk");
    CHECK_EQ(cook.animation(), std::string("talk"));
    const std::uint64_t generation = cook.channels().base().player.playbackGeneration();
    g.start("smile_base");
    CHECK_EQ(cook.animation(), std::string("smile"));
    CHECK_EQ(cook.channels().base().player.playbackGeneration(), generation + 1);
    g.start("end_line");
    g->frames(1, 0.0);
    CHECK_EQ(cook.animation(), std::string("smile"));
    CHECK(g->errors.empty());
}

SCHUIMM_TEST(Voice_OnlyAnActiveTalkingAnimationGoesOnIntoTheNextLine)
{
    constexpr std::string_view script = R"(
func two_lines():
	say(cook, "First line.")
	say(cook, "Second line.")
	print("both said")

func pause_talk():
	pause_animation(cook, "speech")

func wave_there():
	play_animation(cook, "smile", "speech")
)";
    // A talking animation that finished during the first line (0.2 s of a 1.6 s line) is played
    // again by the second, whether it holds or releases, on base or on a channel of its own;
    // a looping one goes on. After the last line it is cleaned up.
    for (const bool channel : {true, false}) {
        for (const bool loops : {true, false}) {
            for (const std::string_view end : {"hold", "release"}) {
                SpeechGame g(script);
                addSharedClipCook(g, channel, loops, end);
                room::ActorInstance& cook = *g->runtime->activeRoom()->actor("cook");
                const auto& talking = [&]() -> const room::AnimationChannels::Channel& { return talkingChannel(*g, channel); };
                g.start("two_lines");
                const std::uint64_t first = talking().player.playbackGeneration();
                const std::uint64_t selection = cook.animationSelection();
                CHECK_EQ(talking().animation, std::string("talk"));
                g->frames(5, 0.1);
                CHECK(talking().player.status() ==
                      (loops ? animation::PlaybackStatus::Playing : animation::PlaybackStatus::Finished));
                // Into the second line.
                int frames = 0;
                while (g.views().empty() || !g.views().front().text.contains("Second")) {
                    g->frames(1, 0.05);
                    REQUIRE(++frames < 100);
                }
                CHECK_EQ(talking().animation, std::string("talk"));
                CHECK(talking().player.status() == animation::PlaybackStatus::Playing);
                if (loops) {
                    CHECK_EQ(talking().player.playbackGeneration(), first);
                    CHECK_EQ(cook.animationSelection(), selection);
                } else {
                    CHECK_EQ(talking().player.playbackGeneration(), first + 1);
                    CHECK(talking().player.position() < std::uint64_t{12} * animation::timelineUnitsPerFrame);
                    if (!channel) CHECK(cook.animationSelection() != selection);
                }
                g->frames(30, 0.1);
                CHECK(g->joined().contains("both said"));
                if (channel) {
                    CHECK(talking().player.status() == animation::PlaybackStatus::Stopped);
                } else {
                    CHECK_EQ(cook.animation(), std::string("idle"));
                }
                CHECK(g->errors.empty());
            }
        }
    }
    // A talking animation paused on purpose goes on into the next line paused; stopped after.
    SpeechGame g(script);
    addSharedClipCook(g, true, true, "hold");
    g.start("two_lines");
    const std::uint64_t first = talkingChannel(*g, true).player.playbackGeneration();
    g.start("pause_talk");
    int frames = 0;
    while (g.views().empty() || !g.views().front().text.contains("Second")) {
        g->frames(1, 0.05);
        REQUIRE(++frames < 100);
    }
    CHECK(talkingChannel(*g, true).player.status() == animation::PlaybackStatus::Paused);
    CHECK_EQ(talkingChannel(*g, true).player.playbackGeneration(), first);
    g->frames(30, 0.1);
    CHECK(talkingChannel(*g, true).player.status() == animation::PlaybackStatus::Stopped);
    CHECK(g->errors.empty());
}

SCHUIMM_TEST(Voice_PausingFreezesTheTalkingChannelWithTheLine)
{
    SpeechGame g(R"(
func talk():
	say(cook, "Hello there, a pause is coming.")
	print("said")

func pause_now():
	pause_game()
)");
    addTalkingChannel(g);
    g.start("talk");
    g.start("pause_now");
    const std::uint64_t position = speechChannel(*g).player.position();
    // Long past the line's 3.6 s: its timer and its talking (a pauseable actor's) are frozen
    // together, and nothing is released.
    g->frames(60, 0.1);
    CHECK_EQ(g->joined(), std::string());
    CHECK_EQ(g.views().size(), std::size_t{1});
    CHECK_EQ(speechChannel(*g).player.position(), position);
    CHECK(speechChannel(*g).player.status() == animation::PlaybackStatus::Playing);
}


SCHUIMM_TEST(Voice_TheBuildChecksLiteralRecordings)
{
    SpeechGame g("");
    addVoices(g);
    g->write("Scripts/Interface.sch", concat(interfaceScript, R"(
func lines():
	say(cook, "Hi", "hero_001")
	say("Later...", "narrator_9")
	play_sound("dor")
	play_music("theme")
	say(cook, "Fine", "door")
)"));
    auto built = compileGame(*g->locator, asset("Game.game.json"));
    REQUIRE(built.has_value());
    CHECK(!(*built)->result.success);
    const std::string text = script::formatDiagnostics((*built)->result);
    CHECK(text.contains("Unknown audio 'hero_001' in game 'kitchen_game'."));
    CHECK(text.contains("Unknown audio 'narrator_9'"));
    CHECK(text.contains("Unknown audio 'dor'"));
    CHECK(text.contains("Unknown audio 'theme'"));
    CHECK(!text.contains("'door'"));
}

// --- Game pausing (Milestone 4.8 Part I) -------------------------------------------------------

namespace {

// A hall with an unpauseable clock, a vase that inherits the room and a bell that is explicitly
// pauseable; an unpauseable menu interface whose button inherits it and whose lamp is explicitly
// pauseable; an unpauseable item. The global helpers pause, resume and report.
void addPauseGame(Game& g, std::string_view hallExtra = {}, std::string_view globalExtra = {},
                  std::string_view gameExtra = {}, AudioDevice* audio = nullptr, Camera2D* camera = nullptr)
{
    g.write("Rooms/Hall.room.json", R"({ "version": 1, "id": "hall", "size": { "width": 400, "height": 300 },
  "script": "Rooms/Hall.sch",
  "navigation": { "walkable_areas": [ { "id": "floor", "points": [[0, 0], [400, 0], [400, 300], [0, 300]] } ] },
  "objects": [ { "id": "clock", "position": [10, 10], "pauseable": false, "interaction": {"offset": [0, 20]} }, { "id": "vase", "position": [20, 20] },
               { "id": "bell", "position": [30, 30], "pauseable": true } ],
  "actors": [ { "id": "cook", "actor": "Actors/Cook.actor.json", "position": [100, 100] } ] })");
    g.write("Rooms/Hall.sch", concat(R"(object clock:
	func tick():
		update_clock("clock")

	func chain():
		spawn helper_loop("clock child")

	func ping():
		print("clock ping")

object vase:
	func tick():
		update_clock("vase")

	func ping():
		print("vase ping")

object bell:
	func ping():
		print("bell ping")
)", hallExtra));
    g.write("Items/Cup.item.json", R"({"version":1,"id":"cup","sprite":"Art/sheet.png","pauseable":false})");
    g.write("UI/Menu.interface.json", R"({"version":1,"persistent":true,"id":"menu","pauseable":false,"script":"UI/Menu.sch",
        "objects":[{"id":"button","position":[1,1]},{"id":"lamp","position":[5,5],"pauseable":true}]})");
    g.write("UI/Menu.sch", "object button:\n\tfunc tick():\n\t\tupdate_clock(\"button\")\n\n"
                           "\tfunc ping():\n\t\tprint(\"button ping\")\n");
    g.write("Scripts/Interface.sch", concat(interfaceScript, R"(
func update_clock(name: string):
	while True:
		wait(0.1)
		print(name)

func helper_loop(name: string):
	update_clock(name)

func pause():
	pause_game()
	pause_game()
	print("paused " + str(is_game_paused()))

func resume():
	resume_game()
	resume_game()
	print("paused " + str(is_game_paused()))

func report():
	print("room " + str(is_pauseable(hall)) + " clock " + str(is_pauseable(clock)) + " vase " + str(is_pauseable(vase)) + " bell " + str(is_pauseable(bell)) + " cook " + str(is_pauseable(cook)))
	print("menu " + str(is_pauseable(menu)) + " button " + str(is_pauseable(button)) + " lamp " + str(is_pauseable(lamp)) + " cup " + str(is_pauseable(cup)))
)", globalExtra));
    g.write("Game.game.json", concat(R"({ "version": 1, "id": "pause_game", "program": "Scripts/Game.schb",
  "global_scripts": ["Scripts/Global.sch", "Scripts/Interface.sch"],
  "rooms": ["Rooms/Hall.room.json"], "items": ["Items/Cup.item.json"], "interfaces": ["UI/Menu.interface.json"])",
                                     gameExtra, " }"));
    g.build();
    g.newSession(camera, audio);
    g.enter("Rooms/Hall.room.json");
}

// Starts a global function in the non-pauseable context (as input handlers are).
void startUnpauseable(Game& g, std::string_view function)
{
    REQUIRE(g.host.start(g.runtime->globals(), function, {}, g.runtime->sessionOwner(), script::Suspension::Allowed, {},
                         script::pauseKeyGlobalUnpauseable)
                .has_value());
}

void setPaused(Game& g, bool paused) { g.natives->context().setGamePaused(paused); }

} // namespace

SCHUIMM_TEST(Pause_ResourceDefaultsInheritanceAndOverrides)
{
    Game g;
    addPauseGame(g, {}, R"(
func change():
	set_pauseable(menu, True)
	set_pauseable(hall, False)
	report()
	set_pauseable(vase, True)
	set_pauseable(button, False)
	set_pauseable(hall, True)
	set_pauseable(menu, False)
	set_pauseable(cook, False)
	set_pauseable(cup, True)
	report()
	pause_game()
	print("still " + str(is_pauseable(clock)))
)");
    REQUIRE(g.runtime->start("report").has_value());
    g.frames();
    // Defaults: rooms, actors and interfaces are pauseable; objects inherit unless authored.
    CHECK_EQ(g.joined(), std::string("room True clock False vase True bell True cook True\n"
                                     "menu False button False lamp True cup False\n"));
    REQUIRE(g.runtime->start("change").has_value());
    g.frames();
    // Inheritance stays dynamic (vase and button follow their parents); explicit values and the
    // actor do not; then the runtime overrides.
    CHECK_EQ(g.joined(), std::string("room False clock False vase False bell True cook True\n"
                                     "menu True button True lamp True cup False\n"
                                     "room True clock False vase True bell True cook False\n"
                                     "menu False button False lamp True cup True\n"
                                     "still False\n"));
    // The authored definitions are untouched: a new instance starts from them again.
    g.natives->context().setGamePaused(false);
    g.enter("Rooms/Hall.room.json");
    REQUIRE(g.runtime->start("report").has_value());
    g.frames();
    CHECK_EQ(g.joined(), std::string("room True clock False vase True bell True cook True\n"
                                     "menu False button False lamp True cup True\n"));
}

SCHUIMM_TEST(Pause_InvalidPauseablePropertiesAreRejected)
{
    Game g;
    g.write("Bad/Room.room.json", R"({ "version": 1, "id": "bad", "size": { "width": 10, "height": 10 }, "pauseable": 1 })");
    g.write("Bad/Object.room.json", R"({ "version": 1, "id": "bad", "size": { "width": 10, "height": 10 },
        "objects": [ { "id": "o", "position": [1, 1], "pauseable": "no" } ] })");
    g.write("Bad/Layer.room.json", R"({ "version": 1, "id": "bad", "size": { "width": 10, "height": 10 },
        "layers": [ { "id": "p", "position": [1, 1], "sprite": "Art/sheet.png", "pauseable": 0 } ] })");
    g.write("Bad/Menu.interface.json", R"({"version":1,"id":"menu","pauseable":"yes"})");
    const auto room = room::loadRoomResource(*g.locator, asset("Bad/Room.room.json"));
    REQUIRE(!room.has_value());
    CHECK(room.error().message.contains("pauseable"));
    const auto object = room::loadRoomResource(*g.locator, asset("Bad/Object.room.json"));
    REQUIRE(!object.has_value());
    CHECK(object.error().message.contains("objects[0].pauseable"));
    const auto layer = room::loadRoomResource(*g.locator, asset("Bad/Layer.room.json"));
    REQUIRE(!layer.has_value());
    CHECK(layer.error().message.contains("layers[0].pauseable"));
    const auto menu = room::loadInterfaceResource(*g.locator, asset("Bad/Menu.interface.json"));
    REQUIRE(!menu.has_value());
    CHECK(menu.error().message.contains("pauseable"));
}

SCHUIMM_TEST(Pause_CoroutinesFollowTheirHandlersContext)
{
    Game g;
    addPauseGame(g, {}, R"(
func start_ticks():
	spawn trigger_event(clock, "tick")
	spawn trigger_event(vase, "tick")
	spawn trigger_event(button, "tick")
	trigger_event(clock, "chain")
)");
    REQUIRE(g.runtime->start("start_ticks").has_value());
    g.frames(2);
    (void)g.joined();
    REQUIRE(g.runtime->start("pause").has_value());
    g.frames();
    CHECK(g.joined().starts_with("paused True\n"));
    g.frames(3);
    // The clock, its spawned global helper (an ordinary call chain) and the menu's button go on;
    // the vase (the room's) is frozen.
    const std::string paused = g.joined();
    CHECK(paused.contains("clock\n"));
    CHECK(paused.contains("clock child\n"));
    CHECK(paused.contains("button\n"));
    CHECK(!paused.contains("vase\n"));
    g.natives->context().setGamePaused(false); // A pauseable session coroutine could not resume it.
    g.frames(2);
    CHECK(g.joined().contains("vase\n"));
}

SCHUIMM_TEST(Pause_InputHandlersAndDispatchedEventsWhilePaused)
{
    Game g;
    addPauseGame(g, {}, R"(
func key_pressed(key: Key):
	print("key " + str(is_game_paused()))
	report_later()
	trigger_event(clock, "ping")
	trigger_event(vase, "ping")
	print("handler done")

func report_later():
	spawn later()

func later():
	wait(0.1)
	print("later")
)");
    g.runtime->configureInput({200, 100}, {200, 100}, {.virtualResolution = {200, 100}}, true, false);
    REQUIRE(g.runtime->start("pause").has_value());
    g.frames();
    (void)g.joined();
    g.runtime->collectInput(KeyEvent{Key::P, true, false});
    g.frames(4);
    // The handler and what it spawns run; the unpauseable clock answers; the vase's handler is
    // dispatched but frozen, so the handler waits for it.
    CHECK_EQ(g.joined(), std::string("key True\nclock ping\nlater\n"));
    g.natives->context().setGamePaused(false); // A pauseable session coroutine could not resume it.
    g.frames(2);
    CHECK_EQ(g.joined(), std::string("vase ping\nhandler done\n"));
}

SCHUIMM_TEST(Pause_ANewSessionStartsUnpausedAndLifecycleRunsWhilePaused)
{
    Game g;
    addPauseGame(g, "\nroom:\n\tfunc init():\n\t\tprint(\"hall init \" + str(is_game_paused()))\n"
                    "\t\tspawn helper_loop(\"hall loop\")\n");
    (void)g.joined();
    REQUIRE(g.runtime->start("pause").has_value());
    g.frames();
    (void)g.joined();
    // An explicit room entry runs the synchronous init() to completion while paused; what it
    // spawns follows the room's context and stays frozen.
    g.enter("Rooms/Hall.room.json");
    REQUIRE(g.runtime->activeRoom()->invokeRoom("init").has_value());
    g.frames(3);
    CHECK_EQ(g.joined(), std::string("hall init True\n"));
    g.newSession();
    CHECK(!g.natives->context().isGamePaused());
    CHECK(!g.host.scheduler().isGamePaused());
}

SCHUIMM_TEST(Pause_MovementAndAnimationFreezeWithoutLosingProgress)
{
    Game g;
    addPauseGame(g, {}, R"(
func walk():
	walk_to(cook, vec2(300, 100))
	print("arrived")

func free_cook():
	set_pauseable(cook, False)

func hold_animation():
	pause_animation(cook)
)");
    REQUIRE(g.runtime->start("walk").has_value());
    g.frames(4);
    const room::ActorInstance& cook = *g.runtime->activeRoom()->actor("cook");
    REQUIRE(cook.isWalking());
    const Vec2 before = cook.position();
    const auto request = cook.movement().request;
    const auto elapsed = cook.player().position();
    setPaused(g, true);
    g.frames(5, 0.05); // Half the walk clip's 6-frame exposure each: an advance would show.
    // Frozen: no movement, the same path and request, no animation progress at all.
    CHECK(cook.position() == before);
    CHECK(cook.isWalking());
    CHECK_EQ(cook.movement().request, request);
    CHECK_EQ(cook.player().position(), elapsed);
    setPaused(g, false);
    g.frames(1, 0.05);
    // Resumed from exactly where it was: one update's worth of progress, no catch-up.
    CHECK(std::abs(cook.position().x - (before.x + 5.0f)) < 0.01f);
    CHECK(cook.player().position() != elapsed);

    // An unpauseable actor walks on while the game is paused; its arrival is delivered, but the
    // pauseable waiter only continues after the resume.
    startUnpauseable(g, "free_cook");
    g.frames();
    setPaused(g, true);
    const Vec2 walking = cook.position();
    g.frames(2);
    CHECK(std::abs(cook.position().x - (walking.x + 20.0f)) < 0.01f);
    g.frames(25);
    CHECK(!cook.isWalking());
    CHECK_EQ(g.joined(), std::string());
    setPaused(g, false);
    g.frames();
    CHECK_EQ(g.joined(), std::string("arrived\n"));

    // An explicit pause_animation() is separate from the game pause: resuming keeps it.
    startUnpauseable(g, "hold_animation");
    g.frames();
    REQUIRE((cook.player().status() == animation::PlaybackStatus::Paused));
    setPaused(g, true);
    g.frames();
    setPaused(g, false);
    g.frames();
    CHECK((cook.player().status() == animation::PlaybackStatus::Paused));
}

SCHUIMM_TEST(Pause_ApproachesWaitForAFrozenActorAndFollowAMovedTarget)
{
    Game g;
    addPauseGame(g, {}, R"(
func approach():
	walk_to_entity(cook, clock)
	print("reached")
)");
    REQUIRE(g.runtime->start("approach").has_value());
    g.frames(3);
    room::RoomInstance& room = *g.runtime->activeRoom();
    const room::ActorInstance& cook = *room.actor("cook");
    REQUIRE(cook.isWalking());
    setPaused(g, true);
    const Vec2 before = cook.position();
    g.frames(3);
    // The unpauseable target moves while the approaching actor is frozen: nothing replans yet.
    REQUIRE(room.object("clock")->setPosition({100, 200}).has_value());
    g.frames(3);
    CHECK(cook.position() == before);
    CHECK_EQ(g.natives->context().pendingWalks(), std::size_t{1});
    setPaused(g, false);
    g.frames(30);
    CHECK_EQ(g.joined(), std::string("reached\n"));
    CHECK(distance(cook.position(), Vec2{100, 220}) < 1.0); // The clock's interaction point.
}

SCHUIMM_TEST(Pause_SpeechTimersFreezeWithTheirSpeaker)
{
    Game g;
    addPauseGame(g, {}, R"(
func lines():
	spawn say(clock, "Tick", 0.5)
	say(cook, "Hello", 0.5)
	print("cook done")

func narrate():
	say("Meanwhile", 0.5)
	print("narration done")
)");
    REQUIRE(g.runtime->start("lines").has_value());
    startUnpauseable(g, "narrate");
    g.frames(2);
    CHECK_EQ(g.natives->context().speechLineCount(), std::size_t{3});
    setPaused(g, true);
    g.frames(10);
    // The cook's line keeps its remaining time; the unpauseable clock's line and the narration
    // (said by an unpauseable coroutine) end.
    CHECK_EQ(g.natives->context().speechLineCount(), std::size_t{1});
    CHECK_EQ(g.joined(), std::string("narration done\n"));
    setPaused(g, false);
    g.frames(3);
    CHECK_EQ(g.natives->context().speechLineCount(), std::size_t{1});
    g.frames(3);
    CHECK_EQ(g.natives->context().speechLineCount(), std::size_t{0});
    CHECK_EQ(g.joined(), std::string("cook done\n"));
}

SCHUIMM_TEST(Pause_SoundsFreezeWithTheContextThatStartedThem)
{
    // Silent playbacks (no device): a frozen one keeps its remaining duration.
    {
        Game g;
        g.write("Audio/door.wav", halfSecondWav());
        addPauseGame(g, {}, R"(
func door():
	wait(play_sound("door"))
	print("door done")
)", R"(, "audio": [{"id": "door", "file": "Audio/door.wav"}])");
        REQUIRE(g.runtime->start("door").has_value());
        g.frames(3);
        setPaused(g, true);
        g.frames(10);
        setPaused(g, false);
        g.frames(2);
        CHECK_EQ(g.joined(), std::string());
        g.frames(2);
        CHECK_EQ(g.joined(), std::string("door done\n"));
    }

    // Heard playbacks: the device voice is held while frozen or explicitly paused.
    Logger logger{LogLevel::Error};
    auto device = AudioDevice::create(std::make_unique<ManualAudioBackend>(), logger);
    REQUIRE(device.has_value());
    AudioDevice& audio = **device;
    Game g;
    g.write("Audio/door.wav", halfSecondWav());
    addPauseGame(g, {}, R"(
var effect: sound
var held: sound
var menu_sound: sound

func sounds():
	effect = play_sound("door", True)
	held = play_sound("door", True)
	pause_sound(held)

func menu_noise():
	menu_sound = play_sound("door", True)

func resume_effect():
	resume_sound(effect)
	print(is_paused(effect))
)", R"(, "audio": [{"id": "door", "file": "Audio/door.wav"}])", device->get());
    REQUIRE(g.runtime->start("sounds").has_value());
    startUnpauseable(g, "menu_noise");
    g.frames();
    GameAudio& sounds = g.runtime->audio();
    const auto state = [&](std::string_view name) {
        return audio.state(sounds.instance(g.runtime->globals()->find(name)->asReference()));
    };
    CHECK(state("effect") == PlaybackState::Playing);
    CHECK(state("held") == PlaybackState::Paused);
    CHECK(state("menu_sound") == PlaybackState::Playing);
    setPaused(g, true);
    g.frames();
    CHECK(state("effect") == PlaybackState::Paused);
    CHECK(sounds.isFrozen(g.runtime->globals()->find("effect")->asReference()));
    CHECK(state("held") == PlaybackState::Paused);
    CHECK(state("menu_sound") == PlaybackState::Playing);
    // resume_sound() clears only the explicit pause: the frozen voice stays held.
    startUnpauseable(g, "resume_effect");
    g.frames();
    CHECK_EQ(g.joined(), std::string("False\n"));
    CHECK(state("effect") == PlaybackState::Paused);
    setPaused(g, false);
    g.frames();
    // The game resume does not undo pause_sound().
    CHECK(state("effect") == PlaybackState::Playing);
    CHECK(state("held") == PlaybackState::Paused);
    CHECK(state("menu_sound") == PlaybackState::Playing);
}

SCHUIMM_TEST(Pause_AnimationsKeepTheirFractionalPhase)
{
    Game g;
    addPauseGame(g);
    // The hall and the menu again, with the cook's looping idle clip on objects that freeze
    // (vase, lamp) and on objects that do not (clock, button).
    constexpr std::string_view animated = R"("animation_resources": { "main": "Art/cook.anim.json" },
      "animations": { "idle": { "resource": "main", "clip": "idle" } }, "default_animation": "idle")";
    g.write("Rooms/Hall.room.json", concat(R"({ "version": 1, "id": "hall", "size": { "width": 400, "height": 300 },
  "script": "Rooms/Hall.sch",
  "navigation": { "walkable_areas": [ { "id": "floor", "points": [[0, 0], [400, 0], [400, 300], [0, 300]] } ] },
  "objects": [ { "id": "clock", "position": [10, 10], "pauseable": false, "interaction": {"offset": [0, 20]}, )", animated, R"( },
               { "id": "vase", "position": [20, 20], )", animated, R"( }, { "id": "bell", "position": [30, 30], "pauseable": true } ],
  "actors": [ { "id": "cook", "actor": "Actors/Cook.actor.json", "position": [100, 100] } ] })"));
    g.write("UI/Menu.interface.json", concat(R"({"version":1,"persistent":true,"id":"menu","pauseable":false,"script":"UI/Menu.sch",
        "objects":[{"id":"button","position":[1,1],)", animated, R"(},{"id":"lamp","position":[5,5],"pauseable":true,)", animated, "}]}"));
    g.build();
    g.newSession();
    g.enter("Rooms/Hall.room.json");
    room::RoomInstance& room = *g.runtime->activeRoom();
    InterfaceScene* menu = g.runtime->interfaceScene("menu");
    const room::ActorInstance* cook = room.actor("cook");
    const room::RoomObject* vase = room.object("vase");
    const room::RoomObject* clock = room.object("clock");
    if (menu == nullptr || cook == nullptr || vase == nullptr || clock == nullptr) {
        CHECK(false);
        return;
    }
    const room::RoomObject* lamp = menu->object("lamp");
    const room::RoomObject* button = menu->object("button");
    if (lamp == nullptr || button == nullptr) {
        CHECK(false);
        return;
    }

    struct Tracked {
        const char* name;
        const animation::AnimationPlayer& player;
        bool freezes;
        std::uint64_t flicks = 0; // The time this entity should have seen.
    };
    std::vector<Tracked> tracked;
    tracked.push_back({"cook", cook->player(), true});
    tracked.push_back({"vase", vase->player(), true});
    tracked.push_back({"lamp", lamp->player(), true});
    tracked.push_back({"clock", clock->player(), false});
    tracked.push_back({"button", button->player(), false});
    std::vector<std::uint64_t> start;
    for (const Tracked& entry : tracked) start.push_back(entry.player.position());

    bool paused = false;
    const auto step = [&](double dt) {
        g.frames(1, dt);
        for (Tracked& entry : tracked) {
            if (!(paused && entry.freezes)) entry.flicks += animation::animationFlicks(dt);
        }
    };
    // Every clip here runs at 60 FPS and is long enough not to wrap.
    const auto compare = [&](const char* when) {
        for (std::size_t i = 0; i < tracked.size(); ++i) {
            const Tracked& entry = tracked[i];
            const std::uint64_t expected = start[i] + entry.flicks * 60;
            if (entry.player.position() != expected) {
                std::fprintf(stderr, "%s %s: position %llu (expected %llu)\n", when, entry.name,
                             static_cast<unsigned long long>(entry.player.position()),
                             static_cast<unsigned long long>(expected));
                CHECK(false);
            }
        }
    };
    constexpr std::uint64_t U = animation::timelineUnitsPerFrame;
    step(0.01); // 0.6 of a timeline frame: a fraction below the next frame.
    compare("before");
    CHECK_EQ(tracked[0].player.position() - start[0], 6 * U / 10);
    paused = true;
    setPaused(g, true);
    step(0.01); // A shared clock would cross a frame here (1.2) that frozen entities skip.
    compare("paused");
    paused = false;
    setPaused(g, false);
    step(0.01); // Frozen ones: 0.6 + 0.6, one frame and 0.2 of the next.
    compare("resumed");
    CHECK_EQ(tracked[0].player.position() - start[0], 12 * U / 10);
    CHECK_EQ(tracked[0].player.timelineFrame() - start[0] / U, std::uint64_t{1});
    for (int i = 0; i < 7; ++i) step(0.01);
    compare("later");
}

SCHUIMM_TEST(Pause_TheAudioVoiceIsHeldWhenTheGamePauses)
{
    Logger logger{LogLevel::Error};
    auto device = AudioDevice::create(std::make_unique<ManualAudioBackend>(), logger);
    REQUIRE(device.has_value());
    AudioDevice& audio = **device;
    Game g;
    g.write("Audio/door.wav", halfSecondWav());
    addPauseGame(g, {}, R"(
var effect: sound
var held: sound

func sounds():
	effect = play_sound("door", True)
	held = play_sound("door", True)
	pause_sound(held)

func hold():
	pause_game()

func release():
	resume_game()
)", R"(, "audio": [{"id": "door", "file": "Audio/door.wav"}])", device->get());
    REQUIRE(g.runtime->start("sounds").has_value());
    g.frames();
    GameAudio& sounds = g.runtime->audio();
    const auto handle = [&](std::string_view name) { return g.runtime->globals()->find(name)->asReference(); };
    const auto state = [&](std::string_view name) { return audio.state(sounds.instance(handle(name))); };
    REQUIRE(state("effect") == PlaybackState::Playing);
    REQUIRE(state("held") == PlaybackState::Paused);
    const std::size_t playbacks = sounds.playbackCount();

    // The scripts run after the runtime update: the pause reaches the voice in the call, not
    // one frame later. No time passes and nothing completes.
    startUnpauseable(g, "hold");
    g.host.update(0.1);
    CHECK(state("effect") == PlaybackState::Paused);
    CHECK(sounds.isFrozen(handle("effect")));
    CHECK(state("held") == PlaybackState::Paused);
    CHECK_EQ(sounds.playbackCount(), playbacks);
    startUnpauseable(g, "release");
    g.host.update(0.1);
    CHECK(state("effect") == PlaybackState::Playing);
    CHECK(!sounds.isFrozen(handle("effect")));
    CHECK(state("held") == PlaybackState::Paused); // pause_sound() is kept.
    CHECK_EQ(sounds.playbackCount(), playbacks);
    CHECK_EQ(g.joined(), std::string());
}

SCHUIMM_TEST(Pause_CameraFadesAndTransitionsFreezeWithTheirContext)
{
    Camera2D camera({200, 100});
    Game g;
    addPauseGame(g, "\nroom:\n\tfunc ready():\n\t\tprint(\"hall ready\")\n", R"(
func follow():
	set_pauseable(cook, False)
	set_camera_target(cook)
	walk_to(cook, vec2(300, 200))

func fades():
	spawn fade_in(menu, 1.0)
	fade_out(1.0)

func travel():
	change_room(hall, Transition.FADE, 0.5)
	print("travelled")
)", {}, nullptr, &camera);
    // The camera follows with the room: an unpauseable actor walks on, the camera waits.
    startUnpauseable(g, "follow");
    g.frames(2);
    setPaused(g, true);
    const Vec2 view = camera.position();
    const Vec2 walker = g.runtime->activeRoom()->actor("cook")->position();
    g.frames(3);
    CHECK(g.runtime->activeRoom()->actor("cook")->position() != walker);
    CHECK(camera.position() == view);
    setPaused(g, false);
    g.frames();
    CHECK(camera.position() != view);

    // The room fade freezes with the room; the unpauseable menu's fade (in) goes on.
    InterfaceScene* menu = g.runtime->interfaceScene("menu");
    REQUIRE(menu != nullptr);
    REQUIRE(g.runtime->start("fades").has_value());
    g.frames(4);
    setPaused(g, true);
    const float amount = g.natives->context().roomFade().amount;
    const float opacity = menu->opacity();
    CHECK(amount > 0.0f);
    g.frames(3);
    CHECK_EQ(g.natives->context().roomFade().amount, amount);
    CHECK(menu->opacity() > opacity);
    setPaused(g, false);
    g.frames();
    CHECK(g.natives->context().roomFade().amount > amount);
    g.frames(10);
    (void)g.joined();

    // A transition frozen mid-fade goes on from where it was after the resume.
    REQUIRE(g.runtime->start("travel").has_value());
    g.frames(3);
    setPaused(g, true);
    const float covered = g.natives->context().roomFade().amount;
    g.frames(20);
    CHECK_EQ(g.natives->context().roomFade().amount, covered);
    CHECK_EQ(g.joined(), std::string());
    setPaused(g, false);
    g.frames(20);
    const std::string travelled = g.joined();
    CHECK(travelled.contains("hall ready\n"));
    CHECK(travelled.contains("travelled\n"));
}

// --- Thumbnails (capture_thumbnail) --------------------------------------------------------------

SCHUIMM_TEST(Capture_ThumbnailSizesFitTheBoundsAndKeepTheAspectRatio)
{
    CHECK(thumbnailSize({640, 360}, {320, 180}) == (Extent2D{320, 180}));
    CHECK(thumbnailSize({640, 480}, {320, 180}) == (Extent2D{240, 180})); // 4:3 in 16:9 bounds.
    CHECK(thumbnailSize({640, 360}, {100, 100}) == (Extent2D{100, 56}));
    CHECK(thumbnailSize({320, 200}, {4096, 4096}) == (Extent2D{320, 200})); // Never enlarged.
    CHECK(thumbnailSize({4000, 10}, {1, 1}) == (Extent2D{1, 1}));            // At least a pixel.
    CHECK(thumbnailSize({0, 0}, {320, 180}) == (Extent2D{1, 1}));

    Game g;
    const auto gamePath = asset("Game.game.json");
    const auto load = [&](std::string_view fields) {
        g.write(gamePath.view(), gameWithSettings(fields));
        return loadGameResource(*g.locator, gamePath);
    };
    auto defaults = load(R"("pixel_perfect": false)");
    REQUIRE(defaults.has_value());
    CHECK(defaults->thumbnail == (Extent2D{320, 180}));
    auto set = load(R"("thumbnail": {"width": 160, "height": 4096})");
    REQUIRE(set.has_value());
    CHECK(set->thumbnail == (Extent2D{160, 4096}));
    auto partial = load(R"("thumbnail": {"height": 90})");
    REQUIRE(partial.has_value());
    CHECK(partial->thumbnail == (Extent2D{320, 90}));
    for (const auto& [fields, property] : {
             std::pair<std::string_view, std::string_view>{R"("thumbnail": {"width": 0})", "thumbnail.width"},
             {R"("thumbnail": {"height": 4097})", "thumbnail.height"},
             {R"("thumbnail": {"width": 1.5})", "thumbnail.width"},
             {R"("thumbnail": {"depth": 3})", "depth"},
             {R"("thumbnail": [320, 180])", "thumbnail"},
         }) {
        const auto invalid = load(fields);
        REQUIRE(!invalid.has_value());
        CHECK(invalid.error().message.contains(property));
    }
}

namespace {

constexpr std::string_view captureScript = R"(
var last: image
var snapper: coroutine

func snap(name: string, width: int, height: int):
	var shot: image
	if width == 0:
		shot = capture_thumbnail()
	else:
		shot = capture_thumbnail(width, height)
	last = shot
	print(name + " " + str(get_image_width(shot)) + "x" + str(get_image_height(shot)))

func snap_two():
	spawn snap("a", 0, 0)
	spawn snap("b", 100, 100)

func snap_one():
	snap("one", 0, 0)

func start_snap():
	snapper = spawn snap("cancelled", 0, 0)

func stop_snap():
	cancel(snapper)

func snap_too_many():
	for i in range(17):
		spawn snap("many", 0, 0)

func snap_invalid():
	snap("invalid", 1, -2)
	print("never: invalid")

func save_auto():
	print("saved " + str(save_game("auto")))

func save_given():
	print("saved " + str(save_game("given", capture_thumbnail(40, 40))))
)";

// A drawing session: the kitchen entered, a cursor over the screen.
struct CaptureSession {
    test::MockWindow window;
    test::FakeRenderer renderer;
    Game g{captureScript, nullptr, gameWithSettings(R"("cursors": [{"id":"arrow","image":"Art/sheet.png","hotspot":[0,0]}],
        "default_cursor": "arrow", "thumbnail": {"width": 160, "height": 160})")};
    ResourceCache<Image> images{*g.locator, loadImage};
    TextureCache textures{renderer, images};
    std::unique_ptr<Session> s;

    CaptureSession()
    {
        g.runtime.reset();
        window.windowSize = {640, 360};
        window.pixelSize = {640, 360};
        window.pointer = Vec2{100, 100};
        s = std::make_unique<Session>(g, &textures, &images, &window);
        REQUIRE(s->runtime().enterRoom(asset("Rooms/Kitchen.room.json")).has_value());
        s->frames(1, 0.0);
        (void)g.joined();
    }
    ~CaptureSession()
    {
        s.reset();
    }
    void draw()
    {
        renderer.sprites.clear();
        renderer.spriteTargets.clear();
        REQUIRE(s->session->draw(renderer).has_value());
    }
};

} // namespace

SCHUIMM_TEST(Capture_ThumbnailsArriveInOrderAfterTheNextFrame)
{
    const std::int64_t images = script::ImageObject::liveCount();
    {
        CaptureSession c;
        Session& s = *c.s;
        s.start("snap_two");
        s.frames(3, 0.1);
        // Nothing is drawn yet: the requests wait.
        CHECK_EQ(s.runtime().context().pendingCaptures(), 2u);
        CHECK_EQ(c.g.joined(), std::string());
        CHECK_EQ(c.renderer.readPixelsCalls, 0);
        // One render serves both; the waiters continue at the next update, in order.
        c.draw();
        CHECK_EQ(c.renderer.readPixelsCalls, 1);
        CHECK_EQ(s.runtime().context().pendingCaptures(), 0u);
        CHECK_EQ(c.g.joined(), std::string());
        s.frames(1, 0.0);
        // The game's bounds (160 x 160) and explicit ones (100 x 100), each 16:9 like the game.
        CHECK_EQ(c.g.joined(), std::string("a 160x90\nb 100x56\n"));
        // The pixels: the frame read back, averaged down (the fake's blue channel is 128).
        const script::ImageObject* last = s.runtime().globals()->find("last")->asImage();
        REQUIRE(last != nullptr);
        CHECK_EQ(last->image().pixel(0, 0)[2], 128);
        CHECK_EQ(last->image().pixel(0, 0)[3], 255);
        // The capture saw the game without the cursor: the screen has one sprite more.
        const RenderTarget* target = c.renderer.lastReadTarget;
        s.start("snap_one");
        s.frames(1, 0.0);
        c.draw();
        const auto count = [&](const RenderTarget* into) {
            return std::count(c.renderer.spriteTargets.begin(), c.renderer.spriteTargets.end(), into);
        };
        CHECK(count(target) > 0);
        CHECK_EQ(count(nullptr), count(target) + 1);
        CHECK_EQ(c.renderer.renderTargetsCreated, 1); // The target is kept.
        // Frames without requests do not capture.
        c.draw();
        CHECK_EQ(c.renderer.readPixelsCalls, 2);
        s.frames(1, 0.0);
        CHECK_EQ(c.g.joined(), std::string("one 160x90\n"));
        // A 4:3 game in the same bounds.
        c.renderer.virtualSize = {640, 480};
        s.start("snap_one");
        s.frames(1, 0.0);
        c.draw();
        s.frames(1, 0.0);
        CHECK_EQ(c.g.joined(), std::string("one 160x120\n"));
        CHECK_EQ(c.renderer.renderTargetsCreated, 2);
        s.session->releaseGraphics();
        CHECK_EQ(c.renderer.internalTextures, 0);
    }
    CHECK_EQ(script::ImageObject::liveCount(), images);
}

SCHUIMM_TEST(Capture_AFrozenWaiterReceivesItsImageAfterTheResume)
{
    CaptureSession c;
    Session& s = *c.s;
    s.start("snap_one");
    s.frames(1, 0.0);
    // Paused after the request: the capture still happens, the waiter continues on resume.
    s.runtime().context().setGamePaused(true);
    c.draw();
    CHECK_EQ(c.renderer.readPixelsCalls, 1);
    s.frames(3, 0.1);
    CHECK_EQ(c.g.joined(), std::string());
    s.runtime().context().setGamePaused(false);
    s.frames(1, 0.0);
    CHECK_EQ(c.g.joined(), std::string("one 160x90\n"));
}

SCHUIMM_TEST(Capture_CancelledFailedAndInvalidRequests)
{
    CaptureSession c;
    Session& s = *c.s;
    // A cancelled waiter's request goes: nothing is rendered for it.
    s.start("start_snap");
    s.frames(2, 0.0);
    CHECK_EQ(s.runtime().context().pendingCaptures(), 1u);
    s.start("stop_snap");
    s.frames(1, 0.0);
    CHECK_EQ(s.runtime().context().pendingCaptures(), 0u);
    c.draw();
    CHECK_EQ(c.renderer.readPixelsCalls, 0);
    s.frames(1, 0.0);
    CHECK_EQ(c.g.joined(), std::string());
    // A failed read fails the waiter, not the frame.
    c.renderer.readPixelsFailure = Error{ErrorCode::GraphicsFailure, "the GPU said no"};
    s.start("snap_one");
    s.frames(1, 0.0);
    c.draw();
    s.frames(1, 0.0);
    std::string text = c.g.joined();
    CHECK(text.contains("capture_thumbnail(): the GPU said no"));
    CHECK(!text.contains("one "));
    c.renderer.readPixelsFailure.reset();
    // Invalid sizes and too many waiting requests are errors of the caller.
    s.start("snap_invalid");
    s.frames(1, 0.0);
    text = c.g.joined();
    CHECK(!text.contains("never"));
    CHECK(text.contains("the size 1 x -2 is not valid: each side must be 1 to 4096 pixels"));
    s.start("snap_too_many");
    s.frames(2, 0.0);
    CHECK_EQ(s.runtime().context().pendingCaptures(), 16u);
    text = c.g.joined();
    CHECK(text.contains("more than 16 captures are waiting"));
    c.draw();
    s.frames(1, 0.0);
    text = c.g.joined();
    std::size_t delivered = 0;
    for (std::size_t at = text.find("many 160x90"); at != std::string::npos; at = text.find("many 160x90", at + 1)) ++delivered;
    CHECK_EQ(delivered, 16u);
}

SCHUIMM_TEST(Capture_WithoutARoomTheInterfacesAreCaptured)
{
    test::FakeRenderer renderer;
    Game g{captureScript};
    g.runtime.reset();
    ResourceCache<Image> images{*g.locator, loadImage};
    TextureCache textures{renderer, images};
    {
        Session s(g, &textures, &images);
        CHECK(s.runtime().activeRoom() == nullptr);
        s.start("snap_one");
        s.frames(1, 0.0);
        REQUIRE(s.session->draw(renderer).has_value());
        s.frames(1, 0.0);
        CHECK_EQ(g.joined(), std::string("one 320x180\n")); // The default bounds.
        CHECK_EQ(renderer.readPixelsCalls, 1);
    }
}

SCHUIMM_TEST(Capture_ARestartOrAStoppedGameCancelsWaitingCaptures)
{
    const std::int64_t tokens = script::CompletionToken::liveCount();
    {
        CaptureSession c;
        Session& s = *c.s;
        s.start("snap_one");
        s.frames(1, 0.0);
        CHECK_EQ(s.runtime().context().pendingCaptures(), 1u);
        REQUIRE(s.session->restart().has_value());
        CHECK_EQ(s.runtime().context().pendingCaptures(), 0u);
        c.draw();
        CHECK_EQ(c.renderer.readPixelsCalls, 0);
        s.frames(2, 0.0);
        CHECK(!c.g.joined().contains("one "));
        // Waiting when the game stops (here: the session ends).
        s.start("snap_one");
        s.frames(1, 0.0);
        CHECK_EQ(s.runtime().context().pendingCaptures(), 1u);
    }
    CHECK_EQ(script::CompletionToken::liveCount(), tokens);
}

// --- Dynamic images (set_image, reset_image) ----------------------------------------------------

namespace {

constexpr std::string_view imageScript = R"(
func show(target: object, picture: image):
	set_image(target, picture)

func show_sized(target: object, picture: image, size: vec2):
	set_image(target, picture, size)

func reset(target: object):
	reset_image(target)

func measure(target: object):
	print(get_width(target))
	print(get_height(target))
	print(get_size(target))
	print(get_hotspot(target))

func relabel(target: object):
	set_text(target, "Changed")
	print(get_text(target))

func show_none(target: object):
	var nothing: image
	set_image(target, nothing)
)";

// The kitchen with a static sign (64 x 64, pivot at its bottom centre), an animated fan, an
// object without artwork, a text label, and an object with a custom hit area; a persistent
// "frame" interface with a static object.
struct ImageGame {
    Game g{imageScript};

    ImageGame()
    {
        auto font = fs::readFile(path::join(SCHUIMM_DEMO_ASSET_DIR, "Fonts/NotoSans-Regular.ttf"));
        REQUIRE(font.has_value());
        g.write("Fonts/Noto.ttf", *font);
        g.write("Art/fan.anim.json", R"({ "version": 1, "clips": {
  "spin": { "fps": 60, "loop": true, "frames": [ { "image": "Art/sheet.png", "source": [0, 0, 16, 16], "pivot": [8, 16], "hold": 6 },
                                     { "image": "Art/sheet.png", "source": [16, 0, 32, 16], "pivot": [4, 16], "hold": 6 } ] } } })");
        g.write("Rooms/Kitchen.room.json", R"({ "version": 1, "id": "kitchen", "size": { "width": 400, "height": 300 },
  "script": "Rooms/Kitchen.sch",
  "objects": [
    { "id": "mug", "position": [50, 50] }, { "id": "oven", "position": [200, 50] },
    { "id": "sign", "position": [100, 100], "sprite": "Art/sheet.png", "pivot": [32, 64] },
    { "id": "fan", "position": [200, 100], "animation_resources": { "main": "Art/fan.anim.json" },
      "animations": { "spin": { "resource": "main", "clip": "spin" } }, "default_animation": "spin" },
    { "id": "plain", "position": [300, 100] },
    { "id": "label", "position": [100, 200], "text": { "value": "Hello", "font": "ui" } },
    { "id": "pad", "position": [300, 200], "sprite": "Art/sheet.png",
      "hit_area": { "type": "rectangle", "position": [0, 0], "size": [8, 8] } } ] })");
        g.write("UI/Frame.interface.json", R"({"version":1,"persistent":true,"id":"frame","position":[10,20],"visible":true,
       "objects":[{"id":"frame_picture","position":[4,4],"sprite":"Art/sheet.png"}]})");
        g.write("Game.game.json", gameWithSettings(concat(fontsSetting, R"(, "interfaces": ["UI/Frame.interface.json"])")));
        g.build();
        g.newSession();
        g.enter("Rooms/Kitchen.room.json");
        g.frames(1, 0.0);
        (void)g.joined();
    }

    room::RoomObject& object(std::string_view id) { return *g.runtime->activeRoom()->object(id); }
    room::RoomObject& framePicture() { return *g.runtime->interfaceScene("frame")->object("frame_picture"); }
    void call(std::string_view function, std::vector<script::Value> arguments)
    {
        REQUIRE(g.runtime->start(function, std::move(arguments)).has_value());
        g.frames(1, 0.0);
    }
    script::Value ref(const room::RoomObject& target) { return script::Value::fromObject(target.handle()); }
    std::optional<room::RoomSprite> drawn(std::string_view id)
    {
        const room::RoomObject& target = object(id);
        for (const auto& item : g.runtime->activeRoom()->drawList().items) {
            if (item.kind == room::RoomDrawKind::Object && g.runtime->activeRoom()->objects()[item.index].handle() == target.handle()) {
                return item.sprite;
            }
        }
        return std::nullopt;
    }
};

// A width x height image: column 0 transparent, the rest opaque red.
std::shared_ptr<const Image> testImage(int width, int height)
{
    Image image = Image::create({width, height}).value();
    for (int y = 0; y < height; ++y) {
        for (int x = 1; x < width; ++x) {
            auto pixel = image.pixel(x, y);
            pixel[0] = 255;
            pixel[3] = 255;
        }
    }
    return std::make_shared<const Image>(std::move(image));
}

} // namespace

SCHUIMM_TEST(Images_AnObjectShowsAnImageAnchoredLikeItsArtwork)
{
    ImageGame t;
    const auto picture = testImage(4, 2);
    // A static sprite: the pivot (32, 64) of a 64 x 64 sprite scales to the image's size.
    t.call("show", {t.ref(t.object("sign")), script::Value::fromImage(picture)});
    auto sign = t.drawn("sign");
    REQUIRE(sign.has_value());
    CHECK(sign->dynamic == picture);
    CHECK(!sign->image.has_value());
    CHECK(sign->destination == (RectF{98, 98, 4, 2}));
    CHECK(sign->source == (RectI{0, 0, 4, 2}));
    t.call("measure", {t.ref(t.object("sign"))});
    CHECK_EQ(t.g.joined(), std::string("4\n2\nvec2(4.0, 2.0)\nvec2(2.0, 2.0)\n"));
    // An explicit size; replacing the override.
    t.call("show_sized", {t.ref(t.object("sign")), script::Value::fromImage(picture), script::Value::fromVec2(128, 32)});
    sign = t.drawn("sign");
    REQUIRE(sign.has_value());
    CHECK(sign->destination == (RectF{36, 68, 128, 32}));
    t.call("measure", {t.ref(t.object("sign"))});
    CHECK_EQ(t.g.joined(), std::string("128\n32\nvec2(128.0, 32.0)\nvec2(64.0, 32.0)\n"));
    // artworkBounds follow the image; a reset restores the sprite.
    CHECK(t.g.runtime->activeRoom()->artworkBounds(t.object("sign")) == std::optional<RectF>(RectF{36, 68, 128, 32}));
    t.call("reset", {t.ref(t.object("sign"))});
    t.call("reset", {t.ref(t.object("sign"))}); // Idempotent.
    sign = t.drawn("sign");
    REQUIRE(sign.has_value());
    CHECK(!sign->dynamic);
    CHECK(sign->destination == (RectF{68, 36, 64, 64}));
    CHECK_EQ(t.g.joined(), std::string());

    // An animated object: the current frame's pivot, and the animation goes on underneath.
    t.call("show_sized", {t.ref(t.object("fan")), script::Value::fromImage(picture), script::Value::fromVec2(32, 32)});
    CHECK_EQ(t.object("fan").player().frameIndex(), 0u);
    CHECK(t.drawn("fan")->destination == (RectF{184, 68, 32, 32})); // Pivot (8, 16) of 16 x 16.
    t.g.frames(1, 0.1);
    CHECK_EQ(t.object("fan").player().frameIndex(), 1u);
    CHECK(t.drawn("fan")->destination == (RectF{196, 68, 32, 32})); // Pivot (4, 16) of 32 x 16.
    t.call("reset", {t.ref(t.object("fan"))});
    CHECK(t.drawn("fan")->destination == (RectF{196, 84, 32, 16}));

    // Without artwork: the image's top-left at the position (it was not drawn before).
    CHECK(!t.drawn("plain").has_value());
    t.call("show", {t.ref(t.object("plain")), script::Value::fromImage(picture)});
    CHECK(t.drawn("plain")->destination == (RectF{300, 100, 4, 2}));
    t.call("measure", {t.ref(t.object("plain"))});
    CHECK_EQ(t.g.joined(), std::string("4\n2\nvec2(4.0, 2.0)\nvec2(0.0, 0.0)\n"));

    // A text object: drawn as the image; text changes apply underneath and show after a reset.
    t.call("show", {t.ref(t.object("label")), script::Value::fromImage(picture)});
    auto label = t.drawn("label");
    REQUIRE(label.has_value());
    CHECK(label->destination == (RectF{100, 200, 4, 2}));
    t.call("relabel", {t.ref(t.object("label"))});
    CHECK_EQ(t.g.joined(), std::string("Changed\n"));
    CHECK(t.drawn("label")->dynamic == picture);
    t.call("reset", {t.ref(t.object("label"))});
    CHECK(!t.drawn("label").has_value()); // A text item again.
    CHECK_EQ(t.object("label").text()->value, std::string("Changed"));

    // Hidden objects keep the override and measure it.
    t.object("sign").setVisible(false);
    t.call("show", {t.ref(t.object("sign")), script::Value::fromImage(picture)});
    t.call("measure", {t.ref(t.object("sign"))});
    CHECK_EQ(t.g.joined(), std::string("4\n2\nvec2(4.0, 2.0)\nvec2(2.0, 2.0)\n"));
}

SCHUIMM_TEST(Images_InvalidRequestsKeepTheCurrentAppearance)
{
    ImageGame t;
    const auto picture = testImage(4, 2);
    t.call("show", {t.ref(t.object("sign")), script::Value::fromImage(picture)});
    for (const script::Value& size : {script::Value::fromVec2(0, 5), script::Value::fromVec2(-1, 1),
                                      script::Value::fromVec2(20000, 1), script::Value::fromVec2(std::nan(""), 1)}) {
        t.call("show_sized", {t.ref(t.object("sign")), script::Value::fromImage(testImage(8, 8)), size});
        CHECK(t.g.joined().contains("set_image(): the size"));
    }
    t.call("show_none", {t.ref(t.object("sign"))});
    CHECK(t.g.joined().contains("the image is None"));
    t.call("show", {script::Value::fromObject({}), script::Value::fromImage(picture)});
    CHECK(!t.g.joined().empty());
    const room::ImageOverride* kept = t.object("sign").imageOverride();
    REQUIRE(kept != nullptr);
    if (kept != nullptr) {
        CHECK(kept->image == picture);
        CHECK(kept->size == (Vec2{4, 2}));
    }
}

SCHUIMM_TEST(Images_PickingTestsTheImagesPixelsOrTheAuthoredArea)
{
    ImageGame t;
    const auto picture = testImage(4, 2); // Column 0 transparent.
    room::RoomInstance& room = *t.g.runtime->activeRoom();
    // Sign at 40 x 20: hotspot (20, 20), drawn at (80, 80); each image pixel is 10 x 10.
    t.call("show_sized", {t.ref(t.object("sign")), script::Value::fromImage(picture), script::Value::fromVec2(40, 20)});
    const auto at = [&](Vec2 p) { return room.entityAt(p).asReference(); };
    CHECK(at({85, 90}).isNull());                          // The transparent column.
    CHECK(at({90, 90}) == t.object("sign").handle());       // Its first opaque column.
    CHECK(at({119.9f, 99.9f}) == t.object("sign").handle()); // The far corner.
    CHECK(at({120, 90}).isNull());
    CHECK(at({100, 100}).isNull());
    // Text objects pick by the image, not the text rectangle.
    t.call("show_sized", {t.ref(t.object("label")), script::Value::fromImage(picture), script::Value::fromVec2(40, 20)});
    CHECK(at({105, 205}).isNull());
    CHECK(at({115, 205}) == t.object("label").handle());
    // An authored hit area stays the area.
    t.call("show_sized", {t.ref(t.object("pad")), script::Value::fromImage(picture), script::Value::fromVec2(100, 100)});
    CHECK(at({304, 204}) == t.object("pad").handle());
    CHECK(at({350, 250}).isNull());
    // A reset restores sprite picking.
    t.call("reset", {t.ref(t.object("sign"))});
    CHECK(at({85, 90}) == t.object("sign").handle());
    // Interface objects: the same, in screen space (the scene is at (10, 20)).
    InterfaceScene& frame = *t.g.runtime->interfaceScene("frame");
    t.call("show_sized", {t.ref(t.framePicture()), script::Value::fromImage(picture), script::Value::fromVec2(40, 20)});
    CHECK(frame.pick({15, 30}, {}).target.asReference().isNull());
    CHECK(frame.pick({25, 30}, {}).target.asReference() == t.framePicture().handle());
    CHECK(frame.artworkScreenBounds(t.framePicture()) == std::optional<RectF>(RectF{14, 24, 40, 20}));
}

SCHUIMM_TEST(Images_ImagesLiveWithTheObjectsShowingThemAndShareATexture)
{
    test::FakeRenderer renderer;
    ImageGame t;
    t.g.runtime.reset();
    ResourceCache<Image> images(*t.g.locator, loadImage);
    TextureCache textures(renderer, images);
    {
        Session s(t.g, &textures, &images);
        REQUIRE(s.runtime().enterRoom(asset("Rooms/Kitchen.room.json")).has_value());
        s.frames(1, 0.0);
        (void)t.g.joined();
        auto picture = testImage(4, 2);
        room::RoomInstance& room = *s.runtime().activeRoom();
        InterfaceScene& frame = *s.runtime().interfaceScene("frame");
        const auto show = [&](const room::RoomObject& target, script::Value size) {
            REQUIRE(s.runtime().start("show_sized", {script::Value::fromObject(target.handle()), script::Value::fromImage(picture), size}).has_value());
            s.frames(1, 0.0);
        };
        // One image on two room objects and an interface object, at different sizes: one upload.
        show(*room.object("sign"), script::Value::fromVec2(8, 4));
        show(*room.object("plain"), script::Value::fromVec2(40, 20));
        show(*frame.object("frame_picture"), script::Value::fromVec2(4, 2));
        CHECK_EQ(t.g.joined(), std::string());
        REQUIRE(s.session->draw(renderer).has_value());
        const DynamicTextureCache* cache = s.runtime().dynamicTextureCache();
        REQUIRE(cache != nullptr);
        CHECK_EQ(cache->uploads(), 1u);
        CHECK_EQ(cache->size(), 1u);
        std::size_t shown = 0;
        for (const Sprite& sprite : renderer.sprites) {
            if (sprite.texture == cache->find(picture)) ++shown;
        }
        CHECK_EQ(shown, 3u);
        REQUIRE(s.session->draw(renderer).has_value());
        CHECK_EQ(cache->uploads(), 1u);
        // Three objects hold the image (and the test).
        CHECK_EQ(picture.use_count(), 4);
        // Leaving the room releases its objects' images; the persistent interface keeps its own.
        REQUIRE(s.runtime().enterRoom(asset("Rooms/Garden.room.json")).has_value());
        s.frames(1, 0.0);
        CHECK_EQ(picture.use_count(), 2);
        CHECK(s.runtime().interfaceScene("frame")->object("frame_picture")->imageOverride() != nullptr);
        // Once nothing holds the image, its texture goes at the next draw.
        REQUIRE(s.runtime().start("reset", {script::Value::fromObject(frame.object("frame_picture")->handle())}).has_value());
        s.frames(1, 0.0);
        const Image* identity = picture.get();
        picture.reset();
        (void)identity;
        REQUIRE(s.session->draw(renderer).has_value());
        CHECK_EQ(s.runtime().dynamicTextureCache()->size(), 0u);
        s.session->releaseGraphics();
        CHECK(s.runtime().dynamicTextureCache() == nullptr);
    }
    textures.unloadAll();
    CHECK_EQ(renderer.liveTextures, 0);
}

// --- Automatic save thumbnails (SaveFiles.md, "Thumbnails of saves") ---------------------------------

SCHUIMM_TEST(Capture_ASaveGetsTheFrameDrawnAtItsBoundary)
{
    CaptureSession c;
    Session& s = *c.s;
    SaveRepository& saves = *s.session->saves();
    // The frame drawn after the request shows the moment of saving: the game, without the cursor,
    // fitted in the game's thumbnail bounds (160 x 160, so 160 x 90).
    s.start("save_auto");
    s.frames(1, 0.0);
    CHECK(s.runtime().context().saveRequest().has_value());
    c.draw();
    CHECK_EQ(c.renderer.readPixelsCalls, 1);
    CHECK(!saves.exists("auto")); // Saved at the next update, not while drawing.
    s.frames(1, 0.0);
    CHECK_EQ(c.g.joined(), std::string("saved True\n"));
    auto thumbnail = saves.readThumbnail("auto");
    REQUIRE((thumbnail.has_value() && thumbnail->has_value()));
    CHECK((*thumbnail)->size() == (Extent2D{160, 90}));
    CHECK((*thumbnail)->pixel(0, 0)[2] == 128); // The fake renderer's frame.
    // No frame drawn in between: saved without a thumbnail, not delayed.
    REQUIRE(saves.remove("auto").has_value());
    s.start("save_auto");
    s.frames(2, 0.0);
    CHECK_EQ(c.g.joined(), std::string("saved True\n"));
    CHECK(!saves.readThumbnail("auto").value().has_value());
    // A frame that cannot be read back: saved without a thumbnail.
    c.renderer.readPixelsFailure = Error{ErrorCode::GraphicsFailure, "the GPU said no"};
    s.start("save_auto");
    s.frames(1, 0.0);
    c.draw();
    s.frames(1, 0.0);
    CHECK_EQ(c.g.joined(), std::string("saved True\n"));
    CHECK(!saves.readThumbnail("auto").value().has_value());
    c.renderer.readPixelsFailure.reset();
    // An image of the caller's own is the thumbnail as it is (no frame of the save's own).
    const int reads = c.renderer.readPixelsCalls;
    s.start("save_given");
    s.frames(1, 0.0);
    c.draw(); // Serves capture_thumbnail(); the save still waits for its caller's image.
    CHECK_EQ(c.renderer.readPixelsCalls, reads + 1);
    s.frames(2, 0.0);
    CHECK_EQ(c.g.joined(), std::string("saved True\n"));
    auto given = saves.readThumbnail("given");
    REQUIRE((given.has_value() && given->has_value()));
    CHECK((*given)->size() == (Extent2D{40, 23})); // The caller's image, not the game's bounds.
}

// --- Scenery layers (Rooms.md, "Scenery layers") -------------------------------------------------

namespace {

constexpr std::string_view layerScript = R"(var kept_sky: layer
var kept_frame: layer

func probe_layers():
	var found: layer = get_layer("sky")
	print(is_valid(found))
	print(found == sky)
	print(get_layer("mug") == None)
	print(get_layer("panel_frame") == None)
	print(get_position(sky))
	set_position(sky, vec2(5, 6))
	print(get_position(sky))
	set_visible(sky, False)
	print(is_visible(sky))
	print(blocks_picking(sky))
	set_blocks_picking(sky, True)
	print(blocks_picking(sky))
	print(get_size(sky))
	print(get_hotspot(sky))
	var widened: entity = sky
	print(as_layer(widened) == sky)
	print(as_object(widened) == None)
	print(as_layer(get_object("mug")) == None)
	var missing: layer
	print(is_valid(missing))
	var all: array[layer] = [sky, flag]
	print(len(all))
	print(all[1] == flag)
	print(get_animation(flag))
	print(is_pauseable(flag))
	set_pauseable(flag, False)
	print(is_pauseable(flag))
	kept_sky = sky

func name_layer():
	print(get_name(sky))

func make_interactive():
	set_interactive(sky, True)

func speak_layer():
	say(sky, "Hello")

func walk_to_layer():
	walk_to_entity(get_actor("cook"), sky)

func animate_static_layer():
	play_animation(sky, "wave")

func play_once():
	wait(play_animation(flag, "once"))
	print("flag done")

func stop_flag():
	stop_animation(flag)

func hold_flag():
	pause_animation(flag)

func release_flag():
	resume_animation(flag)

func check_kept():
	print(is_valid(kept_sky))
	print(kept_sky == get_layer("sky"))

func probe_interface_layers():
	var frame: layer = get_interface_layer(get_interface("panel"), "panel_frame")
	print(frame == panel_frame)
	print(get_interface_layer(get_interface("panel"), "missing") == None)
	set_position(frame, vec2(7, 8))
	kept_frame = frame

func probe_depth():
	print(get_depth(sky))
	set_depth(sky, -40.5)
	print(get_depth(sky))
	print(get_depth(get_actor("cook")))
	set_depth(get_actor("cook"), 250.0)
	set_position(get_actor("cook"), vec2(100, 10))
	print(get_depth(get_actor("cook")))
	print(get_depth(get_object("mug")))

func depth_of_interface_layer():
	set_depth(panel_frame, 3.0)

func huge_depth():
	set_depth(sky, 1.0e9)

func probe_appearance():
	print(get_parallax(sky))
	set_parallax(sky, vec2(0.5, 0.25))
	print(get_parallax(sky))
	set_zoom_factor(get_actor("cook"), 0.0)
	print(get_zoom_factor(get_actor("cook")))
	set_opacity(get_object("mug"), 0.25)
	print(get_opacity(get_object("mug")))
	print(is_visible(get_object("mug")))
	set_tint(get_object("mug"), "#ff8000")
	print(get_tint(get_object("mug")))
	set_rotation(sky, -45.0)
	print(get_rotation(sky))
	set_flip_x(sky, True)
	print(is_flipped_x(sky))
	print(is_flipped_y(get_object("mug")))
	set_opacity(panel_frame, 0.5)
	set_rotation(panel_frame, 370.0)
	print(get_rotation(panel_frame))
	print(get_position(get_object("mug")))

func parallax_of_interface_layer():
	set_parallax(panel_frame, vec2(0, 0))

func translucent_tint():
	set_tint(sky, "#FF000080")

func too_opaque():
	set_opacity(sky, 1.5)

func infinite_rotation():
	set_rotation(sky, 1.0e300)

func probe_light():
	print(get_light_map())
	set_light_map("night")
	print(get_light_map())
	print(is_light_map_enabled(get_actor("cook")))
	print(is_light_map_enabled(sky))
	print(is_light_map_enabled(get_object("mug")))
	set_light_map_enabled(sky, True)
	set_light_map_enabled(get_actor("cook"), False)
	print(is_light_map_enabled(sky))
	print(is_light_map_enabled(get_actor("cook")))
	set_light_map("")
	print(get_light_map() == "")

func unknown_light_map():
	set_light_map("moon")

func light_interface_layer():
	set_light_map_enabled(panel_frame, True)

func probe_perspective():
	print(is_perspective_scaling(get_actor("cook")))
	print(is_perspective_scaling(sky))
	print(is_perspective_scaling(get_object("oven")))
	print(get_effective_scale(get_object("oven")))
	set_perspective_scaling(get_object("oven"), True)
	print(get_effective_scale(get_object("oven")))
	set_perspective_scaling(sky, True)
	print(get_effective_scale(sky))
	print(get_effective_scale(panel_frame))
	set_perspective_scaling(get_actor("cook"), True)
	print(get_effective_scale(get_actor("cook")))
	set_perspective_scaling(get_object("oven"), False)
	print(get_effective_scale(get_object("oven")))

func scale_interface_layer():
	set_perspective_scaling(panel_frame, True)

func probe_manual_scale():
	var size: vec2 = get_size(sky)
	var hotspot: vec2 = get_hotspot(sky)
	var speed: float = get_walk_speed(get_actor("cook"))
	print(get_scale(sky))
	set_scale(sky, vec2(2, 0.5))
	print(get_scale(sky))
	print(get_size(sky) == size)
	print(get_hotspot(sky) == hotspot)
	set_scale(get_object("mug"), 3)
	print(get_scale(get_object("mug")))
	set_scale(panel_frame, vec2(0.5, 4))
	print(get_effective_scale(panel_frame))
	set_scale(get_actor("cook"), vec2(1.5, 2))
	print(get_scale(get_actor("cook")))
	print(get_walk_speed(get_actor("cook")) == speed)
	set_perspective_scaling(get_object("oven"), True)
	set_scale(get_object("oven"), vec2(2, 4))
	print(get_effective_scale(get_object("oven")))
	print(get_scale(get_object("oven")))

func probe_actor_rotation():
	var cook: actor = get_actor("cook")
	var depth: float = get_depth(cook)
	set_rotation(cook, -45.0)
	print(get_rotation(cook))
	set_rotation(cook, 720.0 + 30.0)
	print(get_rotation(cook))
	print(get_depth(cook) == depth)
	walk_to(cook, vec2(250, 100))
	print(get_position(cook))
	print(get_direction(cook))
	print(get_rotation(cook))

func infinite_actor_rotation():
	set_rotation(get_actor("cook"), 1.0e300)

func zero_scale():
	set_scale(sky, 0.0)

func negative_scale_axis():
	set_scale(sky, vec2(1, -1))

func huge_scale_axis():
	set_scale(get_actor("cook"), vec2(1001, 1))

func check_interface_layer():
	print(is_valid(kept_frame))
	print(get_position(kept_frame))
	print(kept_frame == panel_frame)
)";

constexpr std::string_view layeredKitchen = R"({ "version": 1, "id": "kitchen", "size": { "width": 400, "height": 300 },
  "script": "Rooms/Kitchen.sch",
  "light_maps": { "day": "Art/sheet.png", "night": "Art/sheet.png" }, "light_map": "day",
  "scale_map": { "type": "linear", "points": [ { "y": 0, "scale": 0.5 }, { "y": 300, "scale": 2.0 } ] },
  "navigation": { "walkable_areas": [ { "id": "floor", "points": [[0, 0], [400, 0], [400, 300], [0, 300]] } ] },
  "layers": [ { "id": "sky", "sprite": "Art/sheet.png", "position": [0, 0] },
              { "id": "flag", "position": [300, 40], "animation_resources": { "main": "Art/flag.anim.json" },
                "animations": { "wave": { "resource": "main", "clip": "wave" }, "once": { "resource": "main", "clip": "once" } },
                "default_animation": "wave" } ],
  "objects": [ { "id": "mug", "position": [50, 50] }, { "id": "oven", "position": [200, 50] } ],
  "actors": [ { "id": "cook", "actor": "Actors/Cook.actor.json", "position": [100, 100] },
              { "id": "cook_2", "actor": "Actors/Cook.actor.json", "position": [300, 200] } ] })";

constexpr std::string_view flagAnimation = R"({ "version": 1, "clips": {
  "wave": { "fps": 60, "loop": true, "frames": [ { "image": "Art/sheet.png", "source": [0, 0, 8, 8], "pivot": [4, 8], "hold": 6 } ] },
  "once": { "fps": 60, "loop": false, "frames": [ { "image": "Art/sheet.png", "source": [0, 0, 8, 8], "pivot": [4, 8], "hold": 3 },
                                      { "image": "Art/sheet.png", "source": [8, 0, 8, 8], "pivot": [4, 8], "hold": 3 } ] }
} })";

void writeLayeredGame(Game& g, std::string_view extraScript = {})
{
    g.write("Scripts/Interface.sch", concat(interfaceScript, "\n", layerScript, extraScript));
    g.write("Art/flag.anim.json", flagAnimation);
    g.write("Rooms/Kitchen.room.json", layeredKitchen);
    g.write("UI/Panel.interface.json", R"({"version":1,"persistent":true,"id":"panel","visible":true,
        "layers":[{"id":"panel_frame","sprite":"Art/sheet.png","position":[1,2]}]})");
    g.write("Game.game.json", gameWithSettings(R"("interfaces":["UI/Panel.interface.json"])"));
    g.build();
    g.newSession();
    g.enter("Rooms/Kitchen.room.json");
    (void)g.joined();
}

} // namespace

SCHUIMM_TEST(Layers_ScriptsFindAndControlLayers)
{
    Game g;
    writeLayeredGame(g);
    REQUIRE(g.runtime->start("probe_layers").has_value());
    g.frames();
    CHECK_EQ(g.joined(), std::string("True\nTrue\nTrue\nTrue\nvec2(0.0, 0.0)\nvec2(5.0, 6.0)\nFalse\nFalse\nTrue\n"
                                     "vec2(64.0, 64.0)\nvec2(0.0, 0.0)\nTrue\nTrue\nTrue\nFalse\n2\nTrue\nwave\nTrue\nFalse\n"));
    const room::SceneryLayer* sky = g.runtime->activeRoom()->layer("sky");
    REQUIRE(sky != nullptr);
    CHECK(sky->position() == (Vec2{5, 6}));
    CHECK(!sky->visible());
    CHECK(sky->blocksPicking());
    CHECK(sky->definition().position == (Vec2{0, 0})); // The definition never changes.
}

SCHUIMM_TEST(Layers_AreNotInteractive)
{
    Game g;
    writeLayeredGame(g);
    for (const char* name : {"name_layer", "make_interactive", "speak_layer", "walk_to_layer"}) {
        REQUIRE(g.runtime->start(name).has_value());
        g.frames();
        const std::string text = g.joined();
        if (!text.contains("scenery layers do not support this operation")) std::fprintf(stderr, "%s: %s\n", name, text.c_str());
        CHECK(text.contains("scenery layers do not support this operation"));
    }
    REQUIRE(g.runtime->start("animate_static_layer").has_value());
    g.frames();
    CHECK(g.joined().contains("layer 'sky' has no animations"));
}

SCHUIMM_TEST(Layers_AnimationsFinishPauseAndCancel)
{
    Game g;
    writeLayeredGame(g);
    // Six ticks: the playback finishes within the first frame (0.1 s).
    REQUIRE(g.runtime->start("play_once").has_value());
    g.frames(2);
    CHECK_EQ(g.joined(), std::string("flag done\n"));

    // Paused playbacks wait; resumed ones finish.
    REQUIRE(g.runtime->start("play_once").has_value());
    REQUIRE(g.runtime->start("hold_flag").has_value());
    g.frames(3);
    CHECK_EQ(g.joined(), std::string());
    REQUIRE(g.runtime->start("release_flag").has_value());
    g.frames(2);
    CHECK_EQ(g.joined(), std::string("flag done\n"));

    // Stopping cancels the waiter.
    REQUIRE(g.runtime->start("play_once").has_value());
    REQUIRE(g.runtime->start("stop_flag").has_value());
    g.frames(3);
    CHECK(!g.joined().contains("flag done"));

    // Leaving the room ends the layer, and its playback with it.
    REQUIRE(g.runtime->start("play_once").has_value());
    g.enter("Rooms/Garden.room.json");
    g.frames(3);
    CHECK(!g.joined().contains("flag done"));
}

SCHUIMM_TEST(Layers_HandlesExpireWithTheirRoomAndNeverRebind)
{
    Game g;
    writeLayeredGame(g);
    REQUIRE(g.runtime->start("probe_layers").has_value());
    g.frames();
    (void)g.joined();
    g.enter("Rooms/Garden.room.json");
    REQUIRE(g.runtime->start("check_kept").has_value());
    g.frames();
    CHECK_EQ(g.joined(), std::string("False\nFalse\n")); // Stale is not null: no layer in the garden.
    g.enter("Rooms/Kitchen.room.json");
    (void)g.joined();
    REQUIRE(g.runtime->start("check_kept").has_value());
    g.frames();
    CHECK_EQ(g.joined(), std::string("False\nFalse\n")); // A new instance: the old handle stays stale.
    // Authored defaults return with the new instance.
    const room::SceneryLayer* sky = g.runtime->activeRoom()->layer("sky");
    REQUIRE(sky != nullptr);
    CHECK(sky->position() == (Vec2{0, 0}));
    CHECK(sky->visible());
}

SCHUIMM_TEST(Layers_PersistentInterfaceLayersKeepTheirState)
{
    Game g;
    writeLayeredGame(g);
    REQUIRE(g.runtime->start("probe_interface_layers").has_value());
    g.frames();
    CHECK_EQ(g.joined(), std::string("True\nTrue\n"));
    g.enter("Rooms/Garden.room.json");
    (void)g.joined();
    REQUIRE(g.runtime->start("check_interface_layer").has_value());
    g.frames();
    CHECK_EQ(g.joined(), std::string("True\nvec2(7.0, 8.0)\nTrue\n"));
}

SCHUIMM_TEST(Layers_PauseFreezesPauseableLayers)
{
    Game g;
    writeLayeredGame(g);
    room::RoomInstance& room = *g.runtime->activeRoom();
    room::SceneryLayer& flag = *room.layer("flag");
    g.runtime->context().setGamePaused(true);
    const auto position = flag.player().position();
    g.frames(1, 0.05); // Three timeline frames: half of the looping clip.
    CHECK_EQ(flag.player().position(), position); // Inherits the room's pauseability.
    flag.setPauseable(false);
    g.frames(1, 0.05); // Three timeline frames: half of the looping clip.
    CHECK(flag.player().position() > position);
    g.runtime->context().setGamePaused(false);
}

SCHUIMM_TEST(Layers_DepthNativesApplyToRoomEntitiesOnly)
{
    Game g;
    writeLayeredGame(g);
    REQUIRE(g.runtime->start("probe_depth").has_value());
    g.frames();
    CHECK_EQ(g.joined(), std::string("0.0\n-40.5\n100.0\n250.0\n50.0\n"));
    CHECK(g.runtime->activeRoom()->layer("sky")->depth() == -40.5f);
    REQUIRE(g.runtime->start("depth_of_interface_layer").has_value());
    g.frames();
    CHECK(g.joined().contains("depth belongs to room actors, objects and layers"));
    REQUIRE(g.runtime->start("huge_depth").has_value());
    g.frames();
    CHECK(g.joined().contains("the depth must be finite"));
}

// Milestone 4.9 Part II: the light map natives select the room's maps and set which room
// entities take part; interface entities are refused, and failed changes change nothing.
SCHUIMM_TEST(LightMaps_NativesSelectMapsAndParticipation)
{
    Game g;
    writeLayeredGame(g);
    room::RoomInstance* room = g.runtime->activeRoom();
    REQUIRE(room != nullptr);
    CHECK_EQ(room->lightMap(), std::string("day")); // The authored selection.
    REQUIRE(g.runtime->start("probe_light").has_value());
    g.frames();
    CHECK_EQ(g.joined(), std::string("day\nnight\nTrue\nFalse\nFalse\nTrue\nFalse\nTrue\n"));
    CHECK(room->lightMap().empty());
    CHECK(room->layer("sky")->lightMapEnabled());
    CHECK(!room->actor("cook")->lightMapEnabled());
    REQUIRE(g.runtime->start("unknown_light_map").has_value());
    g.frames();
    CHECK(g.joined().contains("room 'kitchen' has no light map 'moon' (it declares day, night)"));
    CHECK(room->lightMap().empty()); // Unchanged.
    REQUIRE(g.runtime->start("light_interface_layer").has_value());
    g.frames();
    CHECK(g.joined().contains("light maps belong to room actors, objects and layers, not to interface scenes and items"));
}

SCHUIMM_TEST(Perspective_NativesControlParticipationAndEffectiveScale)
{
    Game g;
    writeLayeredGame(g);
    room::RoomInstance* room = g.runtime->activeRoom();
    REQUIRE(room != nullptr);
    REQUIRE(g.runtime->start("probe_perspective").has_value());
    g.frames();
    // The cook's resource opts out; objects and layers default to off. The oven stands at y 50:
    // 0.5 + 1.5 * 50 / 300 = 0.75; the sky at y 0: 0.5; the cook at y 100: 1.0.
    CHECK_EQ(g.joined(), std::string("False\nFalse\nFalse\nvec2(1.0, 1.0)\nvec2(0.75, 0.75)\nvec2(0.5, 0.5)\nvec2(1.0, 1.0)\nvec2(1.0, 1.0)\nvec2(1.0, 1.0)\n"));
    CHECK(room->layer("sky")->perspectiveScaling());
    CHECK(!room->object("oven")->perspectiveScaling());
    CHECK(room->actor("cook")->perspectiveScaling());
    REQUIRE(g.runtime->start("scale_interface_layer").has_value());
    g.frames();
    CHECK(g.joined().contains("perspective scales belong to room actors, objects and layers, not to interface scenes and items"));
}

SCHUIMM_TEST(Layers_AppearanceNativesCheckValuesAndCapabilities)
{
    Game g;
    writeLayeredGame(g);
    REQUIRE(g.runtime->start("probe_appearance").has_value());
    g.frames();
    CHECK_EQ(g.joined(), std::string("vec2(1.0, 1.0)\nvec2(0.5, 0.25)\n0.0\n0.25\nTrue\n#FF8000\n315.0\nTrue\nFalse\n10.0\n"
                                     "vec2(50.0, 50.0)\n"));
    const room::SceneryLayer* sky = g.runtime->activeRoom()->layer("sky");
    REQUIRE(sky != nullptr);
    CHECK(sky->appearance().parallax == (Vec2{0.5f, 0.25f}));
    CHECK(sky->appearance().flipX);
    const struct {
        const char* function;
        const char* message;
    } failures[] = {{"parallax_of_interface_layer", "parallax and zoom factors belong to room actors, objects and layers"},
                    {"translucent_tint", "a tint is an opaque colour"},
                    {"too_opaque", "the opacity must be from 0 to 1"},
                    {"infinite_rotation", "the rotation must be finite"}};
    for (const auto& failure : failures) {
        REQUIRE(g.runtime->start(failure.function).has_value());
        g.frames();
        const std::string text = g.joined();
        if (!text.contains(failure.message)) std::fprintf(stderr, "%s: %s\n", failure.function, text.c_str());
        CHECK(text.contains(failure.message));
    }
    CHECK(sky->appearance().opacity == 1.0f); // Failed changes change nothing.
}

SCHUIMM_TEST(Appearance_ActorsTurnWithoutChangingWhereTheyAreOrGo)
{
    Game g;
    writeLayeredGame(g);
    room::ActorInstance& cook = *g.runtime->activeRoom()->actor("cook");
    REQUIRE(cook.setPosition({100, 100}).has_value());
    REQUIRE(g.runtime->start("probe_actor_rotation").has_value());
    g.frames(600, 1.0 / 60.0);
    // Normalized; walking, its facing and the depth are those of an unturned actor.
    CHECK_EQ(g.joined(), std::string("315.0\n30.0\nTrue\nvec2(250.0, 100.0)\nDirection.EAST\n30.0\n"));
    REQUIRE(g.runtime->start("infinite_actor_rotation").has_value());
    g.frames();
    CHECK(g.joined().contains("the rotation must be finite"));
    CHECK(cook.appearance().rotation == 30.0f); // Unchanged.
}

SCHUIMM_TEST(Appearance_ManualScaleNativesCoverEveryEntity)
{
    Game g;
    writeLayeredGame(g);
    REQUIRE(g.runtime->start("probe_manual_scale").has_value());
    g.frames();
    // The oven stands where the perspective scale is 0.75 (Perspective_NativesControl...).
    CHECK_EQ(g.joined(), std::string("vec2(1.0, 1.0)\nvec2(2.0, 0.5)\nTrue\nTrue\nvec2(3.0, 3.0)\nvec2(0.5, 4.0)\n"
                                     "vec2(1.5, 2.0)\nTrue\nvec2(1.5, 3.0)\nvec2(2.0, 4.0)\n"));
    room::RoomInstance& room = *g.runtime->activeRoom();
    CHECK((room.layer("sky")->appearance().scale == Vec2{2.0f, 0.5f}));
    CHECK((room.actor("cook")->scale() == Vec2{1.5f, 2.0f}));
    for (const char* function : {"zero_scale", "negative_scale_axis", "huge_scale_axis"}) {
        REQUIRE(g.runtime->start(function).has_value());
        g.frames();
        const std::string text = g.joined();
        if (!text.contains("the scale must be from 0.001 to 1000 on each axis")) std::fprintf(stderr, "%s: %s\n", function, text.c_str());
        CHECK(text.contains("the scale must be from 0.001 to 1000 on each axis"));
    }
    // Failed changes change nothing.
    CHECK((room.layer("sky")->appearance().scale == Vec2{2.0f, 0.5f}));
    CHECK((room.actor("cook")->scale() == Vec2{1.5f, 2.0f}));
}

// --- Forced and continuous walking ---

namespace {

std::string clipOf(const room::ActorInstance& actor) { return actor.player().clip().clip().name; }

std::string chainScript()
{
    std::string text;
    for (const std::string_view first : {"walk_to", "force_walk_to"}) {
        for (const std::string_view second : {"walk_to", "force_walk_to"}) {
            text += concat("func chain_", first, "_", second, "():\n",
                           "\tvar cook: actor = get_actor(\"cook\")\n",
                           "\t", first, "(cook, vec2(150, 100))\n",
                           "\tprint(\"first \" + get_animation(cook))\n",
                           "\t", second, "(cook, vec2(250, 100))\n",
                           "\tprint(\"second\")\n\n");
        }
    }
    return text;
}

} // namespace

SCHUIMM_TEST(Runtime_ChainedWalksContinueTheWalkClip)
{
    Game g(chainScript());
    g.enter("Rooms/Kitchen.room.json");
    auto& room = *g.runtime->activeRoom();
    room::ActorInstance& cook = *room.actor("cook");
    room::ActorInstance& reference = *room.actor("cook_2"); // Walks one long line meanwhile.
    for (const std::string_view first : {"walk_to", "force_walk_to"}) {
        for (const std::string_view second : {"walk_to", "force_walk_to"}) {
            REQUIRE(cook.setPosition({100, 100}).has_value());
            REQUIRE(reference.setPosition({300, 200}).has_value());
            REQUIRE(g.runtime->start(concat("chain_", first, "_", second)).has_value());
            g.frames(1, 1.0 / 60.0);
            REQUIRE(cook.isWalking());
            // Started at the same point of the frame as the cook's walk.
            REQUIRE(room.walkTo(reference, {20, 200}).has_value());
            const std::uint64_t generation = cook.player().playbackGeneration();
            const std::uint64_t selection = cook.animationSelection();
            int guard = 0;
            while (!std::ranges::contains(g.output, std::string("second")) && ++guard < 1000) {
                g.frames(1, 1.0 / 60.0);
                CHECK(!cook.pendingIdle()); // Settled before every frame is drawn.
                CHECK(!g.runtime->snapshotIneligibility());
                if (std::ranges::contains(g.output, std::string("second"))) break;
                // Through the first arrival and the second request: one clip, never restarted.
                CHECK(clipOf(cook) == "walk");
                CHECK(cook.player().playbackGeneration() == generation);
                CHECK(cook.animationSelection() == selection);
                CHECK(cook.player().position() == reference.player().position());
            }
            // The terminal arrival is idle by the end of its frame.
            CHECK(cook.position() == (Vec2{250, 100}));
            CHECK(clipOf(cook) == "idle");
            CHECK(!cook.pendingIdle());
            CHECK(cook.movement().mode == (second == "walk_to" ? room::MovementMode::Navigated : room::MovementMode::Forced));
            // Right after the first arrival get_animation still reports the walk that is playing.
            CHECK_EQ(g.joined(), std::string("first walk\nsecond\n"));
        }
    }
}

SCHUIMM_TEST(Runtime_WhatFollowsAnArrivalDecidesTheAnimation)
{
    Game g(R"(func then_wait():
	walk_to(get_actor("cook"), vec2(150, 100))
	wait(1.0)
	print("waited")

func then_animate():
	var cook: actor = get_actor("cook")
	force_walk_to(cook, vec2(200, 100))
	play_animation(cook, "walk")
	print(get_animation(cook))

func then_print():
	walk_to(get_actor("cook"), vec2(250, 100))
	print("walked")

func here():
	var cook: actor = get_actor("cook")
	force_walk_to(cook, get_position(cook))
	walk_to(cook, get_position(cook))
	print("here")

func bad_force():
	force_walk_to(get_actor("cook"), vec2(0.0, 1.0e9))

func spawned():
	spawn force_walk_to(get_actor("cook"), vec2(-40, 100))
	print("spawned")
)");
    g.enter("Rooms/Kitchen.room.json");
    auto& room = *g.runtime->activeRoom();
    room::ActorInstance& cook = *room.actor("cook");

    REQUIRE(g.runtime->start("then_wait").has_value());
    g.frames(1, 0.0);
    g.frames(5, 0.1); // Arrives in the fifth frame (50 px at 100 px/s).
    CHECK(cook.movementStatus() == room::MovementStatus::Completed);
    CHECK(clipOf(cook) == "idle");
    // The pending idle exists only inside a frame: between the room update and the scripts.
    REQUIRE(g.runtime->start("then_print").has_value());
    g.frames(1, 0.0);
    g.frames(9, 0.1);
    g.runtime->update(0.1); // Arrives; the scripts have not run yet.
    CHECK(cook.pendingIdle());
    const auto reason = g.runtime->snapshotIneligibility();
    REQUIRE(reason.has_value());
    g.host.update(0.1);
    CHECK(!cook.pendingIdle());
    CHECK(!g.runtime->snapshotIneligibility());
    CHECK(clipOf(cook) == "idle");
    g.frames(10, 0.1);
    CHECK_EQ(g.joined(), std::string("waited\nwalked\n"));

    // An explicit animation right after the arrival wins over the pending idle.
    REQUIRE(cook.setPosition({100, 100}).has_value());
    REQUIRE(g.runtime->start("then_animate").has_value());
    g.frames(1, 0.0);
    g.frames(10, 0.1);
    CHECK(cook.position() == (Vec2{200, 100}));
    CHECK(clipOf(cook) == "walk");
    g.frames(3, 0.1);
    CHECK(clipOf(cook) == "walk");
    CHECK_EQ(g.joined(), std::string("walk\n"));

    // Zero-distance requests complete at once; an invalid one fails the caller and changes nothing.
    REQUIRE(cook.setPosition({100, 100}).has_value());
    REQUIRE(g.runtime->start("here").has_value());
    g.frames(1, 0.0);
    CHECK_EQ(g.joined(), std::string("here\n"));
    CHECK(clipOf(cook) == "walk"); // Still then_animate's explicit animation: nothing changed it.
    REQUIRE(g.runtime->start("bad_force").has_value());
    g.frames(1, 0.0);
    const std::string failed = g.joined();
    CHECK(failed.contains("force_walk_to"));
    CHECK(failed.contains("not a finite position within"));
    CHECK(cook.position() == (Vec2{100, 100}));

    // spawn: the caller goes on, the walk leaves the room.
    REQUIRE(g.runtime->start("spawned").has_value());
    g.frames(2, 0.0); // The spawned walk starts in the next update.
    CHECK_EQ(g.joined(), std::string("spawned\n"));
    CHECK(cook.isWalking());
    g.frames(20, 0.1);
    CHECK(cook.position() == (Vec2{-40, 100}));
    CHECK(clipOf(cook) == "idle");
    CHECK(g.joined().empty());
}

SCHUIMM_TEST(Runtime_AZeroDistanceWalkDuringTheScriptsEndsIdleInTheSameFrame)
{
    // A walk completed by the scripts themselves (a zero-distance request while walking) leaves
    // an idle pending that no room update saw: it still settles before the frame is drawn.
    std::string script = R"(func long_walk():
	walk_to(get_actor("cook"), vec2(300, 100))
	print("long walk over")
)";
    for (const std::string_view request : {"walk_to", "force_walk_to"}) {
        script += concat("\nfunc stay_", request, "():\n\tvar cook: actor = get_actor(\"cook\")\n\t", request,
                         "(cook, get_position(cook))\n\tprint(\"stayed \" + get_animation(cook))\n");
        script += concat("\nfunc stay_and_go_", request, "():\n\tvar cook: actor = get_actor(\"cook\")\n\t", request,
                         "(cook, get_position(cook))\n\twalk_to(cook, vec2(320, 100))\n\tprint(\"went\")\n");
    }
    Game g(script);
    g.enter("Rooms/Kitchen.room.json");
    room::ActorInstance& cook = *g.runtime->activeRoom()->actor("cook");
    for (const std::string_view request : {"walk_to", "force_walk_to"}) {
        for (const bool go : {false, true}) {
            REQUIRE(cook.setPosition({100, 100}).has_value());
            const auto longWalk = g.runtime->start("long_walk");
            REQUIRE(longWalk.has_value());
            g.frames(1, 0.0);
            g.frames(5, 0.1);
            REQUIRE(cook.isWalking());
            const room::MovementRequestId first = cook.movement().request;
            const std::uint64_t generation = cook.player().playbackGeneration();
            const std::uint64_t selection = cook.animationSelection();
            REQUIRE(g.runtime->start(concat(go ? "stay_and_go_" : "stay_", request)).has_value());
            // The room update: still walking, nothing pending.
            g.runtime->update(0.1);
            CHECK(cook.isWalking());
            CHECK(!cook.pendingIdle());
            // The scripts replace the walk by one that completes at once.
            g.host.update(0.1);
            CHECK(cook.movement().request != first);
            CHECK(!cook.pendingIdle()); // Settled after the scripts, before drawing.
            CHECK(!g.runtime->snapshotIneligibility());
            if (go) {
                // The walk that follows at once keeps the walk clip playing.
                CHECK(cook.isWalking());
                CHECK(clipOf(cook) == "walk");
                CHECK(cook.player().playbackGeneration() == generation);
                CHECK(cook.animationSelection() == selection);
                g.frames(40, 0.1);
                CHECK_EQ(g.joined(), std::string("went\n"));
                CHECK(clipOf(cook) == "idle");
            } else {
                CHECK(!cook.isWalking());
                CHECK(cook.movementStatus() == room::MovementStatus::Completed);
                CHECK(cook.movement().mode == (request == "walk_to" ? room::MovementMode::Navigated : room::MovementMode::Forced));
                CHECK(clipOf(cook) == "idle");
                CHECK(cook.animation() == "idle");
                // The script saw the walk animation still playing right after its request.
                CHECK_EQ(g.joined(), std::string("stayed walk\n"));
                g.frames(1, 0.1); // The waiter of the replaced walk hears of it at the next publish.
                CHECK(g.joined().empty());
            }
            // The replaced walk's waiter is cancelled ("replaced"), as for any replacement: it never
            // printed, and it is over (cancelled, or already released).
            const auto state = g.host.scheduler().state(*longWalk);
            CHECK(!state.has_value() || *state == script::CoroutineState::Cancelled);
        }
    }
}

SCHUIMM_TEST(Runtime_ForcedWalksRespectTheGamePause)
{
    Game g(R"(func pauseable_walk():
	force_walk_to(get_actor("cook"), vec2(200, 100))
	print("cook arrived")

func unpauseable_walk():
	var other: actor = get_actor("cook_2")
	set_pauseable(other, False)
	force_walk_to(other, vec2(300, 150))
	print("cook_2 arrived")

func pause():
	pause_game()
)");
    g.enter("Rooms/Kitchen.room.json");
    auto& room = *g.runtime->activeRoom();
    room::ActorInstance& cook = *room.actor("cook");
    room::ActorInstance& other = *room.actor("cook_2");
    REQUIRE(g.runtime->start("pauseable_walk").has_value());
    REQUIRE(g.runtime->start("unpauseable_walk").has_value());
    g.frames(1, 0.0);
    REQUIRE(g.runtime->start("pause").has_value());
    g.frames(1, 0.0);
    g.frames(10, 0.1);
    CHECK(cook.position() == (Vec2{100, 100})); // Frozen.
    CHECK(cook.isWalking());
    // The unpauseable actor arrived and turned idle, although its (pauseable) waiter is frozen.
    CHECK(other.position() == (Vec2{300, 150}));
    CHECK(clipOf(other) == "idle");
    CHECK(!other.pendingIdle());
    CHECK(g.joined().empty());
    g.runtime->context().setGamePaused(false); // (A pauseable coroutine could not resume it.)
    g.frames(10, 0.1);
    CHECK(cook.position() == (Vec2{200, 100}));
    CHECK(clipOf(cook) == "idle");
    CHECK_EQ(g.joined(), std::string("cook_2 arrived\ncook arrived\n"));
}

SCHUIMM_TEST(Runtime_ApproachArrivalsEndIdleFacingTheTarget)
{
    Game g(approachScript);
    enterApproachRoom(g);
    room::ActorInstance& cook = *g.runtime->activeRoom()->actor("cook");
    REQUIRE(g.runtime->start("approach_oven").has_value());
    g.frames(1, 0.0);
    int guard = 0;
    while (!std::ranges::contains(g.output, std::string("arrived")) && ++guard < 100) {
        g.frames(1, 0.1);
        CHECK(!cook.pendingIdle());
    }
    CHECK(cook.position() == (Vec2{400, 80}));
    CHECK(cook.facing() == room::Facing::West);
    CHECK(clipOf(cook) == "idle");
    CHECK(!cook.pendingIdle());
    CHECK_EQ(g.joined(), std::string("arrived\n"));
}

// --- Camera direction (Adventure.md, "The camera") ------------------------------------------------

namespace {

// Over: cancelled, or already released.
bool cancelled(Game& g, script::CoroutineHandle handle)
{
    const auto state = g.host.scheduler().state(handle);
    return !state.has_value() || *state == script::CoroutineState::Cancelled;
}

// The kitchen (400 x 300) seen through a 200 x 100 view: at zoom 1 the camera centre stays within
// x 100..300 and y 50..250.
constexpr std::string_view cameraScript = R"(func follow(smoothing: float, zone: vec2):
	set_camera_smoothing(smoothing)
	set_camera_dead_zone(zone)
	set_camera_target(get_actor("cook"))

func follow_other():
	set_camera_target(get_actor("cook_2"))

func unfollow():
	clear_camera_target()

func glide(kind: int):
	set_camera_position(vec2(150, 100))
	if kind == 0:
		move_camera_to(vec2(250, 200), 1.0)
	if kind == 1:
		move_camera_to(vec2(250, 200), 1.0, Easing.EASE_IN)
	if kind == 2:
		move_camera_to(vec2(250, 200), 1.0, Easing.EASE_OUT)
	if kind == 3:
		move_camera_to(vec2(250, 200), 1.0, Easing.EASE_IN_OUT)
	if kind == 4:
		move_camera_to(vec2(250, 200), 1.0, Easing.LINEAR)
	print("glided")
	print(get_camera_position())

func scale(kind: int):
	set_camera_position(vec2(200, 150))
	set_camera_zoom(1.0)
	if kind == 0:
		zoom_camera_to(3.0, 1.0)
	if kind == 1:
		zoom_camera_to(3.0, 1.0, Easing.EASE_IN)
	if kind == 2:
		zoom_camera_to(3.0, 1.0, Easing.EASE_OUT)
	if kind == 3:
		zoom_camera_to(3.0, 1.0, Easing.EASE_IN_OUT)
	print("scaled")
	print(get_camera_zoom())

func move(to: vec2, seconds: float):
	move_camera_to(to, seconds)
	print("moved")

func zoom(to: float, seconds: float):
	zoom_camera_to(to, seconds)
	print("zoomed")

func both():
	set_camera_position(vec2(150, 100))
	spawn zoom_camera_to(2.0, 1.0, Easing.EASE_OUT)
	move_camera_to(vec2(250, 200), 1.0, Easing.EASE_IN_OUT)
	print("both")

func place(at: vec2):
	set_camera_position(at)

func set_zoom(to: float):
	set_camera_zoom(to)

func settings():
	set_camera_smoothing(3.0)
	set_camera_dead_zone(vec2(5, 6))

func camera_report():
	print(get_camera_smoothing())
	print(get_camera_dead_zone())

func bad_move():
	move_camera_to(vec2(250, 200), -1.0)

func bad_zoom():
	zoom_camera_to(-2.0, 1.0)

func long_zoom():
	zoom_camera_to(2.0, 4000.0)

func bad_smoothing():
	set_camera_smoothing(-1.0)

func bad_dead_zone():
	set_camera_dead_zone(vec2(-1, 0))

func far(to: vec2):
	set_camera_position(vec2(150, 100))
	move_camera_to(to, 1.0, Easing.LINEAR)
	print("far")
)";

void checkNear(Vec2 actual, Vec2 expected, double tolerance = 1e-3)
{
    CHECK_NEAR(actual.x, expected.x, tolerance);
    CHECK_NEAR(actual.y, expected.y, tolerance);
}

script::Value vec2Arg(Vec2 v) { return script::Value::fromVec2(static_cast<double>(v.x), static_cast<double>(v.y)); }

script::CoroutineHandle startCamera(Game& g, std::string_view function, std::vector<script::Value> arguments = {})
{
    auto started = g.runtime->start(function, std::move(arguments));
    if (!started) std::fprintf(stderr, "%s\n", started.error().message.c_str());
    REQUIRE(started.has_value());
    return *started;
}

// Runs a function to its end (or first wait) without advancing time.
void callCamera(Game& g, std::string_view function, std::vector<script::Value> arguments = {})
{
    (void)startCamera(g, function, std::move(arguments));
    g.frames(1, 0.0);
}

const AdventureContext::CameraDirection& direction(Game& g) { return g.runtime->context().cameraDirection(); }

} // namespace

SCHUIMM_TEST(CameraDirection_FollowingUsesSmoothingAndAScreenSpaceDeadZone)
{
    Camera2D camera({200, 100});
    Game g(cameraScript, &camera);
    g.enter("Rooms/Kitchen.room.json");
    (void)g.joined();
    room::ActorInstance* cook = g.runtime->activeRoom()->actor("cook");
    REQUIRE(cook != nullptr);
    CHECK_EQ(direction(g).smoothing, 4.0f); // The default.
    const auto follow = [&](double smoothing, Vec2 zone) {
        callCamera(g, "follow", {script::Value::fromFloat(smoothing), vec2Arg(zone)});
        CHECK(camera.position() == cook->position()); // Centred at once (within the bounds here).
    };
    const auto at = [&](Vec2 position) { REQUIRE(cook->setPosition(position).has_value()); };
    const auto fraction = [](double smoothing, double dt) { return -std::expm1(-smoothing * dt); };

    // Immediate.
    follow(0.0, {0, 0});
    at({200, 150});
    g.frames(1, 0.1);
    CHECK(camera.position() == (Vec2{200, 150}));
    // Smooth, with different factors.
    for (const double smoothing : {4.0, 8.0}) {
        follow(smoothing, {0, 0});
        at({250, 150});
        g.frames(1, 0.1);
        const double first = 200.0 + 50.0 * fraction(smoothing, 0.1);
        CHECK_NEAR(camera.position().x, first, 1e-3);
        g.frames(1, 0.1);
        CHECK_NEAR(camera.position().x, first + (250.0 - first) * fraction(smoothing, 0.1), 1e-3);
        at({200, 150});
        follow(smoothing, {0, 0});
    }
    // A horizontal dead zone only: within it the camera stays; on its edge too; beyond it, the
    // camera brings the actor to the edge. The vertical axis follows exactly.
    at({250, 150});
    follow(0.0, {20, 0});
    at({265, 180});
    g.frames(1, 0.1);
    CHECK(camera.position() == (Vec2{250, 180}));
    at({270, 180});
    g.frames(1, 0.1);
    CHECK(camera.position() == (Vec2{250, 180}));
    at({280, 180});
    g.frames(1, 0.1);
    CHECK(camera.position() == (Vec2{260, 180}));
    // A vertical one only.
    follow(0.0, {0, 20});
    at({270, 195});
    g.frames(1, 0.1);
    CHECK(camera.position() == (Vec2{270, 180}));
    at({270, 210});
    g.frames(1, 0.1);
    CHECK(camera.position() == (Vec2{270, 190}));
    // Smoothing and a dead zone: the camera eases towards the edge, not the actor.
    follow(4.0, {20, 0});
    at({200, 190});
    g.frames(1, 0.1);
    CHECK_NEAR(camera.position().x, 270.0 - 50.0 * fraction(4.0, 0.1), 1e-3);
    // The dead zone keeps its size on the screen: half as much of the room at zoom 2, twice as
    // much at zoom 0.5.
    at({200, 150});
    follow(0.0, {20, 20});
    camera.setZoom(2.0f);
    at({215, 150});
    g.frames(1, 0.1);
    CHECK(camera.position() == (Vec2{205, 150}));
    camera.setZoom(0.5f); // The view is as wide as the room: x stays at its centre.
    at({205, 185});
    g.frames(1, 0.1);
    CHECK(camera.position() == (Vec2{200, 150}));
    at({205, 200});
    g.frames(1, 0.1);
    CHECK(camera.position() == (Vec2{200, 160}));
    camera.setZoom(1.0f); // The next update follows with a dead zone of 20 room pixels again.
    // Changing the settings while following keeps the target and the position.
    callCamera(g, "settings");
    CHECK(camera.position() == (Vec2{200, 180}));
    CHECK_EQ(direction(g).smoothing, 3.0f);
    CHECK(direction(g).deadZone == (Vec2{5, 6}));
    CHECK(direction(g).target == cook->handle());
    // At the bounds no lag builds up: following is relative to where the camera is.
    follow(4.0, {0, 0});
    at({390, 160});
    g.frames(20, 0.1);
    CHECK_EQ(camera.position().x, 300.0f);
    at({250, 160});
    g.frames(1, 0.1);
    CHECK_NEAR(camera.position().x, 300.0 - 50.0 * fraction(4.0, 0.1), 1e-3);
    // Another target: centred at once (within the bounds). Cleared: the camera stays.
    callCamera(g, "follow_other");
    CHECK(camera.position() == (Vec2{300, 200}));
    callCamera(g, "unfollow");
    CHECK(direction(g).target.isNull());
    at({100, 100});
    g.frames(3, 0.1);
    CHECK(camera.position() == (Vec2{300, 200}));
    CHECK(g.joined().empty());
}

SCHUIMM_TEST(CameraDirection_MovementAndZoomFollowTheirEasing)
{
    Camera2D camera({200, 100});
    Game g(cameraScript, &camera);
    g.enter("Rooms/Kitchen.room.json");
    (void)g.joined();
    const auto curve = [](int kind, double t) {
        switch (kind) {
        case 1: return t * t;
        case 2: return 1.0 - (1.0 - t) * (1.0 - t);
        case 3: return t < 0.5 ? 2.0 * t * t : 1.0 - 2.0 * (1.0 - t) * (1.0 - t);
        default: return t;
        }
    };
    for (int kind = 0; kind <= 4; ++kind) {
        (void)startCamera(g, "glide", {script::Value::fromInt(kind)});
        g.frames(1, 0.25); // The movement starts from (150, 100).
        REQUIRE(direction(g).move.has_value());
        CHECK(direction(g).move->easing == (kind == 0 || kind == 4 ? Easing::Linear : static_cast<Easing>(kind)));
        for (int step = 1; step <= 3; ++step) {
            g.frames(1, 0.25);
            const double eased = curve(kind == 4 ? 0 : kind, 0.25 * step);
            checkNear(camera.position(), {static_cast<float>(150.0 + 100.0 * eased), static_cast<float>(100.0 + 100.0 * eased)});
            CHECK(g.joined().empty());
        }
        // The last step ends exactly, and the waiter goes on in the same frame.
        g.frames(1, 0.25);
        CHECK(camera.position() == (Vec2{250, 200}));
        CHECK(!direction(g).move.has_value());
        CHECK_EQ(g.joined(), std::string("glided\nvec2(250.0, 200.0)\n"));
    }
    for (int kind = 0; kind <= 3; ++kind) {
        (void)startCamera(g, "scale", {script::Value::fromInt(kind)});
        g.frames(1, 0.25);
        for (int step = 1; step <= 3; ++step) {
            g.frames(1, 0.25);
            CHECK_NEAR(camera.zoom(), 1.0 + 2.0 * curve(kind, 0.25 * step), 1e-5);
        }
        g.frames(1, 0.25);
        CHECK_EQ(camera.zoom(), 3.0f);
        CHECK_EQ(g.joined(), std::string("scaled\n3.0\n"));
    }
}

SCHUIMM_TEST(CameraDirection_OperationsEndExactlyAndKeepToTheirChannels)
{
    Camera2D camera({200, 100});
    Game g(cameraScript, &camera);
    g.enter("Rooms/Kitchen.room.json");
    (void)g.joined();
    const auto move = [&](Vec2 to, double seconds) {
        return startCamera(g, "move", {vec2Arg(to), script::Value::fromFloat(seconds)});
    };
    const auto zoom = [&](double to, double seconds) {
        return startCamera(g, "zoom", {script::Value::fromFloat(to), script::Value::fromFloat(seconds)});
    };
    // Exactly at the destination, whatever the steps: uneven ones, or one large update.
    callCamera(g, "place", {vec2Arg({150, 100})});
    (void)move({250, 200}, 1.0);
    g.frames(1, 0.0);
    g.frames(3, 0.3);
    CHECK(direction(g).move.has_value());
    g.frames(1, 0.3);
    CHECK(camera.position() == (Vec2{250, 200}));
    CHECK(camera.requestedPosition() == (Vec2{250, 200}));
    CHECK_EQ(g.joined(), std::string("moved\n"));
    (void)zoom(1.5, 1.0);
    g.frames(1, 0.0);
    g.frames(1, 5.0);
    CHECK_EQ(camera.zoom(), 1.5f);
    CHECK_EQ(g.joined(), std::string("zoomed\n"));
    // Zero duration: at once, no operation, and the caller goes on without waiting.
    (void)move({120, 80}, 0.0);
    g.frames(1, 0.0);
    CHECK(!direction(g).move.has_value());
    CHECK(camera.position() == (Vec2{120, 80}));
    (void)zoom(1.0, 0.0);
    g.frames(1, 0.0);
    CHECK_EQ(camera.zoom(), 1.0f);
    CHECK_EQ(g.joined(), std::string("moved\nzoomed\n"));
    // Concurrently: a spawned zoom and a movement, each with its easing.
    (void)startCamera(g, "both");
    g.frames(2, 0.0); // The spawned zoom starts at the next script update.
    CHECK(direction(g).move.has_value());
    CHECK(direction(g).zoom.has_value());
    g.frames(4, 0.25);
    CHECK_EQ(camera.zoom(), 2.0f);
    CHECK(camera.position() == (Vec2{250, 200}));
    CHECK_EQ(g.joined(), std::string("both\n"));
    // A replacement starts where the camera is and cancels only its own channel's operation.
    callCamera(g, "set_zoom", {script::Value::fromFloat(1.0)});
    const auto slowMove = move({150, 100}, 10.0);
    const auto first = zoom(3.0, 1.0);
    g.frames(1, 0.0);
    g.frames(1, 0.25);
    CHECK_NEAR(camera.zoom(), 1.5, 1e-6);
    const auto second = zoom(1.0, 1.0);
    g.frames(1, 0.0);
    REQUIRE(direction(g).zoom.has_value());
    CHECK_EQ(direction(g).zoom->start, camera.zoom());
    g.frames(1, 0.25); // The replaced waiter hears it at the next publish.
    CHECK(cancelled(g, first));
    CHECK(g.host.state(second) == script::CoroutineState::Waiting);
    CHECK_NEAR(camera.zoom(), 1.5 - 0.5 * 0.25, 1e-6);
    CHECK(direction(g).move.has_value()); // The movement goes on.
    CHECK(g.host.state(slowMove) == script::CoroutineState::Waiting);
    // The table (Adventure.md): what each function does to the two operations and following.
    const auto table = [&](std::string_view what, std::string_view function, std::vector<script::Value> arguments, bool moving,
                           bool zooming, bool following) {
        callCamera(g, function, std::move(arguments));
        if (direction(g).move.has_value() != moving || direction(g).zoom.has_value() != zooming ||
            !direction(g).target.isNull() != following) {
            std::fprintf(stderr, "%.*s: moving %d zooming %d following %d\n", static_cast<int>(what.size()), what.data(),
                         direction(g).move.has_value(), direction(g).zoom.has_value(), !direction(g).target.isNull());
            CHECK(false);
        }
    };
    table("set_camera_zoom", "set_zoom", {script::Value::fromFloat(1.0)}, true, false, false);
    (void)zoom(2.0, 10.0);
    g.frames(1, 0.0);
    table("settings", "settings", {}, true, true, false);
    table("clear_camera_target", "unfollow", {}, true, true, false);
    table("set_camera_target", "follow", {script::Value::fromFloat(4.0), vec2Arg({0, 0})}, false, true, true);
    table("set_camera_smoothing (following)", "settings", {}, false, true, true);
    (void)move({200, 150}, 10.0);
    g.frames(1, 0.0);
    CHECK(direction(g).move.has_value());
    CHECK(direction(g).target.isNull()); // Moving stops following.
    callCamera(g, "follow", {script::Value::fromFloat(4.0), vec2Arg({0, 0})});
    table("set_camera_position", "place", {vec2Arg({200, 150})}, false, true, false);
    table("clear_camera_target (none)", "unfollow", {}, false, true, false);
    // Rejected requests change nothing.
    const Vec2 position = camera.position();
    const float zoomBefore = camera.zoom();
    const auto zoomOperation = direction(g).zoom->token.get();
    const float smoothing = direction(g).smoothing;
    const Vec2 deadZone = direction(g).deadZone;
    for (const std::string_view function : {"bad_move", "bad_zoom", "long_zoom", "bad_smoothing", "bad_dead_zone"}) {
        callCamera(g, function);
        CHECK(!g.joined().empty()); // The script error.
        CHECK(camera.position() == position);
        CHECK_EQ(camera.zoom(), zoomBefore);
        REQUIRE(direction(g).zoom.has_value());
        CHECK(direction(g).zoom->token.get() == zoomOperation);
        CHECK(!direction(g).move.has_value());
        CHECK_EQ(direction(g).smoothing, smoothing);
        CHECK(direction(g).deadZone == deadZone);
    }
    (void)g.joined();
    // A cancelled waiter stops its operation where it is.
    callCamera(g, "set_zoom", {script::Value::fromFloat(1.0)});
    const auto waiter = move({300, 250}, 1.0);
    g.frames(1, 0.0);
    g.frames(2, 0.25);
    REQUIRE(g.host.cancel(waiter));
    CHECK(!direction(g).move.has_value());
    const Vec2 stopped = camera.position();
    g.frames(3, 0.25);
    CHECK(camera.position() == stopped);
    CHECK(!(stopped == (Vec2{300, 250})));
    // The bounds keep the camera from its destination; it ends on time, and the requested
    // position stays, so zooming in reveals it.
    (void)move({390, 290}, 0.5);
    g.frames(1, 0.0);
    g.frames(2, 0.25);
    CHECK(camera.position() == (Vec2{300, 250}));
    CHECK(camera.requestedPosition() == (Vec2{390, 290}));
    CHECK_EQ(g.joined(), std::string("moved\n"));
    callCamera(g, "set_zoom", {script::Value::fromFloat(2.0)});
    CHECK(camera.position() == (Vec2{350, 275}));
}

SCHUIMM_TEST(CameraDirection_TheRoomOwnsItsCameraSettingsAndOperations)
{
    Camera2D camera({200, 100});
    Game g(cameraScript, &camera);
    std::string kitchen(kitchenRoom);
    kitchen.replace(kitchen.find(R"("size")"), 0, R"("camera": { "position": [200, 150], "smoothing": 2, "dead_zone": [10, 5] }, )");
    g.write("Rooms/Kitchen.room.json", kitchen);
    g.build();
    g.newSession(&camera);
    g.enter("Rooms/Kitchen.room.json");
    (void)g.joined();
    callCamera(g, "camera_report");
    CHECK_EQ(g.joined(), std::string("2.0\nvec2(10.0, 5.0)\n"));
    // Changed at run time, following, moving and zooming: entering the room again (or another)
    // ends it all and starts from the authored camera again.
    callCamera(g, "settings");
    callCamera(g, "follow", {script::Value::fromFloat(6.0), vec2Arg({1, 1})});
    const auto zooming = startCamera(g, "zoom", {script::Value::fromFloat(2.0), script::Value::fromFloat(5.0)});
    g.frames(1, 0.0);
    const auto moving = startCamera(g, "move", {vec2Arg({250, 200}), script::Value::fromFloat(5.0)});
    g.frames(2, 0.1);
    REQUIRE(direction(g).zoom.has_value());
    REQUIRE(direction(g).move.has_value());
    g.enter("Rooms/Kitchen.room.json");
    CHECK(cancelled(g, zooming));
    CHECK(cancelled(g, moving));
    CHECK(!direction(g).zoom.has_value());
    CHECK(!direction(g).move.has_value());
    CHECK(direction(g).target.isNull());
    CHECK_EQ(direction(g).smoothing, 2.0f);
    CHECK(direction(g).deadZone == (Vec2{10, 5}));
    CHECK(camera.position() == (Vec2{200, 150}));
    CHECK_EQ(camera.zoom(), 1.0f);
    g.frames(3, 0.1);
    CHECK(camera.position() == (Vec2{200, 150}));
    (void)g.joined();
    // Invalid settings are resource errors.
    for (const std::string_view authored : {R"("camera": { "smoothing": -1 }, )", R"("camera": { "dead_zone": [-1, 0] }, )",
                                            R"("camera": { "smoothing": "fast" }, )", R"("camera": { "dead_zone": [1] }, )"}) {
        std::string bad(kitchenRoom);
        bad.replace(bad.find(R"("size")"), 0, authored);
        g.write("Rooms/Kitchen.room.json", bad);
        auto built = compileGame(*g.locator, asset("Game.game.json"));
        CHECK(!built || !(*built)->result.success);
    }
}

SCHUIMM_TEST(CameraDirection_APausedRoomFreezesTheCamera)
{
    Camera2D camera({200, 100});
    Game g;
    addPauseGame(g, {}, cameraScript, {}, nullptr, &camera);
    (void)g.joined();
    room::ActorInstance* cook = g.runtime->activeRoom()->actor("cook");
    REQUIRE(cook != nullptr);
    callCamera(g, "place", {vec2Arg({150, 100})});
    (void)startCamera(g, "move", {vec2Arg({250, 200}), script::Value::fromFloat(1.0)});
    (void)startCamera(g, "zoom", {script::Value::fromFloat(2.0), script::Value::fromFloat(1.0)});
    g.frames(1, 0.0);
    g.frames(2, 0.25);
    const Vec2 position = camera.position();
    const float zoom = camera.zoom();
    setPaused(g, true);
    g.frames(4, 0.25);
    CHECK(camera.position() == position);
    CHECK_EQ(camera.zoom(), zoom);
    CHECK_EQ(direction(g).move->elapsed, 0.5);
    CHECK_EQ(direction(g).zoom->elapsed, 0.5);
    // Resumed: no time built up while paused.
    setPaused(g, false);
    g.frames(1, 0.25);
    CHECK_EQ(direction(g).move->elapsed, 0.75);
    g.frames(1, 0.25);
    CHECK(camera.position() == (Vec2{250, 200}));
    CHECK_EQ(camera.zoom(), 2.0f);
    CHECK_EQ(g.joined(), std::string("moved\nzoomed\n"));
    // Following freezes too; the immediate setters (and zero durations) work while paused.
    callCamera(g, "follow", {script::Value::fromFloat(0.0), vec2Arg({0, 0})});
    setPaused(g, true);
    REQUIRE(cook->setPosition({150, 150}).has_value());
    g.frames(2, 0.1);
    CHECK(camera.position() == (Vec2{100, 100}));
    startUnpauseable(g, "unfollow");
    g.frames(1, 0.0);
    CHECK(direction(g).target.isNull());
    REQUIRE(g.host.start(g.runtime->globals(), "move", {vec2Arg({180, 120}), script::Value::fromFloat(0.0)},
                         g.runtime->sessionOwner(), script::Suspension::Allowed, {}, script::pauseKeyGlobalUnpauseable)
                .has_value());
    g.frames(1, 0.0);
    CHECK(camera.position() == (Vec2{180, 120}));
    CHECK_EQ(g.joined(), std::string("moved\n"));
    // An operation started while paused waits for the resume; cancelling it while paused stops it.
    auto waiting = g.host.start(g.runtime->globals(), "zoom", {script::Value::fromFloat(1.0), script::Value::fromFloat(1.0)},
                                g.runtime->sessionOwner(), script::Suspension::Allowed, {}, script::pauseKeyGlobalUnpauseable);
    REQUIRE(waiting.has_value());
    g.frames(3, 0.25);
    REQUIRE(direction(g).zoom.has_value());
    CHECK_EQ(direction(g).zoom->elapsed, 0.0);
    REQUIRE(g.host.cancel(*waiting));
    CHECK(!direction(g).zoom.has_value());
    CHECK_EQ(camera.zoom(), 2.0f);
    setPaused(g, false);
}

SCHUIMM_TEST(CameraDirection_AnUnpauseableRoomKeepsItsCameraGoing)
{
    Camera2D camera({200, 100});
    Game g;
    addPauseGame(g, {}, cameraScript, {}, nullptr, &camera);
    std::string hall = R"({ "version": 1, "id": "hall", "size": { "width": 400, "height": 300 }, "pauseable": false,
  "script": "Rooms/Hall.sch",
  "navigation": { "walkable_areas": [ { "id": "floor", "points": [[0, 0], [400, 0], [400, 300], [0, 300]] } ] },
  "objects": [ { "id": "clock", "position": [10, 10], "pauseable": false, "interaction": {"offset": [0, 20]} }, { "id": "vase", "position": [20, 20] },
               { "id": "bell", "position": [30, 30], "pauseable": true } ],
  "actors": [ { "id": "cook", "actor": "Actors/Cook.actor.json", "position": [100, 100] } ] })";
    g.write("Rooms/Hall.room.json", hall);
    g.newSession(&camera);
    g.enter("Rooms/Hall.room.json");
    (void)g.joined();
    REQUIRE(g.host.start(g.runtime->globals(), "zoom", {script::Value::fromFloat(2.0), script::Value::fromFloat(1.0)},
                         g.runtime->sessionOwner(), script::Suspension::Allowed, {}, script::pauseKeyGlobalUnpauseable)
                .has_value());
    g.frames(1, 0.0);
    setPaused(g, true);
    g.frames(4, 0.25);
    CHECK_EQ(camera.zoom(), 2.0f);
    CHECK_EQ(g.joined(), std::string("zoomed\n"));
    setPaused(g, false);
}

namespace {

// As GameSession::restoreSnapshot: the running game validates, then a new one (with `camera`)
// applies the snapshot.
Status restoreInto(Game& g, const SessionSnapshot& snapshot, Camera2D* camera)
{
    if (auto status = g.runtime->validateSnapshot(snapshot); !status) return status;
    g.host.stopAll();
    g.newSession(camera);
    return g.runtime->applySnapshot(snapshot);
}

// What a rejected restore must leave as it was.
std::string cameraState(Game& g, const Camera2D* camera)
{
    const AdventureContext::CameraDirection& d = direction(g);
    room::ActorInstance* cook = g.runtime->activeRoom()->actor("cook");
    REQUIRE(cook != nullptr);
    std::string text = concat("cook ", cook->position().x, ",", cook->position().y, " target ", d.target.isNull() ? 0 : 1,
                              " move ", d.move ? 1 : 0, " zoom ", d.zoom ? 1 : 0, " smoothing ", d.smoothing);
    if (camera != nullptr) {
        text += concat(" camera ", camera->position().x, ",", camera->position().y, " requested ", camera->requestedPosition().x, ",",
                       camera->requestedPosition().y, " zoom ", camera->zoom());
    }
    return text;
}

void expectRefused(Game& g, const Camera2D* camera, const SessionSnapshot& snapshot, std::string_view what, std::string_view reason)
{
    const std::string before = cameraState(g, camera);
    const Status status = g.runtime->validateSnapshot(snapshot);
    if (status) std::fprintf(stderr, "%.*s: not rejected\n", static_cast<int>(what.size()), what.data());
    CHECK(!status.has_value());
    if (!status && !status.error().message.contains(reason)) {
        std::fprintf(stderr, "%.*s: rejected for another reason: %s\n", static_cast<int>(what.size()), what.data(),
                     status.error().message.c_str());
        CHECK(false);
    }
    CHECK_EQ(cameraState(g, camera), before);
}

} // namespace

// A snapshot's camera matches the session's: with a camera both have one, a camera-less session
// (headless hosts may have none) restores only camera-less snapshots without camera work.
SCHUIMM_TEST(CameraDirection_SnapshotsMatchTheSessionsCamera)
{
    Camera2D camera({200, 100});
    Game g;
    addPauseGame(g, {}, cameraScript, {}, nullptr, &camera);
    (void)g.joined();
    callCamera(g, "place", {vec2Arg({150, 100})});
    callCamera(g, "set_zoom", {script::Value::fromFloat(1.5)});
    auto withCamera = g.runtime->captureSnapshot();
    REQUIRE(withCamera.has_value());
    REQUIRE(withCamera->world.camera.has_value());
    // A camera session restores into a camera session.
    camera.setZoom(1.0f);
    camera.setPosition({0, 0});
    REQUIRE(restoreInto(g, *withCamera, &camera).has_value());
    CHECK_EQ(camera.zoom(), 1.5f);
    CHECK(camera.requestedPosition() == (Vec2{150, 100}));

    // The same game without a camera.
    g.host.stopAll();
    g.newSession(nullptr);
    g.enter("Rooms/Hall.room.json");
    g.frames(1, 0.0);
    (void)g.joined();
    auto withoutCamera = g.runtime->captureSnapshot();
    if (!withoutCamera) std::fprintf(stderr, "%s\n", withoutCamera.error().message.c_str());
    REQUIRE(withoutCamera.has_value());
    CHECK(!withoutCamera->world.camera.has_value());
    expectRefused(g, nullptr, *withCamera, "camera into a camera-less session", "this session has no camera");
    SessionSnapshot target = *withoutCamera;
    target.world.cameraTarget = SnapshotReference::live(script::snapshot::Domain::Actor, 0);
    expectRefused(g, nullptr, target, "target without a camera", "camera target without a camera");
    SessionSnapshot moving = *withoutCamera;
    moving.world.cameraDirection.move = CameraMoveRecord{{0, 0}, {10, 10}, 1.0, 0.5, 0, SnapshotReference::null(script::snapshot::Domain::Token)};
    expectRefused(g, nullptr, moving, "movement without a camera", "camera movement: without a camera");
    SessionSnapshot zooming = *withoutCamera;
    zooming.world.cameraDirection.zoom = CameraZoomRecord{1.0f, 2.0f, 1.0, 0.5, 0, SnapshotReference::null(script::snapshot::Domain::Token)};
    expectRefused(g, nullptr, zooming, "zoom without a camera", "camera zoom: without a camera");
    // A camera-less snapshot restores into a camera-less session, and the game goes on.
    REQUIRE(restoreInto(g, *withoutCamera, nullptr).has_value());
    room::ActorInstance* cook = g.runtime->activeRoom()->actor("cook");
    REQUIRE(cook != nullptr);
    CHECK(cook->position() == (Vec2{100, 100}));
    callCamera(g, "unfollow");

    // Back to a session with a camera: a camera-less snapshot is refused.
    g.host.stopAll();
    g.newSession(&camera);
    g.enter("Rooms/Hall.room.json");
    (void)g.joined();
    expectRefused(g, &camera, *withoutCamera, "camera-less into a camera session", "the snapshot has no camera");
}

// In a large room a camera that is off by less than a pixel is refused (the tolerance scales with
// float precision, not with the room).
SCHUIMM_TEST(CameraDirection_SnapshotsOfALargeRoomKeepTheCameraExact)
{
    Camera2D camera({200, 100});
    Game g;
    addPauseGame(g, {}, cameraScript, {}, nullptr, &camera);
    g.write("Rooms/Hall.room.json", R"({ "version": 1, "id": "hall", "size": { "width": 60000, "height": 40000 },
  "script": "Rooms/Hall.sch",
  "navigation": { "walkable_areas": [ { "id": "floor", "points": [[0, 0], [60000, 0], [60000, 40000], [0, 40000]] } ] },
  "objects": [ { "id": "clock", "position": [10, 10], "pauseable": false, "interaction": {"offset": [0, 20]} }, { "id": "vase", "position": [20, 20] },
               { "id": "bell", "position": [30, 30], "pauseable": true } ],
  "actors": [ { "id": "cook", "actor": "Actors/Cook.actor.json", "position": [100, 100] } ] })");
    g.host.stopAll();
    g.newSession(&camera);
    g.enter("Rooms/Hall.room.json");
    (void)g.joined();
    callCamera(g, "place", {vec2Arg({45678.9f, 32109.8f})});
    (void)startCamera(g, "move", {vec2Arg({51234.5f, 30000.25f}), script::Value::fromFloat(2.0)});
    g.frames(1, 0.0);
    g.frames(3, 0.3);
    auto snapshot = g.runtime->captureSnapshot();
    REQUIRE(snapshot.has_value());
    REQUIRE(snapshot->world.camera.has_value());
    REQUIRE(snapshot->world.cameraDirection.move.has_value());
    REQUIRE(g.runtime->validateSnapshot(*snapshot).has_value());
    // The earlier relative tolerance (1e-3) took some 50 pixels here.
    SessionSnapshot effective = *snapshot;
    effective.world.camera->position.x += 0.5f;
    expectRefused(g, &camera, effective, "effective", "requested position puts");
    SessionSnapshot requested = *snapshot;
    requested.world.camera->requested.y -= 0.5f;
    requested.world.camera->position.y -= 0.5f;
    expectRefused(g, &camera, requested, "requested", "movement puts");
    g.frames(4, 0.3);
    CHECK(camera.position() == (Vec2{51234.5f, 30000.25f}));
}

namespace {

// The camera's effective position for this requested position and zoom (its room's bounds).
Vec2 boundedPosition(const Camera2D& live, Vec2 requested, float zoom)
{
    Camera2D camera = live;
    camera.restore(requested, zoom);
    return camera.position();
}

// `value` moved by `steps` floats.
float floatSteps(float value, int steps)
{
    for (int i = 0; i < steps; ++i) value = std::nextafter(value, std::numeric_limits<float>::infinity());
    return value;
}

// A requested position with its matching effective position: only the movement can object.
SessionSnapshot withRequested(const SessionSnapshot& snapshot, const Camera2D& live, Vec2 requested)
{
    SessionSnapshot copy = snapshot;
    copy.world.camera->requested = requested;
    copy.world.camera->position = boundedPosition(live, requested, copy.world.camera->zoom);
    return copy;
}

std::string cameraFrame(Game& g, const Camera2D& camera)
{
    return concat(camera.requestedPosition().x, ",", camera.requestedPosition().y, " ", camera.position().x, ",", camera.position().y,
                  " ", g.joined());
}

} // namespace

// The movement's tolerance is per axis and as small as the interpolation's actual error: a huge
// destination on one axis (allowed: the requested position may lie beyond the bounds) does not
// loosen the other, and movements between huge coordinates of opposite signs, where the
// interpolation cancels, are still checked to a fraction of a pixel.
SCHUIMM_TEST(CameraDirection_SnapshotsCheckEachAxisOfAMovement)
{
    Camera2D camera({200, 100});
    Game g;
    addPauseGame(g, {}, cameraScript, {}, nullptr, &camera);
    (void)g.joined();
    const std::vector<Vec2> destinations = {{1e9f, 100}, {150, 1e9f}, {-1e9f, 100}, {150, -1e9f}, {1e9f, -1e9f}, {250, 200}};
    for (const Vec2 destination : destinations) {
        (void)startCamera(g, "far", {vec2Arg(destination)});
        g.frames(1, 0.0);
        g.frames(5, 0.1);
        REQUIRE(direction(g).move.has_value());
        auto snapshot = g.runtime->captureSnapshot();
        REQUIRE(snapshot.has_value());
        const Status valid = g.runtime->validateSnapshot(*snapshot);
        if (!valid) std::fprintf(stderr, "%g,%g: %s\n", static_cast<double>(destination.x), static_cast<double>(destination.y), valid.error().message.c_str());
        REQUIRE(valid.has_value());
        const Vec2 requested = snapshot->world.camera->requested;
        // An ordinary axis (start and destination near the room) is held to a fraction of a
        // pixel; a huge one to the float steps its values have.
        const auto ordinary = [](float start, float end) { return std::fabs(start) < 1e4f && std::fabs(end) < 1e4f; };
        const bool xOrdinary = ordinary(150.0f, destination.x);
        const bool yOrdinary = ordinary(100.0f, destination.y);
        for (const float off : {100.0f, 1.0f, 0.01f}) {
            if (xOrdinary) expectRefused(g, &camera, withRequested(*snapshot, camera, {requested.x + off, requested.y}), "x", "movement puts");
            if (yOrdinary) expectRefused(g, &camera, withRequested(*snapshot, camera, {requested.x, requested.y + off}), "y", "movement puts");
        }
        if (!xOrdinary) expectRefused(g, &camera, withRequested(*snapshot, camera, {floatSteps(requested.x, 3), requested.y}), "huge x", "movement puts");
        if (!yOrdinary) expectRefused(g, &camera, withRequested(*snapshot, camera, {requested.x, floatSteps(requested.y, 3)}), "huge y", "movement puts");
        // Uninterrupted, then restored from the snapshot: the same frames.
        std::vector<std::string> straight;
        for (int i = 0; i < 6; ++i) {
            g.frames(1, 0.1);
            straight.push_back(cameraFrame(g, camera));
        }
        CHECK(straight.back().contains("far"));
        REQUIRE(restoreInto(g, *snapshot, &camera).has_value());
        CHECK(camera.requestedPosition() == requested);
        for (int i = 0; i < 6; ++i) {
            g.frames(1, 0.1);
            CHECK_EQ(cameraFrame(g, camera), straight[static_cast<std::size_t>(i)]);
        }
        CHECK(camera.requestedPosition() == destination);
    }

    // Between huge coordinates of opposite signs (made up: a movement starts where the camera is,
    // inside the room): half way the values cancel to about 0, still checked to 1e-3 pixels.
    (void)startCamera(g, "far", {vec2Arg({250, 200})});
    g.frames(1, 0.0);
    g.frames(5, 0.1);
    auto snapshot = g.runtime->captureSnapshot();
    REQUIRE(snapshot.has_value());
    REQUIRE(snapshot->world.cameraDirection.move.has_value());
    CameraMoveRecord& move = *snapshot->world.cameraDirection.move;
    move.start = {-1e9f, -1e9f};
    move.destination = {1e9f, 1e9f};
    const Vec2 middle = cameraPositionAt(move.start, move.destination, move.elapsed, move.duration, static_cast<Easing>(move.easing));
    CHECK(std::fabs(middle.x) < 1000.0f);
    const SessionSnapshot crossing = withRequested(*snapshot, camera, middle);
    REQUIRE(g.runtime->validateSnapshot(crossing).has_value());
    for (const float off : {1.0f, 0.001f}) {
        expectRefused(g, &camera, withRequested(crossing, camera, {middle.x + off, middle.y}), "crossing x", "movement puts");
        expectRefused(g, &camera, withRequested(crossing, camera, {middle.x, middle.y - off}), "crossing y", "movement puts");
    }
    REQUIRE(restoreInto(g, crossing, &camera).has_value());
    g.frames(6, 0.1);
    CHECK(camera.requestedPosition() == (Vec2{1e9f, 1e9f}));
    CHECK(camera.position() == (Vec2{300, 250}));
    CHECK(g.joined().contains("far\n"));
}

// set_camera_zoom and zoom_camera_to take the same zooms: finite, positive and at most 1e30,
// clamped to the camera's limits before they become floats (so no tiny zoom underflows to 0).
// A refused request changes nothing, not even an operation it would have replaced.
SCHUIMM_TEST(CameraDirection_BothZoomFunctionsTakeTheSameZooms)
{
    Camera2D camera({200, 100});
    Game g;
    addPauseGame(g, {}, cameraScript, {}, nullptr, &camera);
    (void)g.joined();
    const float least = camera.minZoom();
    const float most = camera.maxZoom();
    constexpr double inf = std::numeric_limits<double>::infinity();
    struct Case {
        double value;
        std::optional<float> zoom; // Empty: refused.
    };
    const std::vector<Case> cases = {{2.0, 2.0f},
                                     {0.75, 0.75f},
                                     {0.01, least},
                                     {100.0, most},
                                     {1e20, most},
                                     {1e-100, least},
                                     {std::numeric_limits<double>::denorm_min(), least},
                                     {0.0, std::nullopt},
                                     {-0.0, std::nullopt},
                                     {-1.0, std::nullopt},
                                     {std::numeric_limits<double>::quiet_NaN(), std::nullopt},
                                     {inf, std::nullopt},
                                     {-inf, std::nullopt},
                                     {1e31, std::nullopt}};
    const auto attempt = [&](std::string_view function, double value, bool timed) {
        callCamera(g, "set_zoom", {script::Value::fromFloat(1.0)});
        (void)g.joined();
        std::vector<script::Value> arguments = {script::Value::fromFloat(value)};
        if (timed) arguments.push_back(script::Value::fromFloat(0.0));
        callCamera(g, function, std::move(arguments));
        const std::string text = g.joined();
        return std::pair{text.contains("the zoom must be a positive number"), camera.zoom()};
    };
    for (const Case& c : cases) {
        const auto [setRefused, setZoom] = attempt("set_zoom", c.value, false);
        const auto [toRefused, toZoom] = attempt("zoom", c.value, true);
        if (setRefused != toRefused || setZoom != toZoom) {
            std::fprintf(stderr, "zoom %g: set_camera_zoom %d %g, zoom_camera_to %d %g\n", c.value, setRefused ? 1 : 0,
                         static_cast<double>(setZoom), toRefused ? 1 : 0, static_cast<double>(toZoom));
        }
        CHECK_EQ(setRefused, !c.zoom.has_value());
        CHECK_EQ(toRefused, !c.zoom.has_value());
        CHECK_EQ(setZoom, c.zoom.value_or(1.0f));
        CHECK_EQ(toZoom, c.zoom.value_or(1.0f));
    }
    // Timed: towards the clamped destination.
    for (const auto& [value, destination] : {std::pair{100.0, most}, std::pair{1e-100, least}}) {
        callCamera(g, "set_zoom", {script::Value::fromFloat(1.0)});
        (void)startCamera(g, "zoom", {script::Value::fromFloat(value), script::Value::fromFloat(1.0)});
        g.frames(1, 0.0);
        REQUIRE(direction(g).zoom.has_value());
        CHECK_EQ(direction(g).zoom->destination, destination);
        g.frames(1, 0.5);
        CHECK_EQ(camera.zoom(), cameraZoomAt(1.0f, destination, 0.5, 1.0, Easing::Linear));
        CHECK_NEAR(camera.zoom(), (1.0f + destination) / 2.0f, 1e-5);
        g.frames(1, 0.5);
        CHECK_EQ(camera.zoom(), destination);
        CHECK(!direction(g).zoom.has_value());
        CHECK_EQ(g.joined(), std::string("zoomed\n"));
    }
    // Refused while a zoom runs: the operation, its waiter and the camera stay as they were.
    callCamera(g, "set_zoom", {script::Value::fromFloat(1.0)});
    (void)startCamera(g, "zoom", {script::Value::fromFloat(2.0), script::Value::fromFloat(1.0)});
    g.frames(1, 0.0);
    g.frames(1, 0.25);
    REQUIRE(direction(g).zoom.has_value());
    const float during = camera.zoom();
    for (const double bad : {0.0, -1.0, std::numeric_limits<double>::quiet_NaN(), inf, 1e31}) {
        callCamera(g, "set_zoom", {script::Value::fromFloat(bad)});
        callCamera(g, "zoom", {script::Value::fromFloat(bad), script::Value::fromFloat(0.0)});
        callCamera(g, "zoom", {script::Value::fromFloat(bad), script::Value::fromFloat(1.0)});
        REQUIRE(direction(g).zoom.has_value());
        CHECK_EQ(direction(g).zoom->elapsed, 0.25);
        CHECK_EQ(direction(g).zoom->destination, 2.0f);
        CHECK_EQ(camera.zoom(), during);
    }
    const std::string refused = g.joined();
    CHECK(refused.contains("the zoom must be a positive number"));
    CHECK(!refused.contains("zoomed"));
    g.frames(3, 0.25);
    CHECK_EQ(camera.zoom(), 2.0f);
    CHECK_EQ(g.joined(), std::string("zoomed\n"));
}

// Milestone 4.10 Part II: a rigged actor measures as all its drawn node sprites in rig space
// (mirrored as shown, not scaled); its channels play keyframe clips through the same natives.
// Facing west mirrors it because base's idle is mirrored there; the wave overlay's own mapping
// plays no part in that.
SCHUIMM_TEST(Runtime_RiggedActorsMeasureEveryDrawnNode)
{
    Game g(R"(
func measure():
	var puppet = get_actor("cook")
	print(get_size(puppet))
	print(get_hotspot(puppet))
	print(get_width(puppet))
	print(get_animation(puppet))
	play_animation(puppet, "wave", "gesture")
	print(get_animation(puppet, "gesture"))
	print(get_size(puppet))
	set_direction(puppet, Direction.WEST)
	print(get_hotspot(puppet))
)");
    g.write("Art/puppet.rig.json", R"({ "version": 1, "nodes": [
  { "name": "body", "sprite": { "image": "Art/sheet.png", "source": [0, 0, 10, 20], "pivot": [5, 20] } },
  { "name": "arm", "parent": "body", "position": [8, -15], "sprite": { "image": "Art/sheet.png", "source": [10, 0, 4, 10], "pivot": [2, 0] } } ] })");
    g.write("Art/stand.clip.json", R"({ "version": 1, "fps": 10, "length": 10, "loop": true, "tracks": [
  { "node": "body", "property": "position", "keyframes": [ { "frame": 0, "value": [0, 0] } ] } ] })");
    // The arm raised straight up: it reaches 10 pixels above its shoulder.
    g.write("Art/wave.clip.json", R"({ "version": 1, "fps": 10, "length": 10, "loop": false, "tracks": [
  { "node": "arm", "property": "rotation", "keyframes": [ { "frame": 0, "value": 180 } ] } ] })");
    g.write("Actors/Cook.actor.json", R"({ "version": 1, "id": "cook", "script": "Actors/Cook.sch", "rig": "Art/puppet.rig.json",
  "channels": ["gesture"],
  "animations": { "idle": { "south": { "clip": "Art/stand.clip.json" }, "west": { "clip": "Art/stand.clip.json", "flip_x": true },
                            "fallback": "south" },
                  "walk": { "any": { "clip": "Art/stand.clip.json" } },
                  "wave": { "any": { "clip": "Art/wave.clip.json" } } },
  "default_animation": "idle", "default_facing": "south", "perspective_scale": false,
  "movement": { "speed": 100, "walk_animation": "walk", "idle_animation": "idle", "perspective_speed": false } })");
    g.newSession();
    g.enter("Rooms/Kitchen.room.json");
    REQUIRE(g.runtime->start("measure").has_value());
    g.frames(1, 0.0);
    CHECK(g.errors.empty());
    CHECK_EQ(g.joined(), std::string("vec2(15.0, 20.0)\nvec2(5.0, 20.0)\n15\nidle\nwave\nvec2(15.0, 25.0)\n"
                                     "vec2(10.0, 25.0)\n"));
}

// --- Animation events (Milestone 4.10 Part III) ---

namespace {

// The kitchen with a "wave" clip (12 frames at 60 FPS, 0.2 s) marked at its start, middle and end,
// played by the cook and by the mug (now animated), whose scripts handle some of its events.
struct EventKitchen : Game {
    explicit EventKitchen(std::string_view cookHandlers, std::string_view mugHandlers = {}, std::string_view extra = {})
        : Game(extra)
    {
        write("Art/cook.anim.json", R"({ "version": 1, "clips": {
  "idle": { "fps": 60, "loop": true, "frames": [ { "image": "Art/sheet.png", "source": [0, 0, 16, 32], "pivot": [8, 32], "hold": 30 } ] },
  "walk": { "fps": 60, "loop": true, "events": [ { "frame": 0, "event": "footstep" }, { "frame": 3, "event": "footstep" } ],
            "frames": [ { "image": "Art/sheet.png", "source": [16, 0, 16, 32], "pivot": [8, 32], "hold": 6 } ] },
  "wave": { "fps": 60, "loop": false, "events": [ { "frame": 12, "event": "wave_end" }, { "frame": 0, "event": "wave_start" },
                                                    { "frame": 6, "event": "wave_peak" } ],
            "frames": [ { "image": "Art/sheet.png", "source": [32, 0, 16, 32], "pivot": [8, 32], "hold": 12 } ] }
} })");
        std::string actor(cookActor);
        actor.replace(actor.find(R"("walk": { "any")"), 15, R"("wave": { "any": { "resource": "main", "clip": "wave" } }, "walk": { "any")");
        write("Actors/Cook.actor.json", actor);
        write("Actors/Cook.sch", concat(cookScript, cookHandlers));
        std::string room(kitchenRoom);
        room.replace(room.find(R"({ "id": "mug", "position": [50, 50] })"), 37,
                     R"({ "id": "mug", "position": [50, 50], "animation_resources": { "main": "Art/cook.anim.json" },
                          "animations": { "idle": { "resource": "main", "clip": "idle" }, "wave": { "resource": "main", "clip": "wave" } },
                          "default_animation": "idle" })");
        write("Rooms/Kitchen.room.json", room);
        std::string kitchen(kitchenScript);
        kitchen.replace(kitchen.find("object mug:\n"), 12, concat("object mug:\n", mugHandlers));
        write("Rooms/Kitchen.sch", kitchen);
        build();
        newSession();
        enter("Rooms/Kitchen.room.json");
        frames(1, 0.0);
        (void)joined();
    }
};

} // namespace

SCHUIMM_TEST(Runtime_AnimationEventsRunTheirHandlersOnceInOrder)
{
    EventKitchen g(R"(
	func wave_start():
		print("cook wave_start")

	func wave_peak():
		print("cook wave_peak")

	func wave_end():
		print("cook wave_end")
)",
                   R"(	func wave_start():
		print("mug wave_start")

	func wave_end():
		print("mug wave_end")

)",
                   R"(
func wave_both():
	var waving: operation = play_animation(get_actor("cook"), "wave")
	play_animation(get_object("mug"), "wave")
	wait(waving)
	print("waited")
)");
    auto& runtime = *g.runtime;
    REQUIRE(runtime.start("wave_both").has_value());
    g.frames(1, 0.0); // The script starts the waves: nothing has played yet.
    CHECK_EQ(g.joined(), std::string(""));
    g.frames(1, 0.1); // Frames 0 to 6: the starts and the cook's peak (the mug has no handler for it).
    CHECK_EQ(g.joined(), std::string("cook wave_start\ncook wave_peak\nmug wave_start\n"));
    // The end: reported before the finish, so its handlers start before the waiter is resumed;
    // both run in this frame's script update, in start order (ScriptScheduler.h): the waiting
    // coroutine is older than the handlers.
    g.frames(1, 0.1);
    CHECK_EQ(g.joined(), std::string("waited\ncook wave_end\nmug wave_end\n"));
    g.frames(3, 0.1);
    CHECK_EQ(g.joined(), std::string("")); // Finished: nothing again.
    CHECK(g.errors.empty());
}

// Handlers are ordinary coroutines: they may wait, replace the animation that reached them and
// leave the room. Missing handlers are ignored; a handler with parameters cannot be started
// (logged) and changes nothing else. Only a new playback reaches its start again.
SCHUIMM_TEST(Runtime_AnimationEventHandlersAreOrdinaryCoroutines)
{
    EventKitchen g(R"(
	func wave_start():
		print("start")

	func wave_peak():
		print("peak")
		play_animation(self, "idle")
		print(get_animation(self))
		wait(0.25)
		print("peak waited")

	func wave_end():
		print("end, never reached: the wave was replaced")

	func footstep(foot: int):
		print("a handler with parameters never starts")
)",
                   R"(	func wave_end():
		print("mug wave_end")
		change_room(get_room("garden"))
		print("never: the kitchen was left")

)",
                   R"(
func cook_waves():
	var waver: actor = get_actor("cook")
	var waving: operation = play_animation(waver, "wave")
	play_animation(waver, "wave")
	wait(waving)
	print("never: the wave was replaced, which cancels its waiter")

func mug_waves():
	play_animation(get_object("mug"), "wave")

func walk_cook():
	walk_to(get_actor("cook"), vec2(380, 100))
)");
    auto& runtime = *g.runtime;
    REQUIRE(runtime.start("cook_waves").has_value());
    g.frames(1, 0.0);
    g.frames(1, 0.1); // One start only, though the wave was requested twice.
    CHECK_EQ(g.joined(), std::string("start\npeak\nidle\n"));
    g.frames(1, 0.1); // The peak replaced the wave: its waiter is cancelled, its end never comes.
    const std::string replaced = g.joined();
    CHECK(replaced.find("end, never reached") == std::string::npos);
    CHECK(replaced.find("never: the wave") == std::string::npos);
    g.frames(2, 0.1);
    CHECK_EQ(g.joined(), std::string("peak waited\n"));
    // Walking reaches the walk clip's footsteps; the cook's handler takes a parameter, so none runs.
    REQUIRE(runtime.start("walk_cook").has_value());
    g.frames(5, 0.1);
    CHECK_EQ(g.joined(), std::string(""));
    CHECK(runtime.activeRoom() != nullptr);
    // A handler that changes the room: the kitchen goes, the garden comes.
    REQUIRE(runtime.start("mug_waves").has_value());
    g.frames(1, 0.0);
    g.frames(4, 0.1);
    const std::string text = g.joined();
    CHECK(text.starts_with("mug wave_end\n"));
    CHECK(text.find("never: the kitchen was left") == std::string::npos);
    REQUIRE(runtime.activeRoom() != nullptr);
    CHECK_EQ(runtime.activeRoom()->resource().id, std::string("garden"));
}

// Continuous walking keeps the walk clip's playback across arrivals (Adventure.md): chained walks
// reach the same footsteps as one long walk, never the clip's start again.
SCHUIMM_TEST(Runtime_ChainedWalksDoNotRepeatTheWalkClipsStart)
{
    const auto footsteps = [](std::string_view walk) {
        EventKitchen g(R"(
	func footstep():
		steps += 1
)",
                       {}, concat(R"(
var steps: int = 0

func walk():
)", walk));
        REQUIRE(g.runtime->start("walk").has_value());
        g.frames(1, 0.0);
        for (int i = 0; i < 10; ++i) g.frames(1, 0.05); // Half a second of walking: 30 frames at 60 FPS.
        CHECK(g.errors.empty());
        return g.global("steps");
    };
    const std::int64_t once = footsteps("\twalk_to(get_actor(\"cook\"), vec2(200, 100))\n");
    // The start, then every third frame: 3, 6, ... 30.
    CHECK_EQ(once, std::int64_t{11});
    CHECK_EQ(footsteps("\tfor x in [110.0, 120.0, 130.0, 140.0, 150.0, 200.0]:\n"
                       "\t\twalk_to(get_actor(\"cook\"), vec2(x, 100))\n"),
             once);
    CHECK_EQ(footsteps("\tfor x in [110.0, 120.0, 130.0, 140.0, 150.0, 200.0]:\n"
                       "\t\tforce_walk_to(get_actor(\"cook\"), vec2(x, 100))\n"),
             once);
}

// Interface objects reach their events like room objects (after the room's entities); their
// handlers run in the interface's behaviour. Scenery layers have no handlers: their events are
// ignored.
SCHUIMM_TEST(Runtime_InterfaceObjectsReachTheirEvents)
{
    Game g;
    g.write("Game.game.json", gameWithSettings(R"("interfaces": ["UI/Panel.interface.json"])"));
    g.write("UI/Panel.interface.json", R"({"version":1,"persistent":true,"id":"panel","script":"UI/Panel.sch",
       "layers":[{"id":"glow","position":[0,0],"animation_resources":{"main":"Art/button.anim.json"},
                  "animations":{"blink":{"resource":"main","clip":"blink"}},"default_animation":"blink"}],
       "objects":[{"id":"button","position":[1,2],"animation_resources":{"main":"Art/button.anim.json"},
                   "animations":{"blink":{"resource":"main","clip":"blink"}},"default_animation":"blink"}]})");
    g.write("Art/button.anim.json", R"({"version":1,"clips":{
       "blink":{"fps":10,"loop":true,"events":[{"frame":0,"event":"lit"}],
                "frames":[{"image":"Art/sheet.png","source":[0,0,8,8],"hold":5}]}}})");
    g.write("UI/Panel.sch", R"(interface:
	func init():
		print("panel init")

object button:
	var lit_count = 0

	func lit():
		lit_count += 1
		print("button lit " + str(lit_count))
)");
    g.build();
    g.newSession();
    g.enter("Rooms/Kitchen.room.json");
    g.frames(1, 0.0);
    CHECK_EQ(g.joined(), std::string("panel init\n"));
    g.frames(1, 0.1); // The default animation's start.
    CHECK_EQ(g.joined(), std::string("button lit 1\n"));
    g.frames(1, 0.3); // Frame 4 of 5.
    CHECK_EQ(g.joined(), std::string(""));
    g.frames(1, 1.0); // Frames 4 to 14: two wraps (5 and 10).
    CHECK_EQ(g.joined(), std::string("button lit 2\nbutton lit 3\n"));
}

// Milestone 4.10 Part III: preserve_phase on a walk whose directional clips differ in length (24
// frames east, 16 west): turning at an arrival continues the same walk playback at the same
// phase; without it the west clip starts from its beginning. Chained walks keep the clip.
SCHUIMM_TEST(Runtime_WalksTurnAtTheSamePhaseWithPreservePhase)
{
    for (const bool preserve : {true, false}) {
        Game g(R"(
func there_and_back():
	walk_to(get_actor("cook"), vec2(200, 100))
	walk_to(get_actor("cook"), vec2(150, 100))
	print("back")
)");
        g.write("Art/cook.anim.json", R"({ "version": 1, "clips": {
  "idle": { "fps": 60, "loop": true, "frames": [ { "image": "Art/sheet.png", "source": [0, 0, 16, 32], "pivot": [8, 32], "hold": 30 } ] },
  "walk_e": { "fps": 60, "loop": true, "frames": [ { "image": "Art/sheet.png", "source": [16, 0, 16, 32], "pivot": [8, 32], "hold": 12 },
                                                    { "image": "Art/sheet.png", "source": [32, 0, 16, 32], "pivot": [8, 32], "hold": 12 } ] },
  "walk_w": { "fps": 60, "loop": true, "frames": [ { "image": "Art/sheet.png", "source": [16, 0, 16, 32], "pivot": [8, 32], "hold": 8 },
                                                    { "image": "Art/sheet.png", "source": [32, 0, 16, 32], "pivot": [8, 32], "hold": 8 } ] }
} })");
        std::string actor(cookActor);
        const std::string_view walk = R"("walk": { "any": { "resource": "main", "clip": "walk" } })";
        actor.replace(actor.find(walk), walk.size(),
                      concat(R"("walk": { "east": { "resource": "main", "clip": "walk_e" }, "west": { "resource": "main", "clip": "walk_w" },
                                          "fallback": "east")", preserve ? R"(, "preserve_phase": true)" : "", " }"));
        g.write("Actors/Cook.actor.json", actor);
        g.build();
        g.newSession();
        g.enter("Rooms/Kitchen.room.json");
        g.frames(1, 0.0);
        REQUIRE(g.runtime->start("there_and_back").has_value());
        bool turned = false;
        for (int i = 0; i < 60 && !turned; ++i) {
            g.runtime->update(0.0371);
            const room::ActorInstance& cook = *g.runtime->activeRoom()->actor("cook");
            const animation::AnimationPlayer::State east = cook.channels().base().player.state();
            const bool wasEast = cook.facing() == room::Facing::East;
            g.host.update(0.0371);
            if (!wasEast || cook.facing() != room::Facing::West) continue;
            turned = true;
            const animation::AnimationPlayer& west = cook.channels().base().player;
            CHECK(west.status() == animation::PlaybackStatus::Playing);
            if (preserve) {
                CHECK_EQ(west.playbackGeneration(), east.generation); // The same walk playback,
                CHECK_EQ(west.position(), east.position * 16 / 24);   // at the same phase.
            } else {
                CHECK_EQ(west.playbackGeneration(), east.generation + 1); // Started again.
                CHECK_EQ(west.position(), std::uint64_t{0});
            }
        }
        CHECK(turned);
        g.frames(30, 0.05);
        CHECK_EQ(g.joined(), std::string("back\n"));
    }
}

// --- Animated properties (Adventure.md, "Animated properties") ---------------------------------

namespace {

constexpr std::string_view operationScript = R"(func slide(kind: int, seconds: float):
	var mug: object = get_object("mug")
	set_position(mug, vec2(50, 50))
	if kind == 0:
		move_to(mug, vec2(150, 250), seconds)
	if kind == 1:
		move_to(mug, vec2(150, 250), seconds, Easing.EASE_IN)
	if kind == 2:
		move_to(mug, vec2(150, 250), seconds, Easing.EASE_OUT)
	if kind == 3:
		move_to(mug, vec2(150, 250), seconds, Easing.EASE_IN_OUT)
	if kind == 4:
		move_to(mug, vec2(150, 250), seconds, Easing.LINEAR)
	print("slid")
	print(get_position(mug))

func slide_to(to: vec2, seconds: float):
	move_to(get_object("mug"), to, seconds)
	print("arrived")
	print(get_position(get_object("mug")))

func place_mug(at: vec2):
	set_position(get_object("mug"), at)

func bad(kind: int):
	var mug: object = get_object("mug")
	if kind == 0:
		move_to(mug, vec2(0, 0), -1.0)
	if kind == 1:
		move_to(mug, vec2(0, 0), 3600.5)
	if kind == 2:
		move_to(mug, vec2(2000000, 0), 1.0)
	if kind == 3:
		move_to(get_actor("nobody"), vec2(0, 0), 1.0)

func cook_walk(to: vec2):
	walk_to(get_actor("cook"), to)
	print("walked")

func cook_force(to: vec2):
	force_walk_to(get_actor("cook"), to)
	print("forced")

func cook_slide(to: vec2, seconds: float):
	move_to(get_actor("cook"), to, seconds)
	print("cook slid")

func mug_unpauseable():
	set_pauseable(get_object("mug"), False)

func mug_pauseable():
	set_pauseable(get_object("mug"), True)
)";

Vec2 mugPosition(Game& g)
{
    const room::RoomObject* mug = g.runtime->activeRoom()->object("mug");
    REQUIRE(mug != nullptr);
    return mug->position();
}

script::CoroutineHandle startOperation(Game& g, std::string_view function, std::vector<script::Value> arguments = {})
{
    auto started = g.runtime->start(function, std::move(arguments));
    if (!started) std::fprintf(stderr, "%s\n", started.error().message.c_str());
    REQUIRE(started.has_value());
    g.frames(1, 0.0);
    return *started;
}

script::Value floatArg(double v) { return script::Value::fromFloat(v); }

} // namespace

// Each easing puts the entity at its curve's value of the elapsed fraction, whatever the steps;
// the operation ends exactly on the destination, and the caller continues then.
SCHUIMM_TEST(AnimatedProperties_MoveToFollowsItsEasingAndArrivesExactly)
{
    Game g(operationScript);
    g.enter("Rooms/Kitchen.room.json");
    (void)g.joined();
    const auto expectAt = [&](double progress) {
        checkNear(mugPosition(g), {static_cast<float>(50.0 + 100.0 * progress), static_cast<float>(50.0 + 200.0 * progress)});
    };
    for (const auto& [kind, easing] : {std::pair{0, Easing::Linear}, std::pair{1, Easing::EaseIn}, std::pair{2, Easing::EaseOut},
                                       std::pair{3, Easing::EaseInOut}, std::pair{4, Easing::Linear}}) {
        (void)startOperation(g, "slide", {script::Value::fromInt(kind), floatArg(1.0)});
        expectAt(0.0);
        REQUIRE(g.runtime->context().propertyOperations().size() == 1);
        CHECK(g.runtime->context().propertyOperations()[0].easing == easing);
        // Steps of 1/8 s add up exactly (ten steps of 0.1 s fall just short of a second).
        g.frames(3, 0.125);
        expectAt(ease(easing, 0.375));
        g.frames(3, 0.125);
        expectAt(ease(easing, 0.75));
        CHECK(g.joined().empty());
        g.frames(2, 0.125);
        CHECK(mugPosition(g) == (Vec2{150, 250}));
        CHECK_EQ(g.joined(), std::string("slid\nvec2(150.0, 250.0)\n"));
        CHECK(g.runtime->context().propertyOperations().empty());
    }
    // Irregular steps reach the same values; a long last step ends exactly on the destination.
    (void)startOperation(g, "slide", {script::Value::fromInt(3), floatArg(2.0)});
    for (const double step : {0.37, 0.01, 0.25, 0.0, 0.42}) g.frames(1, step);
    expectAt(ease(Easing::EaseInOut, 1.05 / 2.0));
    g.frames(1, 5.0);
    CHECK(mugPosition(g) == (Vec2{150, 250}));
    CHECK_EQ(g.joined(), std::string("slid\nvec2(150.0, 250.0)\n"));
    // A tiny duration ends in the next update; the longest is accepted; zero applies at once
    // (the caller does not wait at all).
    (void)startOperation(g, "slide", {script::Value::fromInt(0), floatArg(1e-6)});
    CHECK(g.joined().empty());
    g.frames(1, 0.1);
    CHECK_EQ(g.joined(), std::string("slid\nvec2(150.0, 250.0)\n"));
    (void)startOperation(g, "slide", {script::Value::fromInt(0), floatArg(3600.0)});
    g.frames(1, 36.0);
    expectAt(0.01);
    (void)startOperation(g, "slide", {script::Value::fromInt(0), floatArg(0.0)});
    CHECK_EQ(g.joined(), std::string("slid\nvec2(150.0, 250.0)\n"));
    CHECK(g.runtime->context().propertyOperations().empty());
}

// A new request replaces the operation from where it is (its caller does not continue); the
// replaced caller's cancellation never touches the replacement; cancelling the waiter stops the
// entity where it is; set_position() ends the operation; an invalid request changes nothing.
SCHUIMM_TEST(AnimatedProperties_ReplacementCancellationAndInvalidRequests)
{
    Game g(operationScript);
    g.enter("Rooms/Kitchen.room.json");
    (void)g.joined();
    const auto vec = [](float x, float y) { return vec2Arg({x, y}); };
    (void)startOperation(g, "place_mug", {vec(50, 50)});
    const auto first = startOperation(g, "slide_to", {vec(150, 50), floatArg(1.0)});
    g.frames(4, 0.125);
    checkNear(mugPosition(g), {100, 50});
    const auto second = startOperation(g, "slide_to", {vec(100, 150), floatArg(1.0)});
    g.frames(1, 0.0); // The replaced caller hears it at the next publish().
    CHECK(cancelled(g, first));
    REQUIRE(g.runtime->context().propertyOperations().size() == 1);
    const auto& change = std::get<VectorChange>(g.runtime->context().propertyOperations()[0].change);
    CHECK(change.start == (Vec2{100, 50}));
    CHECK(g.host.scheduler().cancel(first) == false); // Already over: nothing to abandon.
    g.frames(4, 0.125);
    checkNear(mugPosition(g), {100, 100});
    // Cancelling the waiter: the mug stays where it is.
    CHECK(g.host.scheduler().cancel(second));
    g.frames(3, 0.1);
    checkNear(mugPosition(g), {100, 100});
    CHECK(g.runtime->context().propertyOperations().empty());
    CHECK(g.joined().empty());
    // set_position() ends it.
    const auto third = startOperation(g, "slide_to", {vec(300, 300), floatArg(1.0)});
    g.frames(2, 0.125);
    (void)startOperation(g, "place_mug", {vec(10, 10)});
    g.frames(5, 0.125);
    CHECK(mugPosition(g) == (Vec2{10, 10}));
    CHECK(cancelled(g, third));
    CHECK(g.joined().empty());
    // Invalid requests fail without touching the operation in progress.
    (void)startOperation(g, "slide_to", {vec(110, 10), floatArg(1.0)});
    g.frames(2, 0.125);
    for (int kind = 0; kind < 4; ++kind) {
        (void)startOperation(g, "bad", {script::Value::fromInt(kind)});
        CHECK(g.joined().contains("move_to"));
        REQUIRE(g.runtime->context().propertyOperations().size() == 1);
    }
    checkNear(mugPosition(g), {35, 10});
    g.frames(6, 0.125);
    CHECK_EQ(g.joined(), std::string("arrived\nvec2(110.0, 10.0)\n"));
}

// move_to() stops a walk and does not walk: no path, facing or walk animation; a walk replaces
// a move_to() from where the actor is.
SCHUIMM_TEST(AnimatedProperties_MoveToAndWalkingReplaceEachOther)
{
    Game g(operationScript);
    g.enter("Rooms/Kitchen.room.json");
    (void)g.joined();
    room::ActorInstance& cook = *g.runtime->activeRoom()->actor("cook");
    const auto vec = [](float x, float y) { return vec2Arg({x, y}); };
    const auto walk = startOperation(g, "cook_walk", {vec(300, 100)});
    g.frames(2, 0.1);
    REQUIRE(cook.isWalking());
    const room::Facing facing = cook.facing();
    const Vec2 stopped = cook.position();
    const auto slide = startOperation(g, "cook_slide", {vec(stopped.x, 250), floatArg(1.0)});
    CHECK(!cook.isWalking());
    g.frames(1, 0.0);
    CHECK(cancelled(g, walk));
    CHECK_EQ(clipOf(cook), std::string("idle"));
    g.frames(5, 0.1);
    checkNear(cook.position(), {stopped.x, stopped.y + (250.0f - stopped.y) * 0.5f});
    CHECK(cook.facing() == facing);
    CHECK(!cook.isWalking());
    CHECK_EQ(clipOf(cook), std::string("idle"));
    // A walk takes over from where the actor is.
    const Vec2 between = cook.position();
    const auto walked = startOperation(g, "cook_walk", {vec(between.x + 50, between.y)});
    CHECK(g.runtime->context().propertyOperations().empty());
    g.frames(1, 0.0);
    CHECK(cancelled(g, slide));
    CHECK(g.runtime->context().propertyOperations().empty());
    g.frames(10, 0.1);
    CHECK(cook.position() == (Vec2{between.x + 50, between.y}));
    CHECK_EQ(g.joined(), std::string("walked\n"));
    (void)walked;
    // A forced walk too; and a walk to where the actor already is.
    const auto slid = startOperation(g, "cook_slide", {vec(100, 100), floatArg(1.0)});
    g.frames(2, 0.1);
    (void)startOperation(g, "cook_force", {vec(cook.position().x, cook.position().y - 20)});
    g.frames(1, 0.0);
    CHECK(cancelled(g, slid));
    g.frames(5, 0.1);
    CHECK_EQ(g.joined(), std::string("forced\n"));
    const auto again = startOperation(g, "cook_slide", {vec(100, 100), floatArg(1.0)});
    g.frames(2, 0.1);
    (void)startOperation(g, "cook_walk", {vec(cook.position().x, cook.position().y)});
    g.frames(1, 0.0);
    CHECK(cancelled(g, again));
    CHECK(g.runtime->context().propertyOperations().empty());
    CHECK_EQ(g.joined(), std::string("walked\n"));
    // The straight line ignores the walkable area: anywhere within the coordinate range.
    (void)startOperation(g, "cook_slide", {vec(-40, 900), floatArg(0.5)});
    g.frames(5, 0.1);
    CHECK(cook.position() == (Vec2{-40, 900}));
    CHECK_EQ(g.joined(), std::string("cook slid\n"));
}

namespace {

// The kitchen game with a persistent "panel" (a knob object), a temporary "note" and an item.
void addAnimatedInterfaces(Game& g)
{
    g.write("UI/Panel.interface.json", R"({"version":1,"persistent":true,"id":"panel","visible":true,"order":1,
        "objects":[{"id":"knob","position":[10,10],"sprite":"Art/sheet.png"}]})");
    g.write("UI/Note.interface.json", R"({"version":1,"id":"note","visible":true})");
    g.write("Items/Key.item.json", R"({"version":1,"id":"key","sprite":"Art/sheet.png"})");
    g.write("Game.game.json", gameWithSettings(R"("interfaces": ["UI/Panel.interface.json", "UI/Note.interface.json"],
        "items": ["Items/Key.item.json"])"));
    g.write("Scripts/Interface.sch", concat(interfaceScript, operationScript, R"(
func slide_panel(to: vec2, seconds: float):
	move_to(get_interface("panel"), to, seconds)
	print("panel slid")

func slide_knob(to: vec2, seconds: float):
	move_to(get_interface_object(get_interface("panel"), "knob"), to, seconds, Easing.EASE_OUT)
	print("knob slid")

func slide_key(seconds: float):
	load_interface("note")
	set_interface(get_item("key"), note)
	move_to(get_item("key"), vec2(40, 30), seconds)
	print("never: the note went")

func drop_note():
	unload_interface(note)
	print("note gone")

func slide_mug(seconds: float):
	move_to(get_object("mug"), vec2(250, 50), seconds)
	print("mug slid")

func leave():
	change_room(garden, Transition.IMMEDIATE)
)"));
    g.build();
    g.newSession();
}

} // namespace

// Interfaces, their objects and items move like room entities; each operation freezes with its
// target (not with its caller); operations end with their entities: the room's when it is left,
// an interface's and its items' when it is unloaded; persistent ones go on.
SCHUIMM_TEST(AnimatedProperties_InterfacesPauseAndLifetime)
{
    Game g;
    addAnimatedInterfaces(g);
    REQUIRE(g.runtime->startGame().has_value());
    g.enter("Rooms/Kitchen.room.json");
    g.frames(1, 0.0);
    (void)g.joined();
    InterfaceScene* panel = g.runtime->interfaceScene("panel");
    REQUIRE(panel != nullptr);
    const room::RoomObject* knob = panel->object("knob");
    REQUIRE(knob != nullptr);
    const auto vec = [](float x, float y) { return vec2Arg({x, y}); };
    (void)startOperation(g, "slide_panel", {vec(100, 50), floatArg(1.0)});
    (void)startOperation(g, "slide_knob", {vec(30, 10), floatArg(1.0)});
    g.frames(5, 0.1);
    checkNear(panel->position(), {50, 25});
    checkNear(knob->position(), {25, 10});
    // Paused: the pauseable panel and knob wait; the unpauseable mug goes on and ends, and its
    // (pauseable) caller continues once the game resumes.
    (void)startOperation(g, "mug_unpauseable");
    (void)startOperation(g, "place_mug", {vec(50, 50)});
    (void)startOperation(g, "slide_to", {vec(150, 50), floatArg(0.5)});
    g.runtime->context().setGamePaused(true);
    g.frames(6, 0.1);
    checkNear(panel->position(), {50, 25});
    checkNear(knob->position(), {25, 10});
    CHECK(mugPosition(g) == (Vec2{150, 50}));
    CHECK(g.joined().empty());
    g.runtime->context().setGamePaused(false);
    g.frames(1, 0.1);
    CHECK_EQ(g.joined(), std::string("arrived\nvec2(150.0, 50.0)\n"));
    checkNear(panel->position(), {60, 30});
    // Leaving the room ends the mug's operation ("destroyed": its caller does not continue);
    // the panel's goes on in the next room.
    (void)startOperation(g, "slide_mug", {floatArg(1.0)});
    g.frames(1, 0.1);
    REQUIRE(g.runtime->context().propertyOperations().size() == 3);
    (void)startOperation(g, "leave");
    g.frames(2, 0.1);
    CHECK_EQ(g.runtime->activeRoom()->resource().id, std::string("garden"));
    CHECK(g.runtime->context().propertyOperations().size() == 2);
    g.frames(5, 0.1);
    CHECK(panel->position() == (Vec2{100, 50}));
    CHECK(knob->position() == (Vec2{30, 10}));
    const std::string slid = g.joined();
    CHECK(slid.contains("panel slid\nknob slid\n"));
    CHECK(!slid.contains("mug slid"));
    // Unloading an interface ends the operations of the items placed in it (they return to the
    // origin) without their callers continuing.
    (void)startOperation(g, "slide_key", {floatArg(1.0)});
    g.frames(3, 0.1);
    const ItemInstance* key = nullptr;
    for (const ItemInstance& item : g.runtime->inventory().items()) {
        if (item.resource->id == "key") key = &item;
    }
    REQUIRE(key != nullptr);
    checkNear(key->position, {12, 9});
    (void)startOperation(g, "drop_note");
    g.frames(3, 0.1);
    CHECK(key->position == (Vec2{0, 0}));
    CHECK(g.runtime->context().propertyOperations().empty());
    CHECK_EQ(g.joined(), std::string("note gone\n"));
}

namespace {

constexpr std::string_view appearanceOperationScript = R"(
func turn(degrees: float, seconds: float):
	rotate(get_actor("cook"), degrees, seconds)
	print("turned " + str(get_rotation(get_actor("cook"))))

func turn_to(degrees: float):
	set_rotation(get_actor("cook"), degrees)

func turn_far():
	rotate(get_actor("cook"), 2000000.0, 1.0)

func stretch_oven(seconds: float):
	set_perspective_scaling(get_object("oven"), True)
	scale_to(get_object("oven"), vec2(2, 0.5), seconds)
	print("stretched")
	print(get_scale(get_object("oven")))
	print(get_effective_scale(get_object("oven")))

func grow_cook():
	scale_to(get_actor("cook"), 2.0, 0.5, Easing.EASE_OUT)
	print("grown")
	print(get_scale(get_actor("cook")))

func flatten_oven():
	scale_to(get_object("oven"), 0.0, 1.0)

func reset_oven_scale():
	set_scale(get_object("oven"), 1.0)

func vanish_cook(seconds: float):
	fade_to(get_actor("cook"), 0.0, seconds)
	print("vanished " + str(is_visible(get_actor("cook"))))

func cook_picked():
	print("cook picked " + str(get_entity_at(vec2(100, 90)) == get_actor("cook")))

func show_cook():
	set_opacity(get_actor("cook"), 1.0)

func darken_sky(easing: int):
	if easing == 0:
		tint_to(get_layer("sky"), "#000000", 1.0)
	if easing == 1:
		tint_to(get_layer("sky"), "#000000", 1.0, Easing.EASE_IN)
	print("dark " + get_tint(get_layer("sky")))

func sky_tint():
	print(get_tint(get_layer("sky")) + " " + get_light_map() + " " + str(is_light_map_enabled(get_layer("sky"))))

func clear_sky():
	set_tint(get_layer("sky"), "#FFFFFF")

func translucent_sky():
	tint_to(get_layer("sky"), "#FF000080", 1.0)
)";

float cookRotation(Game& g) { return g.runtime->activeRoom()->actor("cook")->appearance().rotation; }

} // namespace

// rotate() turns by a signed number of degrees (several turns included) from the rotation when it
// starts; the getter stays normalized, the end is exact, a replacement goes on from the current
// angle, and set_rotation() ends it.
SCHUIMM_TEST(AnimatedProperties_RotateTurnsByItsDisplacement)
{
    Game g;
    writeLayeredGame(g, appearanceOperationScript);
    const auto near = [&](float expected) {
        const float actual = cookRotation(g);
        if (std::fabs(actual - expected) > 1e-3f) std::fprintf(stderr, "rotation %f, expected %f\n", static_cast<double>(actual), static_cast<double>(expected));
        CHECK(std::fabs(actual - expected) <= 1e-3f);
    };
    const auto turn = [&](double degrees, double seconds) {
        return startOperation(g, "turn", {floatArg(degrees), floatArg(seconds)});
    };
    (void)startOperation(g, "turn_to", {floatArg(350.0)});
    // Clockwise across zero.
    (void)turn(20.0, 1.0);
    g.frames(2, 0.125);
    near(355.0f);
    g.frames(2, 0.125);
    near(0.0f);
    g.frames(4, 0.125);
    CHECK_EQ(g.joined(), std::string("turned 10.0\n"));
    // Counterclockwise back across zero.
    (void)turn(-30.0, 1.0);
    g.frames(4, 0.125);
    near(355.0f);
    g.frames(4, 0.125);
    CHECK_EQ(g.joined(), std::string("turned 340.0\n"));
    // Two turns: the angle goes all the way round twice and ends exactly where it started.
    (void)turn(720.0, 1.0);
    g.frames(1, 0.125);
    near(70.0f);
    g.frames(3, 0.125);
    near(340.0f);
    g.frames(4, 0.125);
    CHECK_EQ(g.joined(), std::string("turned 340.0\n"));
    (void)turn(360.0, 0.5);
    g.frames(4, 0.125);
    CHECK_EQ(g.joined(), std::string("turned 340.0\n"));
    // A turn and a half back.
    (void)turn(-540.0, 1.0);
    g.frames(8, 0.125);
    CHECK_EQ(g.joined(), std::string("turned 160.0\n"));
    // A replacement starts from the current (normalized) angle; the replaced caller stops.
    const auto first = turn(720.0, 1.0);
    g.frames(2, 0.125);
    near(340.0f); // 160 + 180.
    const auto second = turn(90.0, 1.0);
    g.frames(1, 0.0);
    CHECK(cancelled(g, first));
    REQUIRE(g.runtime->context().propertyOperations().size() == 1);
    const auto& angle = std::get<AngleChange>(g.runtime->context().propertyOperations()[0].change);
    CHECK(std::fabs(angle.start - 340.0) < 1e-3);
    CHECK(angle.displacement == 90.0);
    g.frames(4, 0.125);
    near(25.0f);
    // set_rotation() ends it where it puts the actor.
    (void)startOperation(g, "turn_to", {floatArg(5.0)});
    g.frames(1, 0.0);
    CHECK(cancelled(g, second));
    g.frames(8, 0.125);
    near(5.0f);
    CHECK(g.joined().empty());
    // Too many turns: an error, nothing changes; zero seconds turns at once.
    (void)startOperation(g, "turn_far");
    CHECK(g.joined().contains("the turn must be finite"));
    CHECK(g.runtime->context().propertyOperations().empty());
    (void)turn(-725.0, 0.0);
    CHECK_EQ(g.joined(), std::string("turned 0.0\n"));
}

// scale_to() sets the manual scale per axis (perspective stays separate); fade_to() changes only
// the opacity (a transparent actor is no longer picked, but stays visible); tint_to() rounds each
// channel from the endpoints, and leaves the light map to the room. The setters end them.
SCHUIMM_TEST(AnimatedProperties_ScaleFadeAndTintOperations)
{
    Game g;
    writeLayeredGame(g, appearanceOperationScript);
    room::RoomInstance& room = *g.runtime->activeRoom();
    const room::RoomObject& oven = *room.object("oven");
    const room::ActorInstance& cook = *room.actor("cook");
    // The oven at y 50 has a perspective scale of 0.75 under the manual one.
    (void)startOperation(g, "stretch_oven", {floatArg(1.0)});
    g.frames(4, 0.125);
    checkNear(oven.appearance().scale, {1.5f, 0.75f});
    checkNear(room.effectiveScale(oven), {1.125f, 0.5625f});
    g.frames(4, 0.125);
    CHECK_EQ(g.joined(), std::string("stretched\nvec2(2.0, 0.5)\nvec2(1.5, 0.375)\n"));
    (void)startOperation(g, "grow_cook");
    g.frames(4, 0.125);
    CHECK_EQ(g.joined(), std::string("grown\nvec2(2.0, 2.0)\n"));
    (void)startOperation(g, "flatten_oven");
    CHECK(g.joined().contains("scale"));
    CHECK(g.runtime->context().propertyOperations().empty());
    const auto stretching = startOperation(g, "stretch_oven", {floatArg(1.0)});
    g.frames(2, 0.125);
    (void)startOperation(g, "reset_oven_scale");
    g.frames(1, 0.0);
    CHECK(cancelled(g, stretching));
    CHECK(oven.appearance().scale == (Vec2{1, 1}));
    // Fading: picked until fully transparent, visible throughout.
    (void)startOperation(g, "vanish_cook", {floatArg(1.0)});
    g.frames(4, 0.125);
    CHECK(std::fabs(cook.appearance().opacity - 0.5f) < 1e-6f);
    (void)startOperation(g, "cook_picked");
    CHECK_EQ(g.joined(), std::string("cook picked True\n"));
    g.frames(4, 0.125);
    CHECK_EQ(g.joined(), std::string("vanished True\n"));
    CHECK(cook.appearance().opacity == 0.0f);
    (void)startOperation(g, "cook_picked");
    CHECK_EQ(g.joined(), std::string("cook picked False\n"));
    const auto vanishing = startOperation(g, "vanish_cook", {floatArg(1.0)});
    (void)startOperation(g, "show_cook");
    g.frames(1, 0.0);
    CHECK(cancelled(g, vanishing));
    g.frames(4, 0.125);
    CHECK(cook.appearance().opacity == 1.0f);
    // Tints: each channel rounded (from 255 to 0, half way is 127.5: a half rounds away from the
    // start, 127); eased; exact at the end; the
    // light map stays selected and applied apart from the tint.
    const room::SceneryLayer& sky = *room.layer("sky");
    (void)startOperation(g, "darken_sky", {script::Value::fromInt(0)});
    g.frames(4, 0.125);
    CHECK(sky.appearance().tint == 0x7F7F7FFFu);
    (void)startOperation(g, "sky_tint");
    CHECK_EQ(g.joined(), std::string("#7F7F7F day False\n"));
    g.frames(4, 0.125);
    CHECK_EQ(g.joined(), std::string("dark #000000\n"));
    (void)startOperation(g, "clear_sky");
    (void)startOperation(g, "darken_sky", {script::Value::fromInt(1)});
    g.frames(4, 0.125); // 0.5 eased in: 0.25 of the way, 191.25 of 255 left.
    CHECK(sky.appearance().tint == 0xBFBFBFFFu);
    const auto darkening = g.runtime->context().propertyOperations().size();
    CHECK(darkening == 1);
    (void)startOperation(g, "clear_sky");
    g.frames(8, 0.125);
    CHECK(sky.appearance().tint == 0xFFFFFFFFu);
    CHECK(g.runtime->context().propertyOperations().empty());
    CHECK(g.joined().empty());
    (void)startOperation(g, "translucent_sky");
    CHECK(g.joined().contains("a tint is an opaque colour"));
    CHECK(g.runtime->context().propertyOperations().empty());
}

// fade_in(), fade_out() and fade_to() share the interface's one opacity operation: only a
// fade_out() that completes hides the interface (also at zero seconds); a replaced or cancelled
// one leaves it shown where it was. set_opacity() ends a fade and keeps the visibility; picking
// and modality ignore the group opacity.
SCHUIMM_TEST(Fades_InterfaceOpacityHasOneOwner)
{
    Game g;
    addInterfaceFades(g);
    REQUIRE(g.runtime->startGame().has_value());
    InterfaceScene* panel = g.runtime->interfaceScene("panel");
    REQUIRE(panel != nullptr);
    const auto near = [&](float expected) { CHECK(std::fabs(panel->opacity() - expected) < 1e-4f); };
    const auto start = [&](std::string_view f, std::vector<script::Value> arguments) {
        auto started = g.runtime->start(f, std::move(arguments));
        REQUIRE(started.has_value());
        g.frames(1, 0.0);
        return *started;
    };
    const auto seconds = [](double s) { return script::Value::fromFloat(s); };
    // fade_to() changes the opacity of a shown interface and never its visibility; a transparent
    // modal interface is still picked and still blocks what lies beneath it.
    start("pop", {});
    start("dim", {seconds(0.0), seconds(1.0)});
    g.frames(4, 0.125);
    near(0.5f);
    g.frames(4, 0.125);
    CHECK_EQ(g.joined(), std::string("dimmed True 0.0\n"));
    CHECK(panel->visible());
    start("panel_modal", {});
    start("picked", {});
    CHECK_EQ(g.joined(), std::string("picked True\n"));
    // A fade_out() replaced by a fade_to() never hides: its hide went with it.
    start("panel_opacity", {seconds(1.0)});
    const auto out = start("hide", {seconds(1.0)});
    g.frames(4, 0.125);
    near(0.5f);
    start("dim", {seconds(0.25), seconds(1.0)});
    g.frames(1, 0.0);
    CHECK(cancelled(g, out));
    g.frames(10, 0.125);
    CHECK(panel->visible());
    near(0.25f);
    CHECK_EQ(g.joined(), std::string("opacity 1.0\ndimmed True 0.25\n"));
    // A fade_out() replaced by a fade_in() goes back up from where it is; one whose waiter is
    // cancelled stops there, shown.
    const auto out2 = start("hide", {seconds(1.0)});
    g.frames(2, 0.125);
    near(0.1875f);
    start("show", {seconds(1.0)});
    g.frames(1, 0.0);
    CHECK(cancelled(g, out2));
    g.frames(8, 0.125);
    CHECK_EQ(g.joined(), std::string("shown True\n"));
    near(1.0f);
    const auto out3 = start("hide", {seconds(1.0)});
    g.frames(4, 0.125);
    CHECK(g.host.scheduler().cancel(out3));
    g.frames(8, 0.125);
    CHECK(panel->visible());
    near(0.5f);
    CHECK(g.runtime->context().propertyOperations().empty());
    // set_opacity() ends a fade where it says, keeping the visibility; get_opacity() reads it.
    const auto out4 = start("hide", {seconds(1.0)});
    g.frames(2, 0.125);
    start("panel_opacity", {seconds(0.3)});
    g.frames(1, 0.0);
    CHECK(cancelled(g, out4));
    g.frames(8, 0.125);
    CHECK(panel->visible());
    near(0.3f);
    CHECK_EQ(g.joined(), std::string("opacity 0.30000001192092896\n")); // (a float)
    // At zero seconds fade_out() hides at once; fade_to(0) does not.
    start("dim", {seconds(0.0), seconds(0.0)});
    CHECK(panel->visible());
    start("hide", {seconds(0.0)});
    CHECK(!panel->visible());
    CHECK_EQ(g.joined(), std::string("dimmed True 0.0\nhidden False\n"));
    // fade_to() on a hidden interface changes its opacity only.
    start("dim", {seconds(0.5), seconds(0.5)});
    g.frames(4, 0.125);
    CHECK(!panel->visible());
    near(0.5f);
    CHECK_EQ(g.joined(), std::string("dimmed False 0.5\n"));
    // fade_out() on a hidden interface: nothing while its opacity rests; while a fade_to()
    // changes it, the fade_out() replaces it and takes the opacity to 0, keeping it hidden.
    start("hide", {seconds(1.0)});
    CHECK(g.runtime->context().propertyOperations().empty());
    near(0.5f);
    CHECK_EQ(g.joined(), std::string("hidden False\n"));
    const auto brighten = start("dim", {seconds(1.0), seconds(5.0)});
    g.frames(8, 0.125);
    near(0.6f);
    start("hide", {seconds(0.0)});
    g.frames(1, 0.0);
    CHECK(cancelled(g, brighten));
    CHECK(!panel->visible());
    near(0.0f);
    g.frames(8, 0.125);
    near(0.0f);
    CHECK(g.runtime->context().propertyOperations().empty());
    CHECK_EQ(g.joined(), std::string("hidden False\n"));
    start("panel_opacity", {seconds(0.5)});
    const auto brighten2 = start("dim", {seconds(1.0), seconds(5.0)});
    g.frames(8, 0.125);
    start("hide", {seconds(1.0)});
    g.frames(1, 0.0);
    CHECK(cancelled(g, brighten2));
    g.frames(4, 0.125);
    near(0.3f); // From 0.6 halfway to 0.
    g.frames(4, 0.125);
    near(0.0f);
    CHECK(!panel->visible());
    CHECK(g.runtime->context().propertyOperations().empty());
    CHECK_EQ(g.joined(), std::string("opacity 0.5\nhidden False\n"));
    start("panel_opacity", {seconds(0.5)});
    CHECK_EQ(g.joined(), std::string("opacity 0.5\n"));
    // Out of range: an error that changes nothing.
    start("panel_opacity", {seconds(1.5)});
    CHECK(g.joined().contains("the opacity must be from 0 to 1"));
    start("dim", {seconds(-0.5), seconds(1.0)});
    CHECK(g.joined().contains("the opacity must be from 0 to 1"));
    near(0.5f);
    CHECK(g.runtime->context().propertyOperations().empty());
}

// The scene's group opacity and its objects' own opacity combine: the object is drawn at its
// opacity into the layer, the layer at the scene's onto the screen.
SCHUIMM_TEST(Fades_SceneAndObjectOpacityCombine)
{
    test::FakeRenderer renderer;
    Game g;
    addInterfaceFades(g);
    REQUIRE(g.runtime->startGame().has_value());
    ResourceCache<Image> images(*g.locator, loadImage);
    TextureCache textures(renderer, images);
    for (const auto& [function, level] : {std::pair{"pop", -1.0}, std::pair{"panel_opacity", 0.4}, std::pair{"knob_opacity", 0.5}}) {
        std::vector<script::Value> arguments;
        if (level >= 0.0) arguments.push_back(script::Value::fromFloat(level));
        REQUIRE(g.runtime->start(function, std::move(arguments)).has_value());
        g.frames(1, 0.0);
    }
    REQUIRE(g.runtime->drawInterfaces(renderer, textures).has_value());
    REQUIRE(renderer.sprites.size() == 3);
    REQUIRE(renderer.spriteTargets[0] != nullptr);
    CHECK(std::fabs(renderer.sprites[0].tint.a - 0.5f) < 1e-3f);
    CHECK(std::fabs(renderer.sprites[1].tint.a - 0.4f) < 1e-3f);
}

// While the game is paused an operation of a pauseable entity starts frozen (a zero-duration one
// applies at once, like a setter); it follows its entity's pauseability as that changes, and no
// frozen time is caught up after the resume.
SCHUIMM_TEST(AnimatedProperties_PauseFreezesFromTheStartAndFollowsPauseability)
{
    Game g(operationScript);
    g.enter("Rooms/Kitchen.room.json");
    (void)g.joined();
    const auto vec = [](float x, float y) { return vec2Arg({x, y}); };
    // The callers here run during the pause (as an unpauseable menu's would).
    const auto startUnpaused = [&](std::string_view function, std::vector<script::Value> arguments) {
        auto started = g.runtime->start(function, std::move(arguments));
        REQUIRE(started.has_value());
        REQUIRE(g.host.scheduler().setPauseOverride(*started, false));
        g.frames(1, 0.0);
        return *started;
    };
    (void)startOperation(g, "place_mug", {vec(50, 50)});
    g.runtime->context().setGamePaused(true);
    (void)startUnpaused("slide_to", {vec(150, 50), floatArg(1.0)});
    REQUIRE(g.runtime->context().propertyOperations().size() == 1);
    g.frames(4, 0.125);
    CHECK(mugPosition(g) == (Vec2{50, 50}));
    CHECK(g.runtime->context().propertyOperations()[0].elapsed == 0.0);
    // Unpauseable now: it moves during the pause; pauseable again: it stops.
    (void)startUnpaused("mug_unpauseable", {});
    g.frames(2, 0.125);
    checkNear(mugPosition(g), {75, 50});
    (void)startUnpaused("mug_pauseable", {});
    g.frames(4, 0.125);
    checkNear(mugPosition(g), {75, 50});
    // Resumed: it goes on from there, without catching up.
    g.runtime->context().setGamePaused(false);
    g.frames(2, 0.125);
    checkNear(mugPosition(g), {100, 50});
    g.frames(4, 0.125);
    CHECK(mugPosition(g) == (Vec2{150, 50}));
    CHECK_EQ(g.joined(), std::string("arrived\nvec2(150.0, 50.0)\n"));
    // Zero seconds during a pause: at once.
    g.runtime->context().setGamePaused(true);
    (void)startUnpaused("slide_to", {vec(20, 30), floatArg(0.0)});
    CHECK(mugPosition(g) == (Vec2{20, 30}));
    CHECK_EQ(g.joined(), std::string("arrived\nvec2(20.0, 30.0)\n"));
    CHECK(g.runtime->context().propertyOperations().empty());
}
