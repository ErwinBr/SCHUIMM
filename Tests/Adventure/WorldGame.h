#pragma once

// WorldGame: a small adventure game built in a scratch directory (two rooms, actors, objects,
// interfaces, items, sounds and music) for the session snapshot and save file tests, with
// describe() (the observable state) and trace() (frame by frame).

#include "TestAssets.h"
#include "TestFramework.h"
#include "TestImage.h"

#include "Adventure/GameBuild.h"
#include "Adventure/GameSession.h"
#include "Adventure/SessionSnapshot.h"
#include "Audio/AudioDevice.h"
#include "Core/Common/StringBuilder.h"
#include "Core/Logging/Logger.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Script/Bytecode/BytecodeWriter.h"

#include <algorithm>
#include <chrono>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace schuimm::adventure::test_world {


inline std::span<const std::byte> bytesOf(std::string_view text) { return std::as_bytes(std::span(text.data(), text.size())); }

inline AssetPath asset(std::string_view text) { return AssetPath::parse(text).value(); }

// A 0.5 s mono WAV at 8000 Hz.
inline std::vector<std::byte> halfSecondWav()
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

    // A wall clock of its own: each frame takes its dt, and each save operation (the coordinated
    // ones and the immediate natives) takes `stall` more. GameSessionEnvironment::discardElapsedTime
    // takes time off the next frame, as Application::discardElapsedTime does.
    std::chrono::nanoseconds stall{0};
    std::chrono::nanoseconds wallClock{0};
    std::chrono::nanoseconds stalled{0};       // Since the last frame.
    std::chrono::nanoseconds discardedTime{0}; // Since the last frame.
    int discarded = 0;                         // discardElapsedTime calls.
    std::string saveDirectory;

    // Saves go to `saves` (default: a directory of this game's own). `customize` may replace or
    // add files after the default ones are written, before the game is compiled and started.
    explicit WorldGame(AudioDevice* device = nullptr, std::optional<std::string> saves = std::nullopt,
                       const std::function<void(const WorldGame&)>& customize = {})
    {
        saveDirectory = saves ? *saves : path::join(root, "Saves");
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
        write("Art/day.png", test::solidPng(2, 1, 0xFFF0C0FFu));
        write("Art/dusk.png", test::solidPng(1, 1, 0x6070C0FFu));
        write("Art/depth.png", test::solidPng(1, 2, 0x808080FFu));
        write("Art/cook.anim.json", R"({ "version": 1, "clips": {
  "idle": { "fps": 60, "loop": true, "frames": [ { "image": "Art/sheet.png", "source": [0, 0, 16, 32], "pivot": [8, 32], "hold": 30 } ] },
  "walk": { "fps": 60, "loop": true, "frames": [ { "image": "Art/sheet.png", "source": [16, 0, 16, 32], "pivot": [8, 32], "hold": 6 } ] },
  "wave": { "fps": 60, "loop": false, "frames": [ { "image": "Art/sheet.png", "source": [0, 0, 16, 32], "pivot": [8, 32], "hold": 9 },
                                      { "image": "Art/sheet.png", "source": [16, 0, 16, 32], "pivot": [8, 32], "hold": 9 } ] } } })");
        write("Art/fan.anim.json", R"({ "version": 1, "clips": {
  "spin": { "fps": 60, "loop": true, "frames": [ { "image": "Art/sheet.png", "source": [0, 0, 16, 16], "pivot": [8, 16], "hold": 6 },
                                     { "image": "Art/sheet.png", "source": [16, 0, 32, 16], "pivot": [4, 16], "hold": 6 } ] } } })");
        write("Actors/Cook.actor.json", R"({ "version": 1, "id": "cook", "script": "Actors/Cook.sch", "channels": ["gesture"],
  "animation_resources": { "main": "Art/cook.anim.json" },
  "animations": { "idle": { "any": { "resource": "main", "clip": "idle" } },
                  "walk": { "any": { "resource": "main", "clip": "walk" } },
                  "wave": { "any": { "resource": "main", "clip": "wave" } } },
  "default_animation": "idle", "default_facing": "south", "perspective_scale": false,
  "movement": { "speed": 100, "walk_animation": "walk", "idle_animation": "idle", "perspective_speed": false } })");
        // Walks at a speed that follows the texture scale map.
        write("Actors/Walker.actor.json", R"({ "version": 1, "id": "walker",
  "animation_resources": { "main": "Art/cook.anim.json" },
  "animations": { "idle": { "any": { "resource": "main", "clip": "idle" } },
                  "walk": { "any": { "resource": "main", "clip": "walk" } } },
  "default_animation": "idle", "default_facing": "south",
  "movement": { "speed": 200, "walk_animation": "walk", "idle_animation": "idle" } })");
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
  "light_maps": { "day": "Art/day.png", "dusk": "Art/dusk.png" }, "light_map": "day",
  "scale_map": { "type": "texture", "image": "Art/depth.png", "min_scale": 0.5, "max_scale": 1.5 },
  "navigation": { "walkable_areas": [ { "id": "floor", "points": [[0, 0], [800, 0], [800, 600], [0, 600]] } ] },
  "layers": [
    { "id": "backdrop", "sprite": "Art/sheet.png", "position": [0, 0] },
    { "id": "fence", "sprite": "Art/sheet.png", "position": [10, 0], "depth_line": [[0, 0], [20, 10]] },
    { "id": "pennant", "position": [400, 90], "animation_resources": { "main": "Art/fan.anim.json" },
      "animations": { "flutter": { "resource": "main", "clip": "spin" } }, "default_animation": "flutter" } ],
  "objects": [
    { "id": "mug", "position": [50, 50], "sprite": "Art/sheet.png", "light_map_enabled": true, "perspective_scale": true },
    { "id": "fan", "position": [200, 100], "interaction": {"offset": [0, 40], "direction": "north"}, "animation_resources": { "main": "Art/fan.anim.json" },
      "animations": { "spin": { "resource": "main", "clip": "spin" } }, "default_animation": "spin" },
    { "id": "label", "position": [100, 200], "text": { "value": "Hello", "font": "ui" } } ],
  "actors": [ { "id": "cook", "actor": "Actors/Cook.actor.json", "position": [100, 100] },
              { "id": "cook_2", "actor": "Actors/Cook.actor.json", "position": [300, 200] },
              { "id": "walker", "actor": "Actors/Walker.actor.json", "position": [600, 300] } ] })");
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

	func stash():
		print("stashed " + str(save_game("mug")))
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
  "layers":[{"id":"hud_frame","sprite":"Art/sheet.png","position":[0,0]}],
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
var pennant_ref: layer
var scenery: array[layer]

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
	set_light_map("dusk")
	set_light_map_enabled(chef, False)
	set_light_map_enabled(get_layer("pennant"), True)
	set_perspective_scaling(get_object("mug"), False)
	set_perspective_scaling(get_layer("pennant"), True)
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
	set_order(note_ref, 3)
	set_pauseable(get_interface("hud"), False)
	unload_interface(get_interface("panel"))
	append(words, "c")
	pennant_ref = get_layer("pennant")
	scenery = [backdrop, pennant, hud_frame]
	set_position(backdrop, vec2(3, 4))
	set_visible(backdrop, False)
	set_blocks_picking(backdrop, True)
	set_depth(backdrop, -100.0)
	set_depth(get_actor("cook_2"), 900.0)
	set_depth(get_object("mug"), 12.5)
	# A depth line moved after set_depth: its reference passes the limit of a supplied depth.
	set_position(fence, vec2(10, -1048576.0))
	set_depth(fence, 1048576.0)
	set_position(fence, vec2(10, 1048576.0))
	set_parallax(backdrop, vec2(0.25, 0.5))
	set_zoom_factor(backdrop, 0.5)
	set_tint(get_actor("cook_2"), "#FF8080")
	set_opacity(get_actor("cook_2"), 0.75)
	set_rotation(get_object("mug"), -30.0)
	set_flip_x(get_object("mug"), True)
	set_flip_y(pennant, True)
	set_opacity(get_item("key"), 0.5)
	set_tint(get_interface_layer(get_interface("hud"), "hud_frame"), "#00FF00")
	set_rotation(get_interface_layer(get_interface("hud"), "hud_frame"), 15.0)
	set_scale(get_actor("cook_2"), vec2(1.25, 0.75))
	set_rotation(get_actor("cook_2"), -20.0)
	set_scale(backdrop, 2)
	set_scale(get_item("key"), vec2(0.5, 2))
	set_scale(get_interface_layer(get_interface("hud"), "hud_frame"), vec2(3, 1))
	set_pauseable(pennant, False)
	pause_animation(pennant)
	set_blocks_picking(get_interface_layer(get_interface("hud"), "hud_frame"), True)

