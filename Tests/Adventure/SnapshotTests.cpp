// Session snapshots (Snapshots.md): the content manifest and snapshot compatibility, and
// capturing and restoring the world of a game session.

#include "TestAssets.h"
#include "TestFramework.h"
#include "TestImage.h"

#include "Adventure/GameBuild.h"
#include "Adventure/GameManifest.h"
#include "Adventure/GameSession.h"
#include "Adventure/SessionSnapshot.h"
#include "Core/Common/StringBuilder.h"
#include "Core/Logging/Logger.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Script/Bytecode/BytecodeWriter.h"
#include "Script/Runtime/NativeRegistry.h"

#include <algorithm>
#include <functional>
#include <limits>
#include <string>

using namespace schuimm;
using namespace schuimm::adventure;

namespace {

void copyTree(const std::string& from, const std::string& to)
{
    REQUIRE(fs::createDirectories(to).has_value());
    auto entries = fs::listDirectory(from);
    REQUIRE(entries.has_value());
    for (const fs::DirectoryEntry& entry : *entries) {
        const std::string source = path::join(from, entry.name);
        const std::string target = path::join(to, entry.name);
        if (entry.type == fs::FileType::Directory) {
            copyTree(source, target);
        } else if (entry.type == fs::FileType::Regular) {
            auto bytes = fs::readFile(source);
            REQUIRE(bytes.has_value());
            REQUIRE(fs::writeFile(target, *bytes).has_value());
        }
    }
}

const AssetPath demoGame = test::assetPath("ActorDemo.game.json");

// A copy of the ActorDemo game with its program built, as schuimmc --game does.
struct DemoCopy {
    std::string root;
    std::unique_ptr<AssetLocator> locator;

    explicit DemoCopy(std::string_view name)
        : root(test::makeScratchDirectory(name))
    {
        copyTree(SCHUIMM_ACTOR_DEMO_ASSET_DIR, root);
        locator = std::make_unique<AssetLocator>(AssetLocator::create(root).value());
        build();
    }

    void build() const
    {
        auto built = compileGame(*locator, demoGame);
        REQUIRE(built.has_value());
        REQUIRE((*built)->result.success);
        auto bytes = script::writeBytecode((*built)->result.module);
        REQUIRE(bytes.has_value());
        write("Scripts/ActorDemo.schb", *bytes);
    }

    [[nodiscard]] std::vector<std::byte> read(std::string_view path) const
    {
        auto bytes = fs::readFile(path::join(root, path));
        REQUIRE(bytes.has_value());
        return std::move(*bytes);
    }
    void write(std::string_view path, std::span<const std::byte> bytes) const
    {
        REQUIRE(fs::writeFile(path::join(root, path), bytes).has_value());
    }
    void append(std::string_view path, std::string_view text) const
    {
        std::vector<std::byte> bytes = read(path);
        for (const char c : text) bytes.push_back(static_cast<std::byte>(c));
        write(path, bytes);
    }

    [[nodiscard]] GameManifest manifest() const
    {
        auto manifest = buildGameManifest(*locator, demoGame);
        if (!manifest) std::fprintf(stderr, "%s\n", describe(manifest.error()).c_str());
        REQUIRE(manifest.has_value());
        return std::move(*manifest);
    }
};

const ManifestEntry* find(const GameManifest& manifest, std::string_view path)
{
    const auto it = std::find_if(manifest.entries.begin(), manifest.entries.end(),
                                 [&](const ManifestEntry& entry) { return entry.path.view() == path; });
    return it == manifest.entries.end() ? nullptr : &*it;
}

bool sameEntries(const GameManifest& a, const GameManifest& b)
{
    if (a.entries.size() != b.entries.size()) return false;
    for (std::size_t i = 0; i < a.entries.size(); ++i) {
        if (a.entries[i].path != b.entries[i].path || a.entries[i].role != b.entries[i].role ||
            a.entries[i].digest != b.entries[i].digest) {
            return false;
        }
    }
    return true;
}

} // namespace

SCHUIMM_TEST(Manifest_ListsEveryReferencedFileOnceInPathOrder)
{
    const DemoCopy demo("manifest-list");
    const GameManifest manifest = demo.manifest();
    CHECK_EQ(manifest.fingerprints.gameId, std::string("actor_demo"));
    for (std::size_t i = 1; i < manifest.entries.size(); ++i) {
        CHECK(manifest.entries[i - 1].path < manifest.entries[i].path); // Sorted, no duplicates.
    }
    const auto role = [&](std::string_view path) -> std::optional<ManifestRole> {
        const ManifestEntry* entry = find(manifest, path);
        return entry != nullptr ? std::optional(entry->role) : std::nullopt;
    };
    CHECK(role("ActorDemo.game.json") == ManifestRole::Resource);
    CHECK(role("Scripts/ActorDemo.schb") == ManifestRole::Program);
    CHECK(role("Interface/cursor-default.png") == ManifestRole::Media);
    std::size_t rooms = 0, animations = 0, audio = 0, fonts = 0, images = 0;
    for (const ManifestEntry& entry : manifest.entries) {
        const std::string_view path = entry.path.view();
        CHECK(entry.path.extension() != ".sch"); // Sources are not content.
        if (path.ends_with(".room.json")) ++rooms;
        if (path.ends_with(".anim.json")) ++animations;
        if (path.ends_with(".ogg") || path.ends_with(".wav")) ++audio;
        if (path.ends_with(".ttf") || path.ends_with(".otf")) ++fonts;
        if (path.ends_with(".png")) ++images;
        const bool json = path.ends_with(".json");
        CHECK(entry.role == (json ? ManifestRole::Resource
                                  : path.ends_with(".schb") ? ManifestRole::Program : ManifestRole::Media));
    }
    CHECK(rooms >= 2);
    CHECK(animations >= 1);
    CHECK(audio >= 1);
    CHECK(fonts >= 1);
    CHECK(images >= 1);
}

SCHUIMM_TEST(Manifest_DependsOnTheContentNotTheLocation)
{
    const DemoCopy first("manifest-first");
    const DemoCopy second("manifest-second");
    const GameManifest a = first.manifest();
    const GameManifest b = second.manifest();
    CHECK(sameEntries(a, b));
    CHECK(a.fingerprints.program == b.fingerprints.program);
    CHECK(a.fingerprints.resources == b.fingerprints.resources);
    CHECK(a.fingerprints.media == b.fingerprints.media);
    CHECK(a.fingerprints.resources != a.fingerprints.media);
}

SCHUIMM_TEST(Manifest_EachComponentChangesOnlyWithItsOwnContent)
{
    const DemoCopy demo("manifest-components");
    const ContentFingerprints before = demo.manifest().fingerprints;
    const auto now = [&] { return demo.manifest().fingerprints; };

    // The compiler version in the header is informational: the program fingerprint ignores it
    // (the CRC is not part of it either).
    std::vector<std::byte> program = demo.read("Scripts/ActorDemo.schb");
    program[12] = static_cast<std::byte>(static_cast<unsigned>(program[12]) ^ 0xFFu);
    program[28] = static_cast<std::byte>(static_cast<unsigned>(program[28]) ^ 0xFFu);
    demo.write("Scripts/ActorDemo.schb", program);
    CHECK(now().program == before.program);

    // A script source that changes nothing until it is compiled changes nothing.
    demo.append("Scripts/Game.sch", "\nfunc snapshot_test_marker():\n\tprint(\"marker\")\n");
    CHECK(now().program == before.program);
    demo.build();
    const ContentFingerprints rebuilt = now();
    CHECK(rebuilt.program != before.program);
    CHECK(rebuilt.resources == before.resources);
    CHECK(rebuilt.media == before.media);

    // Raw bytes count: even whitespace in a resource is a change, of the resources only.
    demo.append("ActorDemo.game.json", "\n");
    const ContentFingerprints edited = now();
    CHECK(edited.resources != rebuilt.resources);
    CHECK(edited.program == rebuilt.program);
    CHECK(edited.media == rebuilt.media);

    // A media file (bytes after a PNG's end still decode).
    demo.append("Interface/cursor-default.png", "x");
    const ContentFingerprints media = now();
    CHECK(media.media != edited.media);
    CHECK(media.resources == edited.resources);
    CHECK(media.program == edited.program);
}

SCHUIMM_TEST(Manifest_FilesTheGameDoesNotReferenceAreIgnored)
{
    const DemoCopy demo("manifest-unreferenced");
    const GameManifest before = demo.manifest();
    REQUIRE(fs::writeFile(path::join(demo.root, "Notes.txt"), std::as_bytes(std::span("notes", 5))).has_value());
    REQUIRE(fs::writeFile(path::join(demo.root, "Rooms/unused.png"), std::as_bytes(std::span("png", 3))).has_value());
    CHECK(sameEntries(before, demo.manifest()));
}

SCHUIMM_TEST(Manifest_AMissingReferencedFileFails)
{
    const DemoCopy demo("manifest-missing");
    REQUIRE(fs::remove(path::join(demo.root, "Interface/cursor-default.png")).has_value());
    CHECK(!buildGameManifest(*demo.locator, demoGame).has_value());
}