func report():
	print("old cook valid " + str(is_valid(old_cook)) + " same " + str(old_cook == old_cook_copy))
	print("cook " + str(cook_ref == get_actor("cook")) + " " + get_name(cook_ref))
	print("note " + str(note_ref == get_interface("note")) + " panel " + str(is_valid(get_interface("panel"))))
	print("rooms " + str(get_current_room() == kitchen) + " " + str(get_previous_room() == garden))
	print("inventory " + str(get_inventory_count()) + " " + get_name(get_inventory_item(1)))
	print("cursor " + str(get_cursor_item() == get_item("coin")) + " " + str(is_cursor_visible()))
	print("picture " + str(get_image_width(picture)) + " words " + str(len(words)))
	print("layers " + str(pennant_ref == pennant) + " " + str(len(scenery)) + " " + str(scenery[2] == hud_frame) + " " + str(blocks_picking(scenery[0])))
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

func gesture():
	var cook: actor = get_actor("cook_2")
	var waving: operation = play_animation(cook, "wave", "gesture")
	walk_to(cook, vec2(360, 200))
	print("walked " + get_animation(cook, "gesture"))
	wait(waving)
	print("gestured")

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

var saves: int = 0

func save_here(id: string):
	saves += 1
	var ok: bool = save_game(id)
	print("saved " + id + " " + str(ok) + " " + str(saves))
	if not ok:
		print("save error: " + get_save_error())