SCHUIMM_TEST(Compatibility_EveryComponentMustMatch)
{
    const auto implementation = [](script::NativeContext&, std::span<const script::Value>) {
        return script::NativeResult::returnValue();
    };
    script::NativeRegistry natives;
    REQUIRE(natives.add({"probe", {script::ScriptType::Int}, script::ScriptType::None, implementation}).has_value());
    ContentFingerprints content;
    content.gameId = "actor_demo";
    content.program = Sha256::of("program");
    content.resources = Sha256::of("resources");
    content.media = Sha256::of("media");
    const SnapshotCompatibility current = currentCompatibility(content, natives);
    CHECK(checkCompatibility(current, current).has_value());
    CHECK(current.schemaVersion == snapshotSchemaVersion);
    CHECK(current.engineVersion == engineCompatibilityVersion);

    const auto rejects = [&](SnapshotCompatibility snapshot, std::string_view component) {
        const Status status = checkCompatibility(current, snapshot);
        if (status) return false;
        if (status.error().code != ErrorCode::Incompatible) return false;
        if (status.error().message.find(component) == std::string::npos) {
            std::fprintf(stderr, "%s\n", status.error().message.c_str());
            return false;
        }
        return true;
    };
    SnapshotCompatibility other = current;
    other.gameId = "another_game";
    CHECK(rejects(other, "game (snapshot of 'another_game', running 'actor_demo')"));
    other = current;
    other.schemaVersion += 1;
    CHECK(rejects(other, "snapshot schema"));
    other = current;
    other.engineVersion += 1;
    CHECK(rejects(other, "engine compatibility version"));
    other = current;
    other.program = Sha256::of("other program");
    CHECK(rejects(other, "compiled program"));
    other = current;
    other.resources = Sha256::of("other resources");
    CHECK(rejects(other, "authored resources"));
    other = current;
    other.media = Sha256::of("other media");
    other.program = Sha256::of("other program");
    CHECK(rejects(other, "differs: compiled program, media assets"));

    // Another native API (an added or changed function) is another engine.
    script::NativeRegistry extended;
    REQUIRE(extended.add({"probe", {script::ScriptType::Int}, script::ScriptType::None, implementation}).has_value());
    REQUIRE(extended.add({"extra", {}, script::ScriptType::None, implementation}).has_value());
    CHECK(rejects(currentCompatibility(content, extended), "native API"));
}

// --- the world (Snapshots.md, "World state") -----------------------------------------------------

namespace {

std::span<const std::byte> bytesOf(std::string_view text) { return std::as_bytes(std::span(text.data(), text.size())); }

AssetPath asset(std::string_view text) { return AssetPath::parse(text).value(); }

// A 0.5 s mono WAV at 8000 Hz.
std::vector<std::byte> halfSecondWav()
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
    const std::uint32_t frames = 4000;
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

// Renders a device's output by hand (no real audio thread).
class ManualAudioBackend final : public AudioBackend {
public:
    Status start(RenderCallback callback, void* user) override
    {
        callback_ = callback;
        user_ = user;
        return {};
    }
    void stop() override { callback_ = nullptr; }
    int sampleRate() const override { return 8000; }
    std::string backendName() const override { return "Manual"; }
    std::string deviceName() const override { return "test"; }
    void render(std::uint32_t frames)
    {
        std::vector<float> out(frames * 2);
        if (callback_ != nullptr) callback_(user_, out.data(), frames);
    }

private:
    RenderCallback callback_ = nullptr;
    void* user_ = nullptr;
};

// A game with two rooms, actors with behaviours, static, animated and text objects, persistent
// and loadable interfaces, items, a cursor and a font. Every lifecycle handler prints, so a
// restore that ran one would show.
struct WorldGame {
    std::string root = test::makeScratchDirectory("snapshot-world");
    Logger logger{LogLevel::Off};
    script::ScriptHost host{logger};
    std::unique_ptr<AssetLocator> locator;
    std::optional<AdventureNatives> natives;
    std::unique_ptr<GameSession> session;
    std::vector<std::string> output;
    std::vector<script::ScriptError> errors;

    explicit WorldGame(AudioDevice* device = nullptr)
    {
        write("Audio/door.wav", halfSecondWav());
        for (const auto& [name, file] : {std::pair{"Audio/theme.ogg", "tone_stereo_22050_quarter.ogg"},
                                         std::pair{"Audio/tune.ogg", "tone_stereo_44100_2s.ogg"}}) {
            auto bytes = fs::readFile(path::join(SCHUIMM_TEST_ASSET_DIR, concat("Audio/", file)));
            REQUIRE(bytes.has_value());
            write(name, *bytes);
        }
        auto font = fs::readFile(path::join(SCHUIMM_DEMO_ASSET_DIR, "Fonts/NotoSans-Regular.ttf"));
        REQUIRE(font.has_value());
        write("Fonts/Noto.ttf", *font);
        write("Art/sheet.png", test::opaquePng(64, 64));
        write("Art/cook.anim.json", R"({ "version": 1, "clips": {
  "idle": { "loop": true, "frames": [ { "image": "Art/sheet.png", "source": [0, 0, 16, 32], "pivot": [8, 32], "duration": 30 } ] },
  "walk": { "loop": true, "frames": [ { "image": "Art/sheet.png", "source": [16, 0, 16, 32], "pivot": [8, 32], "duration": 6 } ] },
  "wave": { "loop": false, "frames": [ { "image": "Art/sheet.png", "source": [0, 0, 16, 32], "pivot": [8, 32], "duration": 9 },
                                      { "image": "Art/sheet.png", "source": [16, 0, 16, 32], "pivot": [8, 32], "duration": 9 } ] } } })");
        write("Art/fan.anim.json", R"({ "version": 1, "clips": {
  "spin": { "loop": true, "frames": [ { "image": "Art/sheet.png", "source": [0, 0, 16, 16], "pivot": [8, 16], "duration": 6 },
                                     { "image": "Art/sheet.png", "source": [16, 0, 32, 16], "pivot": [4, 16], "duration": 6 } ] } } })");
        write("Actors/Cook.actor.json", R"({ "version": 1, "id": "cook", "script": "Actors/Cook.sch",
  "animation_resources": { "main": "Art/cook.anim.json" },
  "animations": { "idle": { "any": { "resource": "main", "clip": "idle" } },
                  "walk": { "any": { "resource": "main", "clip": "walk" } },
                  "wave": { "any": { "resource": "main", "clip": "wave" } } },
  "default_animation": "idle", "default_facing": "south", "perspective_scale": false,
  "movement": { "speed": 100, "walk_animation": "walk", "idle_animation": "idle", "perspective_speed": false } })");
        write("Actors/Cook.sch", R"(actor:
	var greetings: int = 0

	func greet():
		greetings += 1
		print("greeting " + str(greetings))
		wait(0.25)
		print("greeted " + str(greetings))
)");
        write("Rooms/Kitchen.room.json", R"({ "version": 1, "id": "kitchen", "size": { "width": 800, "height": 600 },
  "script": "Rooms/Kitchen.sch",
  "navigation": { "walkable_areas": [ { "id": "floor", "points": [[0, 0], [800, 0], [800, 600], [0, 600]] } ] },
  "objects": [
    { "id": "mug", "position": [50, 50], "sprite": "Art/sheet.png" },
    { "id": "fan", "position": [200, 100], "interaction": {"offset": [0, 40], "direction": "north"}, "animation_resources": { "main": "Art/fan.anim.json" },
      "animations": { "spin": { "resource": "main", "clip": "spin" } }, "default_animation": "spin" },
    { "id": "label", "position": [100, 200], "text": { "value": "Hello", "font": "ui" } } ],
  "actors": [ { "id": "cook", "actor": "Actors/Cook.actor.json", "position": [100, 100] },
              { "id": "cook_2", "actor": "Actors/Cook.actor.json", "position": [300, 200] } ] })");
        write("Rooms/Kitchen.sch", R"(room:
	var visits: int = 0

	func init():
		handlers += 1
		print("kitchen init")

	func ready():
		handlers += 1
		visits += 1
		print("kitchen ready")
		spawn kitchen_clock()
		wait(0.15)
		print("kitchen settled")

	func exit():
		handlers += 1
		print("kitchen exit")

object fan:
	func inspect(times: int):
		wait(0.2)
		print("inspected " + str(times))

	func shoo():
		walk_to(get_actor("cook"), vec2(100, 150))
		print("shooed")

object mug:
	var looks: int = 0

	func look_at():
		looks += 1
		wait(0.35)
		print("looked " + str(looks))
)");
        write("Rooms/Garden.room.json", R"({ "version": 1, "id": "garden", "size": { "width": 400, "height": 300 },
  "script": "Rooms/Garden.sch",
  "actors": [ { "id": "cook", "actor": "Actors/Cook.actor.json", "position": [50, 50] } ] })");
        write("Rooms/Garden.sch", R"(room:
	func init():
		handlers += 1
		print("garden init")

	func ready():
		handlers += 1
		print("garden ready")

	func exit():
		handlers += 1
		print("garden exit")
)");
        write("UI/Hud.interface.json", R"({"version":1,"persistent":true,"id":"hud","visible":true,"script":"UI/Hud.sch",
  "objects":[{"id":"button","position":[1,1],"sprite":"Art/sheet.png"}]})");
        write("UI/Hud.sch", R"(interface:
	var opened: int = 0

	func init():
		handlers += 1
		opened += 1
		print("hud init")

object button:
	var presses: int = 0

	func press():
		presses += 1
		wait(0.45)
		print("pressed " + str(presses))
)");
        write("UI/Panel.interface.json", R"({"version":1,"persistent":true,"id":"panel","visible":true,"script":"UI/Panel.sch",
  "objects":[]})");
        write("UI/Panel.sch", "interface:\n\tfunc init():\n\t\thandlers += 1\n\t\tprint(\"panel init\")\n\n"
                              "\tfunc exit():\n\t\thandlers += 1\n\t\tprint(\"panel exit\")\n");
        write("UI/Note.interface.json", R"({"version":1,"id":"note","visible":true,"script":"UI/Note.sch",
  "objects":[{"id":"line","position":[2,2],"text":{"value":"Note","font":"ui"}}]})");
        write("UI/Note.sch", "interface:\n\tfunc init():\n\t\thandlers += 1\n\t\tprint(\"note init\")\n");
        write("Items/Key.item.json", R"({"version":1,"id":"key","sprite":"Art/sheet.png"})");
        write("Items/Coin.item.json", R"({"version":1,"id":"coin","sprite":"Art/sheet.png"})");
        write("Scripts/Global.sch", R"(var handlers: int = 0
var ticks: int = 0
var room_ticks: int = 0
var old_cook: actor
var old_cook_copy: actor
var cook_ref: actor
var note_ref: interface
var picture: image
var words: array[string] = ["a", "b"]

func start_game():
	handlers += 1
	print("start_game")
	change_room(garden, Transition.IMMEDIATE)
	old_cook = get_actor("cook")
	old_cook_copy = old_cook
	change_room(kitchen, Transition.IMMEDIATE)
	spawn ticker()

func ticker():
	while True:
		wait(0.1)
		ticks += 1

func kitchen_clock():
	while True:
		wait(0.3)
		room_ticks += 1

func mutate(shown: image):
	picture = shown
	var chef: actor = get_actor("cook")
	cook_ref = chef
	set_position(chef, vec2(120, 140))
	set_direction(chef, Direction.WEST)
	set_scale(chef, 1.5)
	set_walk_speed(chef, 80.0)
	set_name(chef, "Chef")
	set_pauseable(chef, False)
	set_visible(get_actor("cook_2"), False)
	pause_animation(get_object("fan"))
	set_position(get_object("mug"), vec2(60, 70))
	set_interactive(get_object("mug"), False)
	set_image(get_object("mug"), shown, vec2(8, 4))
	set_text(get_object("label"), "Saved")
	set_text_max_width(get_object("label"), 90.0)
	set_pauseable(get_current_room(), False)
	add_inventory(get_item("coin"))
	add_inventory(get_item("key"))
	set_name(get_item("key"), "Brass key")
	set_interface(get_item("key"), get_interface("hud"))
	set_cursor(get_item("coin"))
	set_cursor_visible(False)
	set_camera_zoom(2.0)
	set_camera_position(vec2(300, 220))
	set_speech_color(chef, "#80FF80")
	set_narration_position(vec2(10, 20), SpeechSpace.SCREEN)
	note_ref = load_interface("note")
	set_position(note_ref, vec2(5, 6))
	set_layer(note_ref, 3)
	set_pauseable(get_interface("hud"), False)
	unload_interface(get_interface("panel"))
	append(words, "c")

func report():
	print("old cook valid " + str(is_valid(old_cook)) + " same " + str(old_cook == old_cook_copy))
	print("cook " + str(cook_ref == get_actor("cook")) + " " + get_name(cook_ref))
	print("note " + str(note_ref == get_interface("note")) + " panel " + str(is_valid(get_interface("panel"))))
	print("rooms " + str(get_current_room() == kitchen) + " " + str(get_previous_room() == garden))
	print("inventory " + str(get_inventory_count()) + " " + get_name(get_inventory_item(1)))
	print("cursor " + str(get_cursor_item() == get_item("coin")) + " " + str(is_cursor_visible()))
	print("picture " + str(get_image_width(picture)) + " words " + str(len(words)))
	print("paused " + str(is_game_paused()) + " cook pauseable " + str(is_pauseable(cook_ref)))

func act():
	var chef: actor = get_actor("cook")
	spawn chatter()
	spawn narrate()
	spawn wave()
	spawn dim()
	spawn interrupt()
	walk_to(chef, vec2(300, 140))
	print("walked")
	print(get_position(chef))
	print("interacted " + str(interact(chef, get_object("fan"), "inspect", 2)))

func chatter():
	say(get_actor("cook_2"), "Hello there", 0.6)
	print("chatted")
	walk_to_entity(get_actor("cook_2"), get_object("fan"))
	print("approached")
	print(get_position(get_actor("cook_2")))

func interrupt():
	wait(0.25)
	say("Another line without a speaker.", 0.2)
	print("interrupted")

func narrate():
	say("A line without a speaker.", 0.4)
	print("narrated")

func wave():
	wait(play_animation(get_actor("cook_2"), "wave"))
	print("waved")

func dim():
	fade_out(get_interface("hud"), 0.5)
	print("hud hidden")
	fade_out(0.3)
	print("room dark")
	fade_in(0.3)
	print("room light")

func leave():
	change_room(garden, Transition.IMMEDIATE)

func again():
	restart_game()

func leave_game():
	quit_game()

func thumbnail():
	picture = capture_thumbnail()

func hold_still():
	pause_game()

func stroll(to: vec2):
	walk_to(get_actor("cook_2"), to)
	print("strolled")
	print(get_position(get_actor("cook_2")))

func peek():
	print("peeked " + str(interact(get_actor("cook"), get_object("fan"), "shoo")))

func show_hud():
	fade_in(get_interface("hud"), 0.5)
	print("hud shown")

func hide_hud():
	fade_out(get_interface("hud"), 0.5)
	print("hud gone")

func darken(seconds: float):
	fade_out(seconds)
	print("darkened")

func change_minds():
	fade_out(get_interface("hud"), 0.0)
	spawn stroll(vec2(300, 140))
	spawn stroll(vec2(150, 300))
	spawn show_hud()
	spawn hide_hud()
	spawn darken(0.3)
	spawn darken(0.5)
	spawn peek()

var effect: sound
var knock: sound

var hum: sound

func listen():
	wait(hum)
	print("hum over")

func noise():
	effect = play_sound("door", True)
	hum = play_sound("tune")
	spawn listen()
	set_volume(effect, 0.5)
	play_music("tune", 0.4)
	knock = play_sound("door")
	wait(knock)
	print("knocked " + str(is_playing(effect)))
	stop_sound(hum)
	pause_sound(effect)
	play_music("theme", 0.3)
	wait(0.6)
	resume_sound(effect)
	say("Shh.", "door")
	print("hushed")
	stop_sound(effect)
	stop_music(0.2)
	wait(0.3)
	print("quiet")
)");
        write("Game.game.json", R"({ "version": 1, "id": "world_game", "program": "Scripts/Game.schb",
  "global_scripts": ["Scripts/Global.sch"],
  "rooms": ["Rooms/Kitchen.room.json", "Rooms/Garden.room.json"],
  "interfaces": ["UI/Hud.interface.json", "UI/Panel.interface.json", "UI/Note.interface.json"],
  "items": ["Items/Key.item.json", "Items/Coin.item.json"],
  "cursors": [{"id": "look", "image": "Art/sheet.png", "hotspot": [0, 0]}],
  "fonts": [{"id": "ui", "file": "Fonts/Noto.ttf", "size": 20}],
  "audio": [{"id": "door", "file": "Audio/door.wav"}, {"id": "theme", "file": "Audio/theme.ogg"},
            {"id": "tune", "file": "Audio/tune.ogg"}] })");
        locator = std::make_unique<AssetLocator>(AssetLocator::create(root).value());
        auto built = compileGame(*locator, asset("Game.game.json"));
        REQUIRE(built.has_value());
        if (!(*built)->result.success) std::fprintf(stderr, "%s", script::formatDiagnostics((*built)->result).c_str());
        REQUIRE((*built)->result.success);
        auto bytes = script::writeBytecode((*built)->result.module);
        REQUIRE(bytes.has_value());
        write("Scripts/Game.schb", *bytes);
        host.setOutputCallback([this](std::string_view, std::string_view text) { output.emplace_back(text); });
        host.setEventCallback([this](const script::CoroutineEvent& event) {
            if (event.kind == script::CoroutineEvent::Kind::Failed && event.error != nullptr) errors.push_back(*event.error);
        });
        auto bound = AdventureNatives::bind(host.natives());
        REQUIRE(bound.has_value());
        natives = std::move(*bound);
        auto created = GameSession::create({.host = &host, .natives = &*natives, .assets = locator.get(),
                                            .game = asset("Game.game.json"),
                                            .audio = device,
                                            .presentation = {.virtualResolution = {640, 360}}});
        if (!created) std::fprintf(stderr, "%s\n", created.error().message.c_str());
        REQUIRE(created.has_value());
        session = std::move(*created);
        frames(4, 0.0);
    }
    ~WorldGame()
    {
        session.reset();
        host.stopAll();
    }

    void write(std::string_view path, std::string_view text) const { write(path, bytesOf(text)); }
    void write(std::string_view path, std::span<const std::byte> bytes) const
    {
        const std::string file = path::join(root, path);
        REQUIRE(fs::createDirectories(path::parent(file)).has_value());
        REQUIRE(fs::writeFile(file, bytes).has_value());
    }
    AdventureRuntime& runtime() { return session->runtime(); }
    void frames(int count = 1, double dt = 0.1)
    {
        for (int i = 0; i < count; ++i) {
            session->update(dt);
            host.update(dt);
        }
    }
    void call(std::string_view function, std::vector<script::Value> arguments = {})
    {
        auto started = runtime().start(function, std::move(arguments));
        if (!started) std::fprintf(stderr, "%s\n", started.error().message.c_str());
        REQUIRE(started.has_value());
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
    [[nodiscard]] std::int64_t global(std::string_view name) const
    {
        return session->runtime().globals()->find(name)->asInt();
    }

    // The game into the state the tests capture: changed entities and presentation, and
    // coroutines suspended in the session, the room, an actor, an object and an interface.
    void prepare()
    {
        auto image = Image::create({3, 2});
        REQUIRE(image.has_value());
        call("mutate", {script::Value::fromImage(std::make_shared<const Image>(std::move(*image)))});
        frames(3, 0.1);
        REQUIRE(runtime().dispatchActor("cook", "greet").has_value());
        REQUIRE(runtime().dispatchObject("mug", "look_at").has_value());
        InterfaceScene* hud = runtime().interfaceScene("hud");
        REQUIRE(hud != nullptr);
        REQUIRE(hud->dispatch(hud->object("button"), "press").has_value());
        frames(1, 0.1);
    }
};