func save_named(id: string, name: string):
	print("saved named " + str(save_game(id, name)))

func save_picture(id: string):
	var shot: image = capture_thumbnail(8, 6)
	print("saved picture " + str(save_game(id, "Pictured", shot)))

func save_with(id: string, shot: image):
	print("saved with " + str(save_game(id, shot)))

func save_deeply(id: string):
	print("deep " + str(deeper(id)) + " " + str(saves))

func deeper(id: string) -> bool:
	saves += 10
	return save_game(id)

func save_twice():
	spawn save_here("first")
	spawn save_here("second")

func save_spawned(id: string):
	spawn save_game(id)
	print("spawned a save")

func load_here(id: string):
	print("loading " + id)
	var ok: bool = load_game(id)
	print("loaded " + id + " " + str(ok))
	if not ok:
		print("load error: " + get_save_error())

func load_twice():
	spawn load_here("one")
	spawn load_here("two")

func save_and_leave(id: string):
	spawn save_here(id)
	change_room(garden, Transition.FADE, 0.5)
	print("left")

func save_and_restart(id: string):
	spawn save_here(id)
	restart_game()

func save_and_quit(id: string):
	spawn save_here(id)
	quit_game()

func save_and_load(saving: string, loading: string):
	spawn save_here(saving)
	spawn load_here(loading)

func load_and_restart(id: string):
	spawn load_here(id)
	restart_game()

func save_facts(id: string):
	print("has " + str(has_save(id)) + " [" + get_save_error() + "]")
	print("name [" + get_save_name(id) + "] [" + get_save_error() + "]")
	print("date [" + get_save_date(id) + "]")
	print("timestamp " + str(get_save_timestamp(id)))
	print("playtime " + str(get_save_playtime(id)))
	var shot: image = get_save_thumbnail(id)
	print("thumbnail " + str(shot != None) + " [" + get_save_error() + "]")
	print("shown " + str(set_save_thumbnail(get_object("mug"), id)) + " [" + get_save_error() + "]")

func list_saves():
	var ids: array[string] = get_saves()
	append(ids, "extra")
	var line: string = "saves"
	for id in get_saves():
		line += " " + id
	print(line + " [" + get_save_error() + "]")

func delete_here(id: string):
	print("deleted " + id + " " + str(delete_save(id)) + " [" + get_save_error() + "]")

func report_error(who: string):
	print(who + " [" + get_save_error() + "]")

func errors_apart():
	var gone: bool = delete_save("missing")
	spawn report_error("spawned")
	report_error("nested")
	print("again [" + get_save_error() + "]")
	var position: vec2 = get_position(get_actor("cook"))
	wait(0.1)
	report_error("later")
	var listed: array[string] = get_saves()
	report_error("cleared")

func attempt_load():
	var ok: bool = load_game("slot_missing")
	wait(2.0)
	print("attempt " + str(ok) + " [" + get_save_error() + "]")

func fail_then_save(id: string):
	var gone: bool = delete_save("missing")
	var ok: bool = save_game(id)
	print("continued " + str(ok) + " [" + get_save_error() + "]")

func stroll(to: vec2):
	walk_to(get_actor("cook_2"), to)
	print("strolled")
	print(get_position(get_actor("cook_2")))

func march():
	var marcher: actor = get_actor("walker")
	walk_to(marcher, vec2(660, 300))
	force_walk_to(marcher, vec2(700, 300))
	print("marched")
	print(get_position(marcher))
	force_walk_to(marcher, vec2(860, 300))
	print("left")
	print(get_position(marcher))

func peek():
	print("peeked " + str(interact(get_actor("cook"), get_object("fan"), "shoo")))

# Camera direction: following a walking actor with smoothing and a dead zone while zooming, then
# a scripted movement with a concurrent zoom, then following again.
func film():
	set_camera_smoothing(2.5)
	set_camera_dead_zone(vec2(30, 10))
	set_camera_target(get_actor("walker"))
	spawn amble()
	spawn zoom_in()
	wait(0.6)
	move_camera_to(vec2(500, 400), 1.0, Easing.EASE_IN_OUT)
	print("filmed")
	print(get_camera_position())
	set_camera_target(get_actor("walker"))
	print("following")

func amble():
	walk_to(get_actor("walker"), vec2(420, 480))
	print("ambled")

func zoom_in():
	zoom_camera_to(2.0, 1.2, Easing.EASE_OUT)
	print("zoomed")
	print(get_camera_zoom())
	zoom_camera_to(1.25, 0.5, Easing.EASE_IN)
	print("unzoomed")

# The camera kept from its destination by the bounds (zoom 1), which a zoom-in reveals.
func overshoot():
	set_camera_zoom(1.0)
	move_camera_to(vec2(790, 590), 0.5, Easing.LINEAR)
	print("overshot")
	print(get_camera_position())
	zoom_camera_to(64.0, 0.3)
	print(get_camera_position())

# A movement that starts while the requested position is still beyond the bounds: until its
# first update the camera keeps that requested position.
func reframe():
	set_camera_zoom(1.0)
	set_camera_position(vec2(-500, -500))
	move_camera_to(vec2(400, 300), 1.0, Easing.EASE_IN_OUT)
	print("reframed")
	print(get_camera_position())

# Animated properties: a room object, a layer, an actor (then a walk replacing a second move), an
# interface, one of its objects and an item placed in it, each with its own easing.
func glide():
	spawn glide_mug()
	spawn glide_hud()
	spawn glide_cook()
	move_to(get_layer("pennant"), vec2(440, 60), 0.8, Easing.EASE_OUT)
	print("pennant moved")

func glide_mug():
	move_to(get_object("mug"), vec2(150, 90), 1.0, Easing.EASE_IN_OUT)
	print("mug moved")
	print(get_position(get_object("mug")))

func glide_hud():
	var hud: interface = get_interface("hud")
	set_interface(get_item("key"), hud)
	spawn glide_key()
	move_to(hud, vec2(30, 40), 0.6)
	move_to(get_interface_object(hud, "button"), vec2(5, 6), 0.4, Easing.EASE_IN)
	print("hud moved")

func glide_key():
	move_to(get_item("key"), vec2(12, 8), 0.5)
	print("key moved")

func glide_cook():
	var chef: actor = get_actor("cook")
	move_to(chef, vec2(200, 150), 1.2, Easing.EASE_IN)
	print("cook moved")
	spawn slide_cook()
	wait(0.3)
	walk_to(chef, vec2(220, 160))
	print("cook walked")