std::string describeObject(const room::RoomObject& object)
{
    std::string text = concat("  object ", object.id(), " '", object.name(), "' ", object.position().x, ",", object.position().y,
                              " visible ", object.visible(), " interactive ", object.interactive(), " pauseable ",
                              object.pauseable() ? (*object.pauseable() ? 1 : 0) : -1, " animation ", object.animation(),
                              " status ", static_cast<int>(object.player().status()), " elapsed ", object.player().state().elapsed);
    if (object.text()) text += concat(" text '", object.text()->value, "' width ", object.text()->maxWidth);
    if (const auto* image = object.imageOverride()) {
        text += concat(" image ", image->image->size().width, "x", image->image->size().height, " at ", image->size.x, ",", image->size.y);
    }
    return text + "\n";
}

std::string describeBehaviour(const std::shared_ptr<script::BehaviourInstance>& instance, std::string_view variable)
{
    if (!instance) return " -";
    const script::Value* value = instance->find(variable);
    return value != nullptr ? concat(" ", variable, "=", value->asInt()) : std::string(" ?");
}

// Everything a player could tell apart, by authored ids (handles differ after a restore).
std::string describe(WorldGame& w)
{
    AdventureRuntime& runtime = w.runtime();
    AdventureContext& context = runtime.context();
    const auto roomId = [&](script::ObjectRef handle) -> std::string {
        const auto* room = context.findRoom(handle);
        return room != nullptr ? room->id : "-";
    };
    std::string text = concat("rooms ", roomId(context.currentRoom()), " from ", roomId(context.previousRoom()), "\n");
    if (room::RoomInstance* room = runtime.activeRoom()) {
        text += concat("room ", room->resource().id, " pauseable ", room->pauseable(), describeBehaviour(room->roomScript(), "visits"), "\n");
        for (const room::ActorInstance& actor : room->actors()) {
            text += concat("  actor ", actor.id(), " '", actor.name(), "' ", actor.position().x, ",", actor.position().y, " facing ",
                           static_cast<int>(actor.facing()), " visible ", actor.visible(), " pauseable ", actor.pauseable(), " scale ",
                           actor.baseScale(), " speed ", actor.walkSpeed(), " animation ", actor.animation(), " elapsed ",
                           actor.player().state().elapsed, describeBehaviour(room->actorScript(actor.id()), "greetings"), "\n");
        }
        for (const room::RoomObject& object : room->objects()) {
            text += describeObject(object);
            text += describeBehaviour(room->objectScript(object.id()), "looks") + "\n";
        }
    }
    for (const char* id : {"hud", "panel", "note"}) {
        InterfaceScene* scene = runtime.interfaceScene(id);
        if (scene == nullptr) continue;
        text += concat("interface ", id, " ", scene->position().x, ",", scene->position().y, " layer ", scene->layer(), " visible ", scene->visible(), " pauseable ",
                       scene->pauseable(), " opacity ", scene->opacity(), " lifecycle ", static_cast<int>(scene->lifecycle()),
                       describeBehaviour(scene->script(), "opened"), "\n");
        for (const room::RoomObject& object : scene->objects()) {
            text += describeObject(object);
            text += describeBehaviour(scene->behaviour(&object), "presses") + "\n";
        }
    }
    Inventory& inventory = runtime.inventory();
    for (const ItemInstance& item : inventory.items()) {
        const InterfaceScene* scene = nullptr;
        for (const char* id : {"hud", "panel", "note"}) {
            if (InterfaceScene* candidate = runtime.interfaceScene(id); candidate != nullptr && candidate->handle() == item.scene) scene = candidate;
        }
        text += concat("item ", item.resource->id, " '", item.name, "' visible ", item.visible, " pauseable ", item.pauseable,
                       " scene ", scene != nullptr ? scene->id() : std::string("-"), "\n");
    }
    text += "inventory";
    for (const script::ObjectRef handle : inventory.contents()) text += concat(" ", inventory.find(handle)->resource->id);
    text += concat(" changed ", inventory.changePending(), "\n");
    if (const Camera2D* camera = context.camera()) {
        text += concat("camera ", camera->position().x, ",", camera->position().y, " zoom ", camera->zoom(), "\n");
    }
    const ItemInstance* cursorItem = inventory.find(context.cursorItem());
    text += concat("cursor item ", cursorItem != nullptr ? cursorItem->resource->id : std::string("-"), "\n");
    text += concat("fade ", context.roomFade().amount, " paused ", context.isGamePaused(), "\n");
    text += concat("operations walks ", context.pendingWalks(), " playbacks ", context.pendingPlaybacks(), " speech ",
                   context.speechLineCount(), " undelivered ", context.undelivered(), "\n");
    for (const auto& view : context.speechViews()) text += concat("  says '", view.text, "'\n");
    if (room::RoomInstance* room = runtime.activeRoom()) {
        for (const room::ActorInstance& actor : room->actors()) {
            text += concat("  movement ", actor.id(), " ", room::movementStatusName(actor.movementStatus()), " waypoint ",
                           actor.movement().nextWaypoint, " travelled ", actor.movement().travelled, "\n");
        }
    }
    for (const GameAudio::Saved& sound : runtime.audio().capture()) {
        text += concat("  sound ", sound.recording, " at ", sound.position, " volume ", sound.volume, " paused ", sound.paused,
                       " ended ", sound.ended, " heard ", runtime.audio().isAudible(sound.handle), "\n");
    }
    const MusicPlayer::Saved music = runtime.music().capture();
    text += concat("music '", music.track, "' paused ", music.paused);
    for (const auto& voice : music.voices) {
        if (voice.active) text += concat(" [", voice.track, " ", voice.gain, " -> ", voice.target, "]");
    }
    text += "\n";
    text += concat("globals ticks ", w.global("ticks"), " room ", w.global("room_ticks"), " handlers ", w.global("handlers"), "\n");
    text += concat("coroutines ", w.host.activeCount(), " session ", runtime.sessionCoroutineCount(), "\n");
    return text;
}

} // namespace

SCHUIMM_TEST(World_ARestoredSessionContinuesWhereItWasCaptured)
{
    WorldGame w;
    CHECK_EQ(w.joined(), std::string("hud init\npanel init\nstart_game\ngarden init\ngarden ready\ngarden exit\nkitchen init\n"
                                     "kitchen ready\n"));
    w.prepare();
    CHECK_EQ(w.joined(), std::string("note init\npanel exit\nkitchen settled\ngreeting 1\n"));
    CHECK(!w.session->snapshotIneligibility().has_value());
    const std::string before = describe(w);
    auto snapshot = w.session->captureSnapshot();
    if (!snapshot) std::fprintf(stderr, "%s\n", snapshot.error().message.c_str());
    REQUIRE(snapshot.has_value());
    // Capturing changes nothing; the game goes on for a while.
    CHECK_EQ(describe(w), before);
    w.frames(8, 0.1);
    const std::string straight = describe(w) + w.joined();
    CHECK(straight.contains("greeted 1") && straight.contains("looked 1") && straight.contains("pressed 1"));

    // Restored: the same world, no lifecycle handler ran, nothing ran yet.
    const Status restored = w.session->restoreSnapshot(*snapshot);
    if (!restored) std::fprintf(stderr, "%s\n", restored.error().message.c_str());
    REQUIRE(restored.has_value());
    CHECK_EQ(describe(w), before);
    CHECK_EQ(w.joined(), std::string());
    CHECK(!w.session->failure().has_value());
    // The same frames give the same game: every coroutine resumes where it was suspended.
    w.frames(8, 0.1);
    CHECK_EQ(describe(w) + w.joined(), straight);

    // Restoring again (the snapshot is unchanged by use), and capturing the restored game gives
    // the same world.
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
    CHECK_EQ(describe(w), before);
    auto again = w.session->captureSnapshot();
    REQUIRE(again.has_value());
    REQUIRE(w.session->restoreSnapshot(*again).has_value());
    CHECK_EQ(describe(w), before);
    w.frames(8, 0.1);
    CHECK_EQ(describe(w) + w.joined(), straight);
}