func slide_cook():
	move_to(get_actor("cook"), vec2(260, 150), 1.0)
	print("never: the walk replaced the slide")

# Every animated property at once: the walking cook turns two revolutions, a layer turns back
# a turn and a half, an object and an item scale, fade and tint, the hud fades out (and hides)
# and the panel fades to 0 (and stays visible).
func transform():
	spawn turn_cook()
	spawn walk_cook()
	spawn turn_pennant()
	spawn shape_mug()
	spawn dim_key()
	spawn hide_hud()
	spawn dim_panel()
	tint_to(get_object("mug"), "#3366CC", 0.7, Easing.EASE_IN)
	print("mug tinted")

func turn_cook():
	rotate(get_actor("cook"), 720.0, 1.5, Easing.EASE_IN_OUT)
	print("cook turned")
	print(get_rotation(get_actor("cook")))

func walk_cook():
	walk_to(get_actor("cook"), vec2(220, 160))
	print("cook walked")

func turn_pennant():
	set_rotation(get_layer("pennant"), 10.0)
	rotate(get_layer("pennant"), -540.0, 1.0)
	print("pennant turned")
	print(get_rotation(get_layer("pennant")))

func shape_mug():
	scale_to(get_object("mug"), vec2(2, 0.5), 0.8, Easing.EASE_OUT)
	fade_to(get_object("mug"), 0.25, 0.6)
	print("mug shaped")

func dim_key():
	tint_to(get_item("key"), "#FF8000", 0.3)
	fade_to(get_item("key"), 0.0, 0.9)
	scale_to(get_item("key"), 3.0, 0.4)
	print("key dimmed")

func dim_panel():
	fade_to(get_interface("panel"), 0.0, 0.7, Easing.EASE_OUT)
	print("panel dimmed " + str(is_visible(get_interface("panel"))))

func stop_turning():
	set_rotation(get_actor("cook"), 45.0)

func shrink_mug():
	scale_to(get_object("mug"), 0.5, 0.2)
	print("mug shrunk")

# Second thoughts: operations replaced by new ones and by setters, and the hud's fade_out by a
# fade_in (it never hides); each outcome is recorded in one frame and delivered in the next.
func rethink():
	spawn spin_cook()
	spawn fade_mug()
	spawn hide_hud()
	spawn tint_pennant()
	wait(0.3)
	set_opacity(get_object("mug"), 0.9)
	set_tint(get_layer("pennant"), "#FF0000")
	spawn show_hud()
	rotate(get_actor("cook"), -90.0, 0.5, Easing.EASE_OUT)
	print("cook turned back")

func spin_cook():
	rotate(get_actor("cook"), 720.0, 2.0)
	print("never: the cook turned back")

func fade_mug():
	fade_to(get_object("mug"), 0.0, 1.0)
	print("never: the mug was set")

func tint_pennant():
	tint_to(get_layer("pennant"), "#0000FF", 1.0)
	print("never: the pennant was set")

func darken_cook():
	set_tint(get_actor("cook"), "#030303")
	spawn darken_cook_slowly()

func darken_cook_slowly():
	tint_to(get_actor("cook"), "#000000", 6.0)
	print("cook dark")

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
        if (customize) customize(*this);
        locator = std::make_unique<AssetLocator>(AssetLocator::create(root).value());
        auto built = compileGame(*locator, asset("Game.game.json"));
        if (!built) std::fprintf(stderr, "%s\n", built.error().message.c_str());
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
                                            .presentation = {.virtualResolution = {640, 360}},
                                            .saveDirectory = saveDirectory,
                                            .discardElapsedTime =
                                                [this](std::chrono::nanoseconds spent) {
                                                    ++discarded;
                                                    discardedTime += spent;
                                                },
                                            .saveHooks = {.beforeWriteStep = nullptr,
                                                          .duringOperation =
                                                              [this] {
                                                                  wallClock += stall;
                                                                  stalled += stall;
                                                              },
                                                          .now = [this] { return wallClock; }}});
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
        // As the application does: one delta for the session and the scripts, its own time plus
        // whatever stalled it, minus what was discarded (the stall of a save is not game time).
        for (int i = 0; i < count; ++i) {
            const std::chrono::nanoseconds extra = std::exchange(stalled, {}) - std::exchange(discardedTime, {});
            const double step = extra == std::chrono::nanoseconds{0}
                                    ? dt
                                    : std::max(0.0, dt + std::chrono::duration<double>(extra).count());
            wallClock += std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::duration<double>(dt));
            session->update(step);
            host.update(step);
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

inline std::string describeAppearance(const room::Appearance& a)
{
    return concat(" look ", a.parallax.x, ",", a.parallax.y, " zoom ", a.zoomFactor, " opacity ", a.opacity, " tint ", a.tint,
                  " scale ", a.scale.x, ",", a.scale.y, " rotation ", a.rotation, " flips ", a.flipX, a.flipY);
}

inline std::string describeLight(bool enabled)
{
    return enabled ? " lit" : " unlit";
}

inline std::string describePerspective(bool enabled)
{
    return enabled ? " perspective" : " flat";
}

inline std::string describeObject(const room::RoomObject& object)
{
    std::string text = concat("  object ", object.id(), " '", object.name(), "' ", object.position().x, ",", object.position().y,
                              " visible ", object.visible(), " interactive ", object.interactive(), " depth ", object.depth(), " pauseable ",
                              object.pauseable() ? (*object.pauseable() ? 1 : 0) : -1, describeAppearance(object.appearance()),
                              describeLight(object.lightMapEnabled()), describePerspective(object.perspectiveScaling()),
                              " animation ", object.animation(),
                              " status ", static_cast<int>(object.player().status()), " position ", object.player().state().position);
    if (object.text()) text += concat(" text '", object.text()->value, "' width ", object.text()->maxWidth);
    if (const auto* image = object.imageOverride()) {
        text += concat(" image ", image->image->size().width, "x", image->image->size().height, " at ", image->size.x, ",", image->size.y);
    }
    return text + "\n";
}

inline std::string describeLayer(const room::SceneryLayer& layer)
{
    return concat("  layer ", layer.id(), " ", layer.position().x, ",", layer.position().y, " visible ", layer.visible(),
                  " pauseable ", layer.pauseable() ? (*layer.pauseable() ? 1 : 0) : -1, " blocks ", layer.blocksPicking(),
                  " depth ", layer.depth(), describeAppearance(layer.appearance()), describeLight(layer.lightMapEnabled()),
                  describePerspective(layer.perspectiveScaling()), " animation ", layer.animation(), " status ", static_cast<int>(layer.player().status()), " position ",
                  layer.player().state().position, "\n");
}

inline std::string describeBehaviour(const std::shared_ptr<script::BehaviourInstance>& instance, std::string_view variable)
{
    if (!instance) return " -";
    const script::Value* value = instance->find(variable);
    return value != nullptr ? concat(" ", variable, "=", value->asInt()) : std::string(" ?");
}

// Everything a player could tell apart, by authored ids (handles differ after a restore).
// The fence layer's depth: mutate() moves its depth line past the limit of a supplied depth.
inline float fenceDepth(WorldGame& w)
{
    room::RoomInstance* room = w.runtime().activeRoom();
    const room::SceneryLayer* fence = room != nullptr ? room->layer("fence") : nullptr;
    return fence != nullptr ? fence->depth() : 0.0f;
}

// The channels besides base (base is described by its entity).
inline std::string describeChannels(const room::AnimationChannels& channels)
{
    std::string text;
    for (std::size_t i = 1; i < channels.size(); ++i) {
        const auto& channel = channels.channel(i);
        text += concat(" [", channel.name, " ", channel.animation, " ", static_cast<int>(channel.player.status()), " ",
                       channel.player.state().position, " g", channel.player.playbackGeneration(), " p", channel.precedence, "]");
    }
    if (const auto front = channels.front()) text += concat(" front ", *front);
    return text;
}