SCHUIMM_TEST(World_ReferencesKeepTheirIdentity)
{
    WorldGame w;
    w.prepare();
    w.call("hold_still");
    w.frames(1, 0.0);
    (void)w.joined();
    CHECK(w.runtime().context().isGamePaused());
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
    // The pause is transient: a restored game runs. Pauseability is the entities' own state.
    CHECK(!w.runtime().context().isGamePaused());
    w.call("report");
    w.frames(1, 0.0);
    CHECK_EQ(w.joined(), std::string("old cook valid False same True\n"
                                     "cook True Chef\n"
                                     "note True panel False\n"
                                     "rooms True True\n"
                                     "inventory 2 Brass key\n"
                                     "cursor True False\n"
                                     "picture 3 words 3\n"
                                     "paused False cook pauseable False\n"));
    // Authored identifiers resolve to the restored entities.
    InterfaceScene* note = w.runtime().interfaceScene("note");
    REQUIRE(note != nullptr);
    CHECK(note->lifecycle() == InterfaceScene::Lifecycle::Ready);
    CHECK(w.runtime().interfaceScene("panel") == nullptr);
}

SCHUIMM_TEST(World_RejectedSnapshotsChangeNothing)
{
    WorldGame w;
    w.prepare();
    (void)w.joined();
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    const script::ObjectRef kitchen = w.runtime().context().currentRoom();
    const auto rejects = [&](const char* what, ErrorCode code, const std::function<void(SessionSnapshot&)>& corrupt) {
        SessionSnapshot copy = *snapshot;
        corrupt(copy);
        const std::string before = describe(w);
        CHECK(!w.session->validateSnapshot(copy).has_value());
        const Status status = w.session->restoreSnapshot(copy);
        if (status || status.error().code != code) std::fprintf(stderr, "%s: not rejected as expected\n", what);
        CHECK(!status.has_value());
        if (!status) CHECK(status.error().code == code);
        // Nothing changed: the same room instance, the same world, and the game goes on.
        CHECK(w.runtime().context().currentRoom() == kitchen);
        CHECK_EQ(describe(w), before);
        const std::int64_t ticks = w.global("ticks");
        w.frames(1, 0.1);
        CHECK_EQ(w.global("ticks"), ticks + 1);
    };
    rejects("compatibility", ErrorCode::Incompatible, [](SessionSnapshot& s) { s.compatibility.program[0] ^= 1; });
    rejects("room", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.room->id = "garden"; });
    rejects("actors", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.room->actors.pop_back(); });
    rejects("facing", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.room->actors[0].state.facing = static_cast<room::Facing>(99); });
    rejects("animation", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.room->objects[1].state.animation = "missing"; });
    rejects("font", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.room->objects[2].state.text->font = "missing"; });
    rejects("items", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.items.pop_back(); });
    rejects("inventory", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.inventory.push_back(s.world.inventory[0]); });
    rejects("interface", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.interfaces.push_back(s.world.interfaces[0]); });
    rejects("behaviour", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.interfaces[0].behaviour = SnapshotReference::null(script::snapshot::Domain::Behaviour); });
    rejects("camera", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.camera->zoom = std::numeric_limits<float>::quiet_NaN(); });
    rejects("cursor", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.cursor = 7; });
    rejects("owner", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.owners.push_back({OwnerRecord::Kind::Actor, 9}); });
    rejects("globals", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.script.globals.pop_back(); });
    rejects("image", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.room->objects[0].imageSize.x = -1.0f; });
    // A valid snapshot still restores afterwards.
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
}

SCHUIMM_TEST(World_OnlyStableBoundariesCanBeCaptured)
{
    WorldGame w;
    // A thumbnail is captured when the next frame is drawn: until then the game is not at rest.
    w.call("thumbnail");
    w.frames(1, 0.1);
    const auto reason = w.session->snapshotIneligibility();
    REQUIRE(reason.has_value());
    CHECK(reason->contains("thumbnail"));
    const auto snapshot = w.session->captureSnapshot();
    REQUIRE(!snapshot.has_value());
    CHECK(snapshot.error().code == ErrorCode::InvalidState);
    CHECK(snapshot.error().message.contains("ineligible"));
}

// --- operations in progress (Snapshots.md, "Operations") -----------------------------------------

namespace {

// Per frame: the world, the operations and what the scripts printed.
std::vector<std::string> trace(WorldGame& w, int frames)
{
    std::vector<std::string> lines;
    for (int i = 0; i < frames; ++i) {
        w.frames(1, 0.1);
        lines.push_back(describe(w) + w.joined());
    }
    return lines;
}

constexpr int actFrames = 36;

} // namespace

SCHUIMM_TEST(Operations_ARestoredGameContinuesEveryOperationExactly)
{
    std::vector<std::string> straight;
    {
        WorldGame w;
        (void)w.joined();
        w.call("act");
        straight = trace(w, actFrames);
        std::string all;
        for (const std::string& frame : straight) all += frame;
        CHECK(!all.contains("narrated")); // Its line was replaced.
        for (const char* line : {"chatted", "interrupted", "waved", "hud hidden", "room dark", "room light", "walked\nvec2(300.0, 140.0)",
                                 "inspected 2", "interacted True", "approached\nvec2(200.0, 140.0)"}) {
            if (!all.contains(line)) std::fprintf(stderr, "missing: %s\n", line);
            CHECK(all.contains(line));
        }
    }
    // Captured after every few frames and restored at once, the game goes on as if nothing happened.
    struct {
        bool twoWalks = false, playback = false, speech = false, recorded = false, approaching = false, handler = false;
    } seen;
    for (int k = 1; k < actFrames; ++k) {
        WorldGame w;
        (void)w.joined();
        w.call("act");
        (void)trace(w, k);
        auto snapshot = w.session->captureSnapshot();
        if (!snapshot) std::fprintf(stderr, "frame %d: %s\n", k, snapshot.error().message.c_str());
        REQUIRE(snapshot.has_value());
        const OperationsSnapshot& o = snapshot->operations;
        seen.twoWalks |= o.walks.size() == 2;
        seen.playback |= !o.playbacks.empty();
        seen.speech |= o.speech.size() == 2;
        seen.recorded |= !o.recorded.empty();
        seen.approaching |= !o.interactions.empty() && o.interactions[0].handler.isNull() && !o.interactions[0].approach.isNull();
        seen.handler |= !o.interactions.empty() && !o.interactions[0].handler.isNull();
        const Status restored = w.session->restoreSnapshot(*snapshot);
        if (!restored) std::fprintf(stderr, "frame %d: %s\n", k, restored.error().message.c_str());
        REQUIRE(restored.has_value());
        const std::vector<std::string> after = trace(w, actFrames - k);
        for (std::size_t i = 0; i < after.size(); ++i) {
            if (after[i] != straight[static_cast<std::size_t>(k) + i]) {
                std::fprintf(stderr, "captured after frame %d, frame %zu differs:\n--- straight\n%s--- restored\n%s", k,
                             static_cast<std::size_t>(k) + i, straight[static_cast<std::size_t>(k) + i].c_str(), after[i].c_str());
                CHECK(false);
                break;
            }
        }
    }
    // Every kind of operation was in progress at some capture.
    CHECK(seen.twoWalks);
    CHECK(seen.playback);
    CHECK(seen.speech);
    CHECK(seen.recorded);
    CHECK(seen.approaching);
    CHECK(seen.handler);
}

SCHUIMM_TEST(Operations_RestoredOperationsEndWithTheirCallers)
{
    WorldGame w;
    (void)w.joined();
    w.call("act");
    w.frames(3, 0.1);
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    CHECK(!snapshot->operations.walks.empty());
    CHECK(!snapshot->operations.speech.empty());
    CHECK(!snapshot->operations.playbacks.empty());
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
    room::ActorInstance* cook = w.runtime().activeRoom()->actor("cook");
    REQUIRE(cook != nullptr);
    CHECK(cook->isWalking());
    CHECK_EQ(w.runtime().context().speechLineCount(), 2u);
    // The session's coroutines end: their walks stop and their lines go (abandon handlers).
    w.host.cancelOwner(w.runtime().sessionOwner());
    CHECK(!cook->isWalking());
    CHECK_EQ(w.runtime().context().speechLineCount(), 0u);
    w.frames(3, 0.1);
    const std::string text = w.joined();
    CHECK(!text.contains("walked"));
    CHECK(!text.contains("chatted"));
    CHECK(!text.contains("narrated"));
}