// A rigged actor's evaluated pose: every node's values, then the drawing order.
inline std::string describePose(const room::ActorInstance& actor)
{
    if (!actor.isRigged()) return {};
    const animation::Pose& pose = actor.pose();
    std::string text = " pose";
    for (const animation::EvaluatedNode& node : pose.nodes()) {
        const animation::NodeValues& v = node.local;
        text += concat(" (", v.position.x, ",", v.position.y, " r", v.rotation, " s", v.scale.x, ",", v.scale.y, " o", node.opacity,
                       " v", node.visible, " ok", node.valid, " d", v.drawOrder, " ",
                       v.sprite != nullptr ? concat(v.sprite->image.view(), "@", v.sprite->source.x, ",", v.sprite->source.y) : "-", ")");
    }
    text += " order";
    for (const std::size_t index : pose.drawOrder()) text += concat(" ", index);
    return text;
}

inline std::string describe(WorldGame& w)
{
    AdventureRuntime& runtime = w.runtime();
    AdventureContext& context = runtime.context();
    const auto roomId = [&](script::ObjectRef handle) -> std::string {
        const auto* room = context.findRoom(handle);
        return room != nullptr ? room->id : "-";
    };
    std::string text = concat("rooms ", roomId(context.currentRoom()), " from ", roomId(context.previousRoom()), "\n");
    if (room::RoomInstance* room = runtime.activeRoom()) {
        text += concat("room ", room->resource().id, " pauseable ", room->pauseable(), " light '", room->lightMap(), "'", describeBehaviour(room->roomScript(), "visits"), "\n");
        for (const room::ActorInstance& actor : room->actors()) {
            text += concat("  actor ", actor.id(), " '", actor.name(), "' ", actor.position().x, ",", actor.position().y, " facing ",
                           static_cast<int>(actor.facing()), " visible ", actor.visible(), " pauseable ", actor.pauseable(), " speed ", actor.walkSpeed(), " depth ", actor.depth(), describeAppearance(actor.appearance()), describeLight(actor.lightMapEnabled()), " animation ", actor.animation(), " position ",
                           actor.player().state().position, describeChannels(actor.channels()), describePose(actor),
                           describeBehaviour(room->actorScript(actor.id()), "greetings"), "\n");
        }
        for (const room::SceneryLayer& layer : room->layers()) text += describeLayer(layer);
        for (const room::RoomObject& object : room->objects()) {
            text += describeObject(object);
            text += describeBehaviour(room->objectScript(object.id()), "looks") + "\n";
        }
    }
    for (const char* id : {"hud", "panel", "note"}) {
        InterfaceScene* scene = runtime.interfaceScene(id);
        if (scene == nullptr) continue;
        text += concat("interface ", id, " ", scene->position().x, ",", scene->position().y, " order ", scene->order(), " visible ", scene->visible(), " pauseable ",
                       scene->pauseable(), " opacity ", scene->opacity(), " lifecycle ", static_cast<int>(scene->lifecycle()),
                       describeBehaviour(scene->script(), "opened"), "\n");
        for (const room::SceneryLayer& layer : scene->layers()) text += describeLayer(layer);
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
        text += concat("item ", item.resource->id, " '", item.name, "' ", item.position.x, ",", item.position.y, " visible ",
                       item.visible, " pauseable ", item.pauseable,
                       describeAppearance(item.appearance),
                       " scene ", scene != nullptr ? scene->id() : std::string("-"), "\n");
        if (item.isAnimated()) text += concat("  animation ", describeChannels(item.animation.channels()), "\n");
    }
    text += "inventory";
    for (const script::ObjectRef handle : inventory.contents()) text += concat(" ", inventory.find(handle)->resource->id);
    text += concat(" changed ", inventory.changePending(), "\n");
    if (const Camera2D* camera = context.camera()) {
        text += concat("camera ", camera->position().x, ",", camera->position().y, " zoom ", camera->zoom(), " requested ",
                       camera->requestedPosition().x, ",", camera->requestedPosition().y, "\n");
    }
    const AdventureContext::CameraDirection& direction = context.cameraDirection();
    const room::ActorInstance* followed = runtime.activeRoom() != nullptr ? runtime.activeRoom()->actor(direction.target) : nullptr;
    text += concat("camera follows ", followed != nullptr ? followed->id() : std::string("-"), " smoothing ", direction.smoothing,
                   " dead zone ", direction.deadZone.x, ",", direction.deadZone.y, "\n");
    if (direction.move) {
        const auto& move = *direction.move;
        text += concat("  camera move ", move.start.x, ",", move.start.y, " -> ", move.destination.x, ",", move.destination.y, " ",
                       move.elapsed, "/", move.duration, " easing ", static_cast<int>(move.easing), "\n");
    }
    if (direction.zoom) {
        const auto& zoom = *direction.zoom;
        text += concat("  camera zoom ", zoom.start, " -> ", zoom.destination, " ", zoom.elapsed, "/", zoom.duration, " easing ",
                       static_cast<int>(zoom.easing), "\n");
    }
    for (const PropertyOperation& operation : context.propertyOperations()) {
        text += concat("  animated ", animatedPropertyName(operation.property), " persistent ", operation.persistent, " ",
                       operation.elapsed, "/", operation.duration, " easing ", static_cast<int>(operation.easing), " hide ",
                       operation.hideOnCompletion);
        if (const auto* vector = std::get_if<VectorChange>(&operation.change)) {
            text += concat(" ", vector->start.x, ",", vector->start.y, " -> ", vector->destination.x, ",", vector->destination.y);
        } else if (const auto* angle = std::get_if<AngleChange>(&operation.change)) {
            text += concat(" ", angle->start, " turn ", angle->displacement);
        } else if (const auto* level = std::get_if<LevelChange>(&operation.change)) {
            text += concat(" ", level->start, " -> ", level->destination);
        } else if (const auto* color = std::get_if<ColorChange>(&operation.change)) {
            text += concat(" ", color->start, " -> ", color->destination);
        }
        text += "\n";
    }
    const ItemInstance* cursorItem = inventory.find(context.cursorItem());
    text += concat("cursor item ", cursorItem != nullptr ? cursorItem->resource->id : std::string("-"), "\n");
    if (const animation::AnimationPlayer* cursor = context.cursorPlayback()) {
        const animation::AnimationPlayer::State playback = cursor->state();
        text += concat("cursor playback ", static_cast<int>(playback.status), " at ", playback.position, " g",
                       playback.generation, " speed ", playback.speed, " remainder ", playback.remainder, " start ",
                       playback.startPending, "\n");
    }
    text += concat("fade ", context.roomFade().amount, " paused ", context.isGamePaused(), "\n");
    text += concat("operations walks ", context.pendingWalks(), " playbacks ", context.pendingPlaybacks(), " speech ",
                   context.speechLineCount(), " undelivered ", context.undelivered(), "\n");
    for (const auto& view : context.speechViews()) text += concat("  says '", view.text, "'\n");
    if (room::RoomInstance* room = runtime.activeRoom()) {
        for (const room::ActorInstance& actor : room->actors()) {
            text += concat("  movement ", actor.id(), " ", room::movementStatusName(actor.movementStatus()), " waypoint ",
                           actor.movement().nextWaypoint, " travelled ", actor.movement().travelled, " forced ",
                           actor.movement().mode == room::MovementMode::Forced, " request ", actor.movement().request != 0,
                           " generation ", actor.player().playbackGeneration(), "\n");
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



// Per frame: the world, the operations and what the scripts printed.
inline std::vector<std::string> trace(WorldGame& w, int frames)
{
    std::vector<std::string> lines;
    for (int i = 0; i < frames; ++i) {
        w.frames(1, 0.1);
        lines.push_back(describe(w) + w.joined());
    }
    return lines;
}

inline constexpr int actFrames = 36;



// The first capture after a frame for which `when` holds.
inline std::optional<SessionSnapshot> captureWhen(WorldGame& w, int frames, const std::function<bool(const SessionSnapshot&)>& when)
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
inline void expectRejected(WorldGame& w, const SessionSnapshot& snapshot, const char* what, const char* reason,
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

inline std::size_t walkOf(const SessionSnapshot& s, const SnapshotReference& token)
{
    for (std::size_t i = 0; i < s.operations.walks.size(); ++i) {
        if (s.operations.walks[i].token == token) return i;
    }
    REQUIRE(false);
    return 0;
}


inline constexpr int noiseFrames = 26;

} // namespace schuimm::adventure::test_world