SCHUIMM_TEST(Operations_InconsistentOperationsAreRejected)
{
    WorldGame w;
    (void)w.joined();
    w.call("act");
    w.frames(22, 0.1); // The cook approaches the fan.
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    REQUIRE(!snapshot->operations.interactions.empty());
    REQUIRE(snapshot->operations.interactions[0].handler.isNull());
    const std::string before = describe(w);
    const auto rejects = [&](const char* what, const std::function<void(SessionSnapshot&)>& corrupt) {
        SessionSnapshot copy = *snapshot;
        corrupt(copy);
        const Status status = w.session->restoreSnapshot(copy);
        if (status) std::fprintf(stderr, "%s: not rejected\n", what);
        CHECK(!status.has_value());
        if (!status) CHECK(status.error().code == ErrorCode::InvalidData);
        CHECK_EQ(describe(w), before);
    };
    rejects("walk actor", [](SessionSnapshot& s) { s.operations.walks.push_back({}); });
    rejects("arguments", [](SessionSnapshot& s) { s.operations.interactions[0].arguments.clear(); });
    rejects("argument type", [](SessionSnapshot& s) {
        s.operations.interactions[0].arguments[0] = script::snapshot::boolRecord(true);
    });
    rejects("movement", [](SessionSnapshot& s) {
        s.world.room->actors[0].state.movement.path = {Vec2{std::numeric_limits<float>::infinity(), 0.0f}};
    });
    rejects("request", [](SessionSnapshot& s) {
        s.world.room->actors[0].movementRequest = SnapshotReference::null(script::snapshot::Domain::MovementRequest);
    });
    rejects("recorded", [](SessionSnapshot& s) { s.operations.recorded.push_back(s.operations.interactions[0].completion); });
    rejects("speech line", [](SessionSnapshot& s) {
        SpeechLineRecord line;
        line.id = 999;
        line.font = "ui";
        s.operations.speech.push_back(line);
    });
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
}

SCHUIMM_TEST(Operations_LifecycleHandlersAreStillWatchedAfterARestore)
{
    WorldGame w; // The kitchen's ready() waits; start_game() has ended.
    (void)w.joined();
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    CHECK(snapshot->lifecycle.started);
    CHECK(!snapshot->lifecycle.ready.isNull());
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
    w.frames(3, 0.1);
    // ready() goes on where it was (once), and its end is noticed like any other.
    CHECK_EQ(w.joined(), std::string("kitchen settled\n"));
    CHECK(!w.session->failure().has_value());
    // The restored game can still change rooms (the lifecycle runs normally after a restore).
    w.call("leave");
    w.frames(4, 0.0);
    CHECK_EQ(w.joined(), std::string("kitchen exit\ngarden init\ngarden ready\n"));
    // And restart and quit as before.
    w.call("again");
    w.frames(2, 0.0);
    CHECK_EQ(w.session->restarts(), 1u);
}

namespace {

// The first capture after a frame for which `when` holds.
std::optional<SessionSnapshot> captureWhen(WorldGame& w, int frames, const std::function<bool(const SessionSnapshot&)>& when)
{
    for (int k = 0; k < frames; ++k) {
        w.frames(1, 0.1);
        auto snapshot = w.session->captureSnapshot();
        if (snapshot && when(*snapshot)) return std::move(*snapshot);
    }
    return std::nullopt;
}

// A corrupted copy of `snapshot` is rejected as invalid, for `reason` (a part of the message,
// unless null), and the game is unchanged.
void expectRejected(WorldGame& w, const SessionSnapshot& snapshot, const char* what, const char* reason,
                    const std::function<void(SessionSnapshot&)>& corrupt)
{
    SessionSnapshot copy = snapshot;
    corrupt(copy);
    const std::string before = describe(w);
    const Status status = w.session->restoreSnapshot(copy);
    if (status) std::fprintf(stderr, "%s: not rejected\n", what);
    CHECK(!status.has_value());
    if (!status) {
        CHECK(status.error().code == ErrorCode::InvalidData);
        if (reason != nullptr && !status.error().message.contains(reason)) {
            std::fprintf(stderr, "%s: rejected for another reason: %s\n", what, status.error().message.c_str());
            CHECK(false);
        }
    }
    CHECK_EQ(describe(w), before);
}

std::size_t walkOf(const SessionSnapshot& s, const SnapshotReference& token)
{
    for (std::size_t i = 0; i < s.operations.walks.size(); ++i) {
        if (s.operations.walks[i].token == token) return i;
    }
    REQUIRE(false);
    return 0;
}

} // namespace

SCHUIMM_TEST(Operations_EveryPendingOperationHasOneProducer)
{
    using script::snapshot::Domain;
    WorldGame w;
    (void)w.joined();
    w.call("act");
    // The cook walks; two lines are said.
    auto snapshot = captureWhen(w, actFrames, [](const SessionSnapshot& s) {
        return s.operations.walks.size() == 1 && s.operations.speech.size() == 2;
    });
    REQUIRE(snapshot.has_value());
    const SessionSnapshot& s0 = *snapshot;
    expectRejected(w, s0, "walk removed", "nothing resolves", [](SessionSnapshot& s) { s.operations.walks.clear(); });
    expectRejected(w, s0, "line removed", "nothing resolves", [](SessionSnapshot& s) { s.operations.speech.pop_back(); });
    expectRejected(w, s0, "two producers", "two operations", [](SessionSnapshot& s) {
        s.operations.speech[0].token = s.operations.walks[0].token;
    });
    expectRejected(w, s0, "lifecycle", "lifecycle handler", [](SessionSnapshot& s) { s.lifecycle.ready = s.operations.walks[0].token; });
    expectRejected(w, s0, "not awaitable", nullptr, [](SessionSnapshot& s) {
        s.script.tokens[s.operations.walks[0].token.id].awaitable = false;
    });
    expectRejected(w, s0, "orphan", "nothing resolves", [](SessionSnapshot& s) { s.script.tokens.push_back({}); });
    REQUIRE(w.session->restoreSnapshot(s0).has_value());
}

SCHUIMM_TEST(Operations_WalksAndInteractionsBelongToTheirActors)
{
    using script::snapshot::Domain;
    WorldGame w;
    (void)w.joined();
    w.call("act");
    // Both cooks walk: the cook to the fan, cook_2 approaching it.
    auto both = captureWhen(w, actFrames, [](const SessionSnapshot& s) {
        return s.operations.walks.size() == 2 && s.operations.walks[0].request.state == SnapshotReference::State::Live &&
               s.operations.walks[1].request.state == SnapshotReference::State::Live;
    });
    REQUIRE(both.has_value());
    expectRejected(w, *both, "swapped requests", "its actor's walk", [](SessionSnapshot& s) {
        std::swap(s.operations.walks[0].request, s.operations.walks[1].request);
    });
    // The cook approaches the fan to interact.
    auto approaching = captureWhen(w, actFrames, [](const SessionSnapshot& s) {
        return !s.operations.interactions.empty() && !s.operations.interactions[0].approach.isNull();
    });
    REQUIRE(approaching.has_value());
    expectRejected(w, *approaching, "approach without interaction", "approach walk", [](SessionSnapshot& s) {
        s.operations.walks[walkOf(s, s.operations.interactions[0].approach)].playerInteraction = false;
    });
    expectRejected(w, *approaching, "approach of another actor", "its actor's walk", [](SessionSnapshot& s) {
        const SnapshotReference cook = s.operations.interactions[0].actor;
        s.operations.interactions[0].actor = SnapshotReference::live(Domain::Actor, cook.id == 0 ? 1 : 0);
    });
    // The fan's inspect() runs as the interaction's handler.
    auto handling = captureWhen(w, actFrames, [](const SessionSnapshot& s) {
        return !s.operations.interactions.empty() && s.operations.interactions[0].handler.state == SnapshotReference::State::Live;
    });
    REQUIRE(handling.has_value());
    const SnapshotReference handler = handling->operations.interactions[0].handler;
    std::optional<script::snapshot::SnapshotId> other; // Another coroutine (the kitchen clock or the ticker).
    for (std::size_t i = 0; i < handling->script.coroutines.size(); ++i) {
        if (i != handler.id && handling->script.coroutines[i].completion.isNull()) other = static_cast<script::snapshot::SnapshotId>(i);
    }
    REQUIRE(other.has_value());
    expectRejected(w, *handling, "another coroutine", "target's handler", [&](SessionSnapshot& s) {
        s.operations.interactions[0].handler = SnapshotReference::live(Domain::Coroutine, *other);
    });
    // (The script layer already refuses a behaviour function running for another behaviour.)
    expectRejected(w, *handling, "another behaviour", nullptr, [&](SessionSnapshot& s) {
        s.script.coroutines[handler.id].behaviour = s.world.interfaces[0].behaviour;
    });
    expectRejected(w, *handling, "another completion", nullptr, [&](SessionSnapshot& s) {
        std::swap(s.script.coroutines[handler.id].completion, s.script.coroutines[*other].completion);
    });
    expectRejected(w, *handling, "ended handler", "ended handler", [](SessionSnapshot& s) {
        s.script.staleCoroutines = std::max(s.script.staleCoroutines, 1u);
        s.operations.interactions[0].handler = SnapshotReference::stale(Domain::Coroutine, 0);
    });
    REQUIRE(w.session->restoreSnapshot(*handling).has_value());
}

SCHUIMM_TEST(Operations_FadesMustArrive)
{
    WorldGame w;
    (void)w.joined();
    w.call("act");
    // The hud fades out; the room is not faded.
    auto hud = captureWhen(w, actFrames, [](const SessionSnapshot& s) {
        return !s.world.interfaces[0].fadeToken.isNull() && s.world.roomFade.token.isNull();
    });
    REQUIRE(hud.has_value());
    expectRejected(w, *hud, "interface without token", "cannot arrive", [](SessionSnapshot& s) {
        s.world.interfaces[0].fadeToken = SnapshotReference::null(script::snapshot::Domain::Token);
    });
    expectRejected(w, *hud, "interface stopped", "cannot arrive", [](SessionSnapshot& s) { s.world.interfaces[0].fadeRate = 0.0; });
    expectRejected(w, *hud, "interface half way", "fade to 0 or 1", [](SessionSnapshot& s) { s.world.interfaces[0].fadeTarget = 0.5f; });
    expectRejected(w, *hud, "settled room fade with token", "unfinished fade", [](SessionSnapshot& s) {
        s.world.roomFade.token = s.world.interfaces[0].fadeToken;
    });
    // The room fades out.
    auto room = captureWhen(w, actFrames, [](const SessionSnapshot& s) { return !s.world.roomFade.token.isNull(); });
    REQUIRE(room.has_value());
    REQUIRE(room->world.roomFade.amount != room->world.roomFade.target);
    expectRejected(w, *room, "room stopped", "cannot arrive", [](SessionSnapshot& s) { s.world.roomFade.rate = 0.0; });
    expectRejected(w, *room, "room crawling", "cannot arrive", [](SessionSnapshot& s) { s.world.roomFade.rate = 1e-300; });
    expectRejected(w, *room, "room half way", "cannot arrive", [](SessionSnapshot& s) { s.world.roomFade.target = 0.5f; });
    expectRejected(w, *room, "room token dropped", "nothing resolves", [](SessionSnapshot& s) {
        s.world.roomFade.token = SnapshotReference::null(script::snapshot::Domain::Token);
    });
    REQUIRE(w.session->restoreSnapshot(*room).has_value());
}

// Changed minds: a walk replaced by another, an interface fading in told to fade out at opacity 0
// (a pending fade at its target), a room fade replaced (its token recorded, not yet delivered)
// and an interaction whose handler walks its actor on (its arrival request replaced). All of it
// is legitimate.
SCHUIMM_TEST(Operations_ReplacedOperationsRoundTrip)
{
    constexpr int frames = 30;
    std::vector<std::string> straight;
    {
        WorldGame w;
        (void)w.joined();
        w.call("change_minds");
        straight = trace(w, frames);
        std::string all;
        for (const std::string& frame : straight) all += frame;
        for (const char* line : {"strolled\nvec2(150.0, 300.0)", "hud gone", "darkened", "shooed", "peeked True"}) {
            if (!all.contains(line)) std::fprintf(stderr, "missing: %s\n", line);
            CHECK(all.contains(line));
        }
    }
    struct {
        bool staleRequest = false, fadeAtTarget = false, recordedFade = false;
    } seen;
    for (int k = 0; k < frames; ++k) {
        WorldGame w;
        (void)w.joined();
        w.call("change_minds");
        (void)trace(w, k);
        auto snapshot = w.session->captureSnapshot();
        if (!snapshot) std::fprintf(stderr, "frame %d: %s\n", k, snapshot.error().message.c_str());
        REQUIRE(snapshot.has_value());
        for (const InteractionRecord& interaction : snapshot->operations.interactions) {
            seen.staleRequest |= interaction.arrivalRequest.state == SnapshotReference::State::Stale &&
                                 interaction.handler.state == SnapshotReference::State::Live;
        }
        const InterfaceRecord& hud = snapshot->world.interfaces[0];
        seen.fadeAtTarget |= !hud.fadeToken.isNull() && hud.opacity == hud.fadeTarget;
        seen.recordedFade |= !snapshot->operations.recorded.empty() && !snapshot->world.roomFade.token.isNull();
        const Status restored = w.session->restoreSnapshot(*snapshot);
        if (!restored) std::fprintf(stderr, "frame %d: %s\n", k, restored.error().message.c_str());
        REQUIRE(restored.has_value());
        const std::vector<std::string> after = trace(w, frames - k);
        for (std::size_t i = 0; i < after.size(); ++i) {
            if (after[i] != straight[static_cast<std::size_t>(k) + i]) {
                std::fprintf(stderr, "captured after frame %d, frame %zu differs:\n--- straight\n%s--- restored\n%s", k,
                             static_cast<std::size_t>(k) + i, straight[static_cast<std::size_t>(k) + i].c_str(), after[i].c_str());
                CHECK(false);
                break;
            }
        }
    }
    CHECK(seen.staleRequest);
    CHECK(seen.fadeAtTarget);
    CHECK(seen.recordedFade);
}

// --- audio (Snapshots.md, "Audio") -----------------------------------------------------------------

namespace {
constexpr int noiseFrames = 26;
} // namespace

SCHUIMM_TEST(Audio_ARestoredGameContinuesItsSoundsExactly)
{
    std::vector<std::string> straight;
    {
        WorldGame w; // No device: every playback is simulated on the game clock.
        (void)w.joined();
        w.call("noise");
        straight = trace(w, noiseFrames);
        std::string all;
        for (const std::string& frame : straight) all += frame;
        for (const char* line : {"knocked True", "hum over", "hushed", "quiet"}) {
            if (!all.contains(line)) std::fprintf(stderr, "missing: %s\n", line);
            CHECK(all.contains(line));
        }
        CHECK(straight.back().contains("music '' paused 0\n"));
    }
    struct {
        bool crossfade = false, paused = false, ended = false, voice = false, music = false;
    } seen;
    for (int k = 1; k < noiseFrames; ++k) {
        WorldGame w;
        (void)w.joined();
        w.call("noise");
        (void)trace(w, k);
        auto snapshot = w.session->captureSnapshot();
        if (!snapshot) std::fprintf(stderr, "frame %d: %s\n", k, snapshot.error().message.c_str());
        REQUIRE(snapshot.has_value());
        const AudioSnapshot& a = snapshot->audio;
        seen.crossfade |= a.music.voices[0].active && a.music.voices[1].active;
        seen.music |= !a.music.track.empty();
        for (const SoundRecord& sound : a.sounds) {
            seen.paused |= sound.paused;
            seen.ended |= sound.ended && !sound.token.isNull();
        }
        for (const SpeechLineRecord& line : snapshot->operations.speech) seen.voice |= !line.voice.isNull();
        const Status restored = w.session->restoreSnapshot(*snapshot);
        if (!restored) std::fprintf(stderr, "frame %d: %s\n", k, restored.error().message.c_str());
        REQUIRE(restored.has_value());
        const std::vector<std::string> after = trace(w, noiseFrames - k);
        for (std::size_t i = 0; i < after.size(); ++i) {
            if (after[i] != straight[static_cast<std::size_t>(k) + i]) {
                std::fprintf(stderr, "captured after frame %d, frame %zu differs:\n--- straight\n%s--- restored\n%s", k,
                             static_cast<std::size_t>(k) + i, straight[static_cast<std::size_t>(k) + i].c_str(), after[i].c_str());
                CHECK(false);
                break;
            }
        }
    }
    CHECK(seen.crossfade);
    CHECK(seen.music);
    CHECK(seen.paused);
    CHECK(seen.ended);
    CHECK(seen.voice);
}

SCHUIMM_TEST(Audio_AudibleSoundsStartAgainWhereTheyWereHeard)
{
    Logger logger{LogLevel::Off};
    auto backend = std::make_unique<ManualAudioBackend>();
    ManualAudioBackend& manual = *backend;
    auto device = AudioDevice::create(std::move(backend), logger);
    REQUIRE(device.has_value());
    AudioDevice& audio = **device;
    WorldGame w(&audio);
    (void)w.joined();
    w.call("noise");
    w.frames(1, 0.1);
    manual.render(800); // 0.1 s heard of every playback.
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    REQUIRE(snapshot->audio.sounds.size() == std::size_t{4});
    for (const SoundRecord& sound : snapshot->audio.sounds) CHECK_NEAR(sound.position, 0.1, 1e-6);
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
    // New voices, at the positions heard, at their volumes.
    GameAudio& restored = w.runtime().audio();
    const auto sounds = restored.capture();
    REQUIRE(sounds.size() == std::size_t{4});
    for (const GameAudio::Saved& sound : sounds) {
        CHECK(restored.isAudible(sound.handle));
        const auto position = audio.playbackPosition(restored.instance(sound.handle));
        REQUIRE(position.has_value());
        CHECK_NEAR(*position, 0.1, 1e-6);
    }
    CHECK_NEAR(audio.volume(restored.instance(sounds[0].handle)), 0.5, 1e-6);
    CHECK_EQ(w.runtime().music().track(), std::string("tune"));
    // The knock ends when the rest of it has been heard: 0.4 s more, not 0.5 s.
    manual.render(3000);
    w.frames(1, 0.0);
    CHECK_EQ(w.joined(), std::string());
    manual.render(250);
    w.frames(2, 0.0);
    CHECK_EQ(w.joined(), std::string("knocked True\nhum over\n"));
    // A paused playback is restored paused.
    auto paused = w.session->captureSnapshot();
    REQUIRE(paused.has_value());
    CHECK(paused->audio.sounds[0].paused);
    REQUIRE(w.session->restoreSnapshot(*paused).has_value());
    const auto again = w.runtime().audio().capture();
    CHECK(again[0].paused);
    CHECK(audio.state(w.runtime().audio().instance(again[0].handle)) == PlaybackState::Paused);
}

SCHUIMM_TEST(Audio_ASimulatedGameIsHeardWhenRestoredWithADevice)
{
    WorldGame silent;
    (void)silent.joined();
    silent.call("noise");
    silent.frames(3, 0.1);
    auto snapshot = silent.session->captureSnapshot();
    REQUIRE(snapshot.has_value());

    Logger logger{LogLevel::Off};
    auto device = AudioDevice::create(std::make_unique<ManualAudioBackend>(), logger);
    REQUIRE(device.has_value());
    WorldGame heard(device->get());
    (void)heard.joined();
    const Status restored = heard.session->restoreSnapshot(*snapshot);
    if (!restored) std::fprintf(stderr, "%s\n", restored.error().message.c_str());
    REQUIRE(restored.has_value());
    GameAudio& audio = heard.runtime().audio();
    const auto sounds = audio.capture();
    REQUIRE(sounds.size() == snapshot->audio.sounds.size());
    for (std::size_t i = 0; i < sounds.size(); ++i) {
        CHECK(audio.isAudible(sounds[i].handle));
        const auto position = (*device)->playbackPosition(audio.instance(sounds[i].handle));
        REQUIRE(position.has_value());
        CHECK_NEAR(*position, snapshot->audio.sounds[i].position, 1e-3);
    }
}

SCHUIMM_TEST(Audio_InconsistentAudioIsRejected)
{
    WorldGame w;
    (void)w.joined();
    w.call("noise");
    w.frames(8, 0.1); // Crossfading; the effect paused.
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    REQUIRE(snapshot->audio.music.voices[0].active && snapshot->audio.music.voices[1].active);
    const std::string before = describe(w);
    const auto rejects = [&](const char* what, const std::function<void(SessionSnapshot&)>& corrupt) {
        SessionSnapshot copy = *snapshot;
        corrupt(copy);
        const Status status = w.session->restoreSnapshot(copy);
        if (status) std::fprintf(stderr, "%s: not rejected\n", what);
        CHECK(!status.has_value());
        if (!status) CHECK(status.error().code == ErrorCode::InvalidData);
        CHECK_EQ(describe(w), before);
    };
    rejects("position", [](SessionSnapshot& s) { s.audio.sounds[0].position = 0.75; });
    rejects("negative position", [](SessionSnapshot& s) { s.audio.sounds[0].position = -0.1; });
    rejects("recording", [](SessionSnapshot& s) { s.audio.sounds[0].recording = "missing"; });
    rejects("bus", [](SessionSnapshot& s) { s.audio.sounds[0].bus = static_cast<AudioBus>(7); });
    rejects("volume", [](SessionSnapshot& s) { s.audio.sounds[0].volume = std::numeric_limits<float>::quiet_NaN(); });
    rejects("music sound", [](SessionSnapshot& s) {
        s.audio.music.voices[0].sound = SnapshotReference::live(script::snapshot::Domain::Sound, 0);
    });
    rejects("music track", [](SessionSnapshot& s) { s.audio.music.track = "door"; });
    rejects("music gain", [](SessionSnapshot& s) { s.audio.music.voices[1].gain = 2.0f; });
    rejects("sound reference", [](SessionSnapshot& s) {
        s.audio.music.voices[1].sound = SnapshotReference::live(script::snapshot::Domain::Sound, 99);
    });
    // Fades that cannot arrive, and targets that do not fit the voices' roles.
    const MusicRecord& music = snapshot->audio.music;
    const std::size_t in = music.voices[0].track == music.track ? 0 : 1;
    const std::size_t out = 1 - in;
    REQUIRE(music.voices[out].gain > 0.0f);
    REQUIRE(music.voices[out].gain != music.voices[out].target);
    expectRejected(w, *snapshot, "music stopped", "cannot arrive", [&](SessionSnapshot& s) { s.audio.music.voices[out].rate = 0.0; });
    expectRejected(w, *snapshot, "music crawling", "cannot arrive", [&](SessionSnapshot& s) { s.audio.music.voices[out].rate = 1e-12; });
    expectRejected(w, *snapshot, "music half way", "cannot arrive", [&](SessionSnapshot& s) { s.audio.music.voices[out].target = 0.5f; });
    expectRejected(w, *snapshot, "logical fading out", "cannot arrive", [&](SessionSnapshot& s) { s.audio.music.voices[in].target = 0.0f; });
    expectRejected(w, *snapshot, "silent voice kept", "cannot arrive", [&](SessionSnapshot& s) { s.audio.music.voices[out].gain = 0.0f; });
    // A looping sound ends only when stopped: nothing waits for it.
    std::optional<std::size_t> loop;
    for (std::size_t i = 0; i < snapshot->audio.sounds.size(); ++i) {
        if (snapshot->audio.sounds[i].loop && snapshot->audio.sounds[i].owner.state == SnapshotReference::State::Live) loop = i;
    }
    REQUIRE(loop.has_value());
    expectRejected(w, *snapshot, "looping sound waited", "looping sound", [&](SessionSnapshot& s) {
        s.script.tokens.push_back({});
        s.audio.sounds[*loop].token = SnapshotReference::live(script::snapshot::Domain::Token, static_cast<script::snapshot::SnapshotId>(s.script.tokens.size() - 1));
    });
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
    w.frames(30, 0.1);
    CHECK(w.joined().contains("quiet"));
}

// --- the session (Snapshots.md, "The session API", "Playtime") -------------------------------------

SCHUIMM_TEST(Session_UnevenFrameTimesRoundTrip)
{
    // Real frame times leave fractions on every animation clock, static objects' included.
    std::vector<std::string> straight;
    {
        WorldGame w;
        (void)w.joined();
        w.frames(7, 0.0173);
        for (int i = 0; i < 6; ++i) {
            w.frames(1, 0.0291);
            straight.push_back(describe(w) + w.joined());
        }
    }
    WorldGame w;
    (void)w.joined();
    w.frames(7, 0.0173);
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    const Status restored = w.session->restoreSnapshot(*snapshot);
    if (!restored) std::fprintf(stderr, "%s\n", restored.error().message.c_str());
    REQUIRE(restored.has_value());
    for (int i = 0; i < 6; ++i) {
        w.frames(1, 0.0291);
        CHECK_EQ(describe(w) + w.joined(), straight[static_cast<std::size_t>(i)]);
    }
}

SCHUIMM_TEST(Session_PlaytimeCountsTheUnpausedGameAndIsRestored)
{
    WorldGame w;
    (void)w.joined();
    CHECK_EQ(w.session->playtimeNanoseconds(), std::int64_t{0}); // Frames of 0 s so far.
    w.frames(5, 0.1);
    CHECK_EQ(w.session->playtimeNanoseconds(), std::int64_t{500'000'000});
    w.call("hold_still"); // pause_game()
    w.frames(3, 0.1);
    const std::int64_t paused = w.session->playtimeNanoseconds();
    CHECK(paused <= std::int64_t{600'000'000}); // At most the frame in which it paused.
    w.frames(3, 0.1);
    CHECK_EQ(w.session->playtimeNanoseconds(), paused);
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    CHECK_EQ(snapshot->playtimeNanoseconds, paused);
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
    CHECK_EQ(w.session->playtimeNanoseconds(), paused);
    // Restored unpaused: it counts again.
    w.frames(2, 0.1);
    CHECK_EQ(w.session->playtimeNanoseconds(), paused + 200'000'000);
    SessionSnapshot negative = *snapshot;
    negative.playtimeNanoseconds = -1;
    CHECK(!w.session->restoreSnapshot(negative).has_value());
    // A restart starts a new game at 0.
    w.call("again");
    w.frames(2, 0.0);
    CHECK_EQ(w.session->restarts(), 1u);
    CHECK_EQ(w.session->playtimeNanoseconds(), std::int64_t{0});
}

SCHUIMM_TEST(Session_PreferencesStayAndTheGameCanQuitAfterARestore)
{
    WorldGame w;
    (void)w.joined();
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    // The player's settings are not part of the game: a restore keeps what they are now.
    w.runtime().audio().setBusVolume(ScriptAudioBus::Music, 0.25f);
    w.runtime().audio().setBusVolume(ScriptAudioBus::Master, 0.5f);
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
    CHECK_EQ(w.runtime().audio().busVolume(ScriptAudioBus::Music), 0.25f);
    CHECK_EQ(w.runtime().audio().busVolume(ScriptAudioBus::Master), 0.5f);
    // The same snapshot restores again and again; the restored game can quit.
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
    w.call("leave_game");
    w.frames(2, 0.0);
    CHECK(w.session->quitRequested());
    CHECK(w.session->snapshotIneligibility().has_value());
    CHECK(!w.session->captureSnapshot().has_value());
}
