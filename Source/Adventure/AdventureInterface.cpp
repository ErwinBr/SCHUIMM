#include "Adventure/AdventureInterface.h"

#include "Core/Input/InputTypes.h"

#include <utility>

namespace schuimm::adventure {

namespace {

template <typename Input>
script::EnumDeclaration inputEnum(std::string name, std::size_t count)
{
    script::EnumDeclaration result{std::move(name), {}};
    for (std::size_t i = 0; i < count; ++i) {
        std::string member;
        char previous = '\0';
        for (const char c : std::string_view(toString(static_cast<Input>(i)))) {
            const bool lower = c >= 'a' && c <= 'z';
            if (!lower && previous >= 'a' && previous <= 'z') member += '_';
            member += lower ? static_cast<char>(c - 'a' + 'A') : c;
            previous = c;
        }
        result.members.push_back(std::move(member));
    }
    return result;
}

} // namespace

const std::array<InputHandlerSignature, static_cast<std::size_t>(InputHandler::Count)>& inputHandlers()
{
    using enum script::ScriptType;
    const static std::array<InputHandlerSignature, static_cast<std::size_t>(InputHandler::Count)> signatures{{
        {"mouse_pressed", {{Enum, "MouseButton"}, Vec2, Entity}, true},
        {"mouse_released", {{Enum, "MouseButton"}, Vec2, Entity}, true},
        {"mouse_moved", {Vec2}, false},
        {"mouse_scrolled", {Vec2}, true},
        {"key_pressed", {{Enum, "Key"}}, true},
        {"key_released", {{Enum, "Key"}}, true},
        {"mouse_over_changed", {Entity}, false},
        {"inventory_changed", {}, false},
    }};
    return signatures;
}

bool isLifecycleHandler(script::BehaviourKind kind, std::string_view handler) noexcept
{
    if (kind == script::BehaviourKind::Room) return handler == "init" || handler == "ready" || handler == "exit";
    if (kind == script::BehaviourKind::Interface) return handler == "init" || handler == "exit";
    return false;
}

bool hasLifecycleSignature(const script::Function& function) noexcept
{
    return function.parameters.empty() && function.returnType.kind == script::ScriptType::None;
}

bool matchesInputHandler(const script::Module& module, const script::Function& function,
                         const InputHandlerSignature& signature)
{
    if (function.returnType.kind != script::ScriptType::None || function.parameters.size() != signature.parameters.size()) {
        return false;
    }
    for (std::size_t i = 0; i < signature.parameters.size(); ++i) {
        const auto actual = function.parameters[i];
        const auto& expected = signature.parameters[i];
        if (actual.kind != expected.kind) return false;
        if (actual.kind == script::ScriptType::Enum) {
            const auto& enumeration = module.enums[actual.enumIndex];
            if (!enumeration.isEngine() || module.string(enumeration.qualifierIndex) != adventureInterface().name ||
                module.string(enumeration.nameIndex) != expected.enumName) return false;
        }
    }
    return true;
}

std::string inputHandlerSignatureError(const InputHandlerSignature& signature)
{
    const script::NativeDeclaration declaration{std::string(signature.name), signature.parameters, script::ScriptType::None,
                                                 script::NativeCategory::Immediate, false, {}, false};
    return "Invalid global input handler signature. Expected " + script::formatSignature(declaration) + ".";
}

const script::NativeInterface& adventureInterface()
{
    static const script::NativeInterface interface = [] {
        using script::NativeCategory;
        using script::NativeType;
        using enum script::ScriptType;
        script::NativeInterface result;
        result.name = "adventure";
        result.enums.push_back(
            {"Direction", {"NORTH", "NORTH_EAST", "EAST", "SOUTH_EAST", "SOUTH", "SOUTH_WEST", "WEST", "NORTH_WEST"}});
        result.enums.push_back(inputEnum<MouseButton>("MouseButton", mouseButtonCount));
        result.enums.push_back(inputEnum<Key>("Key", keyCount));
        result.enums.push_back({"HorizontalAlignment", {"LEFT", "CENTER", "RIGHT"}});
        result.enums.push_back({"VerticalAlignment", {"TOP", "MIDDLE", "BOTTOM"}});
        result.enums.push_back({"SpeechSpace", {"ROOM", "SCREEN"}});
        result.enums.push_back({"AudioBus", {"MASTER", "MUSIC", "EFFECTS", "SPEECH"}});
        result.enums.push_back({"Transition", {"IMMEDIATE", "FADE"}});
        result.enums.push_back({"Easing", {"LINEAR", "EASE_IN", "EASE_OUT", "EASE_IN_OUT"}});
        const NativeType direction(Enum, "Direction");
        const NativeType horizontal(Enum, "HorizontalAlignment");
        const NativeType vertical(Enum, "VerticalAlignment");
        const NativeType speechSpace(Enum, "SpeechSpace");
        const NativeType audioBus(Enum, "AudioBus");
        const auto add = [&](std::string name, std::vector<NativeType> parameters, NativeType returnType,
                             NativeCategory category, std::string documentation, bool variadic = false) {
            result.functions.push_back({std::move(name), std::move(parameters), std::move(returnType), category, false,
                                        std::move(documentation), false, variadic});
        };
        const NativeCategory immediate = NativeCategory::Immediate;
        // Lookup.
        add("get_actor", {String}, Actor, immediate, "The actor with this id in the active room; a null reference if none.");
        add("get_object", {String}, Object, immediate, "The room object with this id in the active room; a null reference if none.");
        add("get_layer", {String}, Layer, immediate, "The scenery layer with this id in the active room; a null reference if none.");
        add("set_blocks_picking", {Layer, Bool}, None, immediate,
            "Whether the layer's artwork stops picking of what is behind it.");
        add("blocks_picking", {Layer}, Bool, immediate, "Whether the layer's artwork stops picking of what is behind it.");
        add("get_item", {String}, Item, immediate, "The declared item with this id, or a null reference.");
        // Rooms: authored identities, valid whether or not they are entered.
        add("get_room", {String}, Room, immediate, "The game's room with this id, or a null reference.");
        add("get_current_room", {}, Room, immediate, "The entered room, or a null reference without one.");
        add("get_previous_room", {}, Room, immediate, "The room the current one was entered from, or a null reference.");
        add("is_transitioning", {}, Bool, immediate, "Whether a room transition is in progress.");
        // Game pausing (Adventure.md, "Game pausing"): pauseable execution and gameplay freeze.
        add("pause_game", {}, None, immediate, "Freezes everything pauseable; non-pauseable resources go on.");
        add("resume_game", {}, None, immediate, "Lets everything pauseable progress again.");
        add("is_game_paused", {}, Bool, immediate, "Whether the game is paused.");
        add("set_pauseable", {Entity, Bool}, None, immediate, "Whether the actor, object, item or layer freezes while the game is paused.");
        add("set_pauseable", {Interface, Bool}, None, immediate, "Whether the interface (and objects inheriting it) freezes while paused.");
        add("set_pauseable", {Room, Bool}, None, immediate, "Whether the active room (and objects inheriting it) freezes while paused.");
        add("set_pauseable", {Coroutine, Bool}, None, immediate, "Whether the coroutine (and what it spawns from now on) freezes while paused.");
        add("is_pauseable", {Entity}, Bool, immediate, "Whether the actor, object, item or layer freezes while the game is paused.");
        add("is_pauseable", {Interface}, Bool, immediate, "Whether the interface freezes while the game is paused.");
        add("is_pauseable", {Room}, Bool, immediate, "Whether the active room freezes while the game is paused.");
        add("is_pauseable", {Coroutine}, Bool, immediate, "Whether the coroutine freezes while the game is paused (False once it has ended).");
        // Thumbnails (Adventure.md, "Thumbnails"): the next rendered frame, without the cursor.
        add("capture_thumbnail", {}, Image, NativeCategory::Suspending,
            "The game as the next frame shows it, without the cursor, fitted in the game's thumbnail size.");
        add("capture_thumbnail", {Int, Int}, Image, NativeCategory::Suspending,
            "The same, fitted in this width and height (1 to 4096 pixels each), keeping the game's aspect ratio.");
        // Dynamic images (Adventure.md, "Dynamic images"): an object shows an image instead of its artwork.
        add("set_image", {Object, Image}, None, immediate, "Shows the image instead of the object's artwork, at the image's size.");
        add("set_image", {Object, Image, Vec2}, None, immediate,
            "Shows the image instead of the object's artwork, scaled to this size (virtual pixels).");
        add("reset_image", {Object}, None, immediate, "Shows the object's own artwork or text again.");
        // Save files (SaveFiles.md): carried out at the next safe moment between frames.
        add("save_game", {String}, Bool, NativeCategory::Suspending,
            "Saves the game as this save id (1 to 64 of a-z, 0-9, _ and -), named by the id; True once it is on disk.");
        add("save_game", {String, String}, Bool, NativeCategory::Suspending, "The same, with a display name (at most 256 bytes).");
        add("save_game", {String, Image}, Bool, NativeCategory::Suspending,
            "The same, with this image as its thumbnail (otherwise the frame at the moment of saving).");
        add("save_game", {String, String, Image}, Bool, NativeCategory::Suspending, "The same, with a display name and a thumbnail.");
        add("load_game", {String}, Bool, NativeCategory::Suspending,
            "Replaces the running game by the save; returns (False) only when it cannot be loaded.");
        add("delete_save", {String}, Bool, immediate, "Deletes the save; False when there is none or it cannot be deleted.");
        add("has_save", {String}, Bool, immediate, "Whether the save exists and its details can be read (not whether it loads).");
        add("get_saves", {}, NativeType::arrayOf(String), immediate, "The ids of the saves, newest first, in a new array.");
        add("get_save_name", {String}, String, immediate, "The save's display name (\"\" when it cannot be read).");
        add("get_save_date", {String}, String, immediate, "When the save was made, as YYYY-MM-DD HH:MM in local time.");
        add("get_save_timestamp", {String}, Int, immediate, "When the save was made, in seconds since 1970-01-01 UTC.");
        add("get_save_playtime", {String}, Float, immediate, "How long the saved game had been played, in seconds.");
        add("get_save_thumbnail", {String}, Image, immediate, "The save's thumbnail, or None.");
        add("set_save_thumbnail", {Object, String}, Bool, immediate,
            "Shows the save's thumbnail on the object (as set_image); False, and the object unchanged, without one.");
        add("get_save_error", {}, String, immediate,
            "Why this coroutine's last save operation failed; \"\" after one that worked.");
        add("quit_game", {}, None, NativeCategory::Suspending, "Asks the host to end the game; the caller does not continue.");
        add("restart_game", {}, None, NativeCategory::Suspending,
            "Asks the host to start the game again from the beginning; the caller does not continue.");
        add("change_room", {Room}, None, NativeCategory::Suspending, "Leaves the current room and enters this one; waits until it is entered.");
        add("change_room", {Room, String}, None, NativeCategory::Suspending, "The same, with the id of an object of the room as its entry point.");
        {
            const NativeType transition(Enum, "Transition");
            const auto suspending = NativeCategory::Suspending;
            add("change_room", {Room, transition}, None, suspending, "Changes rooms with this effect (and the game's duration and colour).");
            add("change_room", {Room, transition, Float}, None, suspending, "Changes rooms with this effect; each fade lasts this many seconds.");
            add("change_room", {Room, transition, Float, String}, None, suspending, "Changes rooms with this effect, duration and colour (\"#RRGGBB\").");
            add("change_room", {Room, String, transition}, None, suspending, "Enters by an object, with this effect.");
            add("change_room", {Room, String, transition, Float}, None, suspending, "Enters by an object, with this effect and duration.");
            add("change_room", {Room, String, transition, Float, String}, None, suspending, "Enters by an object, with this effect, duration and colour.");
            add("fade_out", {}, None, suspending, "Covers the room with the game's fade colour over its fade duration.");
            add("fade_out", {Float}, None, suspending, "Covers the room over this many seconds.");
            add("fade_out", {Float, String}, None, suspending, "Covers the room with this colour (\"#RRGGBB\") over this many seconds.");
            add("fade_in", {}, None, suspending, "Reveals the room over the game's fade duration.");
            add("fade_in", {Float}, None, suspending, "Reveals the room over this many seconds.");
            add("fade_in", {Float, String}, None, suspending, "Reveals the room from this colour over this many seconds.");
            add("fade_in", {Interface, Float}, None, suspending, "Shows the interface, fading it in over this many seconds.");
            add("fade_out", {Interface, Float}, None, suspending, "Fades the interface out over this many seconds, then hides it.");
        }
        add("get_entry_point", {}, Object, immediate, "The entry object the current room was entered by, or a null reference.");
        add("is_valid", {Room}, Bool, immediate, "Whether the reference names one of this session's rooms.");
        // Interaction positions and directions (the approach of interact()).
        add("has_interaction_position", {Entity}, Bool, immediate, "Whether the entity has an interaction position.");
        add("get_interaction_position", {Entity}, Vec2, immediate, "Where an actor stands to interact with the entity (room coordinates).");
        add("has_interaction_direction", {Entity}, Bool, immediate, "Whether the entity has an interaction direction.");
        add("is_valid", {Entity}, Bool, immediate, "Whether the reference names a live entity in this session.");
        add("as_actor", {Entity}, Actor, immediate, "Return the entity as an actor, or a null actor.");
        add("as_object", {Entity}, Object, immediate, "Return the entity as a room object, or a null object.");
        add("as_item", {Entity}, Item, immediate, "Return the entity as an item, or a null item.");
        add("as_layer", {Entity}, Layer, immediate, "Return the entity as a scenery layer, or a null layer.");
        add("get_name", {Entity}, String, immediate, "Return the entity's current display name.");
        add("set_name", {Entity, String}, None, immediate, "Change the display name while keeping the entity's authored id.");
        add("add_inventory", {Item}, None, immediate, "Append an item unless it is already possessed.");
        add("remove_inventory", {Item}, None, immediate, "Remove an item from inventory if possessed.");
        add("has_inventory", {Item}, Bool, immediate, "Whether a declared item is possessed.");
        add("get_inventory_count", {}, Int, immediate, "The number of items in the inventory.");
        add("get_inventory_item", {Int}, Item, immediate, "The possessed item at the given zero-based index.");
        const NativeType items = NativeType::arrayOf(Item);
        add("get_inventory", {}, items, immediate, "Return an independent ordered copy of the inventory.");
        add("set_inventory", {items}, None, immediate, "Replace inventory using the order of the supplied items.");
        add("get_entity_at", {Vec2}, Entity, immediate,
            "The foremost visible, interactive entity at this room position; a null reference if none.");
        add("get_entity_at_screen", {Vec2}, Entity, immediate,
            "The foremost eligible interface or room entity at a virtual-screen point, or a null reference.");
        // Input.
        add("get_mouse_position", {}, Vec2, immediate, "The mouse position in room coordinates.");
        add("get_mouse_screen_position", {}, Vec2, immediate, "The mouse position in virtual screen coordinates.");
        add("screen_to_room", {Vec2}, Vec2, immediate, "Converts a virtual screen point to room coordinates.");
        add("room_to_screen", {Vec2}, Vec2, immediate, "Converts a room point to virtual screen coordinates.");
        add("get_mouse_over", {}, Entity, immediate, "The foremost eligible interface or room entity at the pointer, or a null reference.");
        add("is_mouse_down", {{Enum, "MouseButton"}}, Bool, immediate, "Whether the mouse button is down in the viewport.");
        add("is_key_down", {{Enum, "Key"}}, Bool, immediate, "Whether the physical key is down.");
        add("set_cursor", {String}, None, immediate, "Selects a game cursor or the native cursor with an empty identifier.");
        add("set_cursor", {Item}, None, immediate, "Selects an item's artwork and hotspot as the cursor.");
        add("get_cursor_item", {}, Item, immediate, "The current item cursor, or a null item.");
        add("get_cursor", {}, String, immediate, "The selected game cursor id, or an empty string for the native cursor.");
        add("set_cursor_visible", {Bool}, None, immediate, "Shows or hides the current cursor in the focused viewport.");
        add("is_cursor_visible", {}, Bool, immediate, "The visibility setting for the focused viewport.");
        add("has_event", {Entity, String}, Bool, immediate, "Whether the entity implements the named event.");
        add("trigger_event", {Entity, String}, Bool, NativeCategory::Suspending,
            "Invokes the named entity event with typed arguments and waits for it to finish.", true);
        add("interact", {Actor, Entity, String}, Bool, NativeCategory::Suspending,
            "Approaches a room target when applicable, then invokes its event with typed arguments.", true);
        add("is_approaching", {Actor}, Bool, immediate, "Whether the actor has a pending interaction approach.");
        add("is_interacting", {Actor}, Bool, immediate, "Whether an interaction event is executing for the actor.");
        add("cancel_interaction", {Actor}, None, immediate, "Cancels the actor's pending and executing interactions.");
        // Position, visibility and interactivity.
        add("get_position", {Entity}, Vec2, immediate, "Room coordinates: an actor's ground point, an object's anchor.");
        add("get_depth", {Entity}, Float, immediate,
            "The depth a room actor, object or layer is drawn at: its ground y, an explicit depth, or a depth line's reference depth.");
        add("set_depth", {Entity, Float}, None, immediate,
            "Sets an explicit depth (a depth line's reference depth: the line moves with it). Room entities only.");
        add("set_position", {Entity, Vec2}, None, immediate, "Places the entity (an actor stops walking).");
        // Projection and appearance (Rooms.md, "Projection and appearance").
        add("get_parallax", {Entity}, Vec2, immediate, "How far a room actor, object or layer follows the camera, per axis (1: normally).");
        add("set_parallax", {Entity, Vec2}, None, immediate,
            "Sets the parallax (-4 to 4 per axis; 0: fixed on the screen, 0.5: half as far, 1.5: further). Room entities only.");
        add("get_zoom_factor", {Entity}, Float, immediate, "How strongly a room actor, object or layer follows the camera zoom.");
        add("set_zoom_factor", {Entity, Float}, None, immediate,
            "Sets the zoom factor (0 to 4): the entity is zoomed by the camera zoom to this power. Room entities only.");
        add("get_opacity", {Entity}, Float, immediate, "The entity's opacity, from 0 (transparent) to 1.");
        add("get_opacity", {Interface}, Float, immediate, "The opacity of the whole interface, from 0 (transparent) to 1.");
        add("set_opacity", {Interface, Float}, None, immediate,
            "Sets the opacity of the whole interface (0 to 1), ending a fade; its visibility, picking and modality stay.");
        add("set_opacity", {Entity, Float}, None, immediate,
            "Sets the opacity (0 to 1); visibility is unchanged, a transparent entity is not picked.");
        add("get_tint", {Entity}, String, immediate, "The colour the entity's artwork is multiplied by, as \"#RRGGBB\".");
        add("set_tint", {Entity, String}, None, immediate, "Tints the entity's artwork (\"#RRGGBB\"; \"#FFFFFF\" for none).");
        for (const auto target : {Actor, Object, Layer}) {
            add("get_rotation", {target}, Float, immediate, "The rotation in degrees clockwise, from 0 up to 360.");
            add("set_rotation", {target, Float}, None, immediate,
                "Turns the artwork clockwise around its anchor (degrees): an actor's ground point, never its position, facing or path.");
        }
        for (const auto target : {Object, Layer}) {
            add("is_flipped_x", {target}, Bool, immediate, "Whether the artwork is mirrored horizontally.");
            add("set_flip_x", {target, Bool}, None, immediate, "Mirrors the artwork horizontally around its anchor.");
            add("is_flipped_y", {target}, Bool, immediate, "Whether the artwork is mirrored vertically.");
            add("set_flip_y", {target, Bool}, None, immediate, "Mirrors the artwork vertically around its anchor (not text).");
        }
        // Light maps (Rooms.md, "Light maps").
        add("get_light_map", {}, String, immediate, "The active room's selected light map (\"\": none, neutral white light).");
        add("set_light_map", {String}, None, immediate,
            "Selects one of the active room's light maps by name (\"\" for none); an unknown name is an error.");
        for (const auto target : {Actor, Object, Layer}) {
            add("is_light_map_enabled", {target}, Bool, immediate, "Whether the room's light map lights the room entity.");
            add("set_light_map_enabled", {target, Bool}, None, immediate,
                "Lets the room's light map light the room entity, or not (its tint is unchanged).");
        }
        // Perspective (Rooms.md, "Perspective").
        for (const auto target : {Actor, Object, Layer}) {
            add("is_perspective_scaling", {target}, Bool, immediate, "Whether the room's scale map scales the room entity.");
            add("set_perspective_scaling", {target, Bool}, None, immediate,
                "Lets the room's scale map scale the room entity, or not (an actor's walking speed is unchanged).");
        }
        add("is_visible", {Entity}, Bool, immediate, "Whether the entity is drawn.");
        add("set_visible", {Entity, Bool}, None, immediate, "Shows or hides the entity for rendering and hit testing.");
        add("is_interactive", {Entity}, Bool, immediate, "Whether the entity can be hit tested when visible.");
        add("set_interactive", {Entity, Bool}, None, immediate, "Changes hit-test eligibility independently of visibility.");
        // Direction.
        add("get_direction", {Actor}, direction, immediate, "The direction the actor faces.");
        add("get_interaction_direction", {Entity}, direction, immediate, "The direction an actor faces to interact with the entity.");
        add("set_direction", {Actor, direction}, None, immediate,
            "Turns the actor; its animation must have a clip for the direction (a walk stops).");
        // Animation.
        // Without a channel: the base channel (Animation.md, "Playback channels").
        add("get_animation", {Entity}, String, immediate, "The current logical animation on the base channel.");
        add("get_animation", {Entity, String}, String, immediate,
            "The logical animation on a channel (\"\" if none was ever played there).");
        add("play_animation", {Entity, String}, Operation, NativeCategory::Background,
            "Plays a logical animation and returns its playback, which wait() can wait for (not a looping one).");
        add("play_animation", {Entity, String, String}, Operation, NativeCategory::Background,
            "Plays a logical animation on a channel; the most recently started channel wins what it animates.");
        add("stop_animation", {Entity}, None, immediate, "Stops the playback (waiters of it are cancelled).");
        add("stop_animation", {Entity, String}, None, immediate,
            "Stops the playback on a channel, removing what it contributes (waiters are cancelled).");
        add("pause_animation", {Entity}, None, immediate, "Pauses the playback; walking goes on.");
        add("pause_animation", {Entity, String}, None, immediate, "Pauses the playback on a channel; it keeps its pose.");
        add("resume_animation", {Entity}, None, immediate, "Resumes a paused playback.");
        add("resume_animation", {Entity, String}, None, immediate, "Resumes a paused playback on a channel.");
        // Playback speed (Animation.md, "Playback speed"): a multiplier of the clip's authored
        // rate, 0.001 to 1000, kept by the channel across animations.
        add("get_animation_speed", {Entity}, Float, immediate, "The playback speed of the base channel (1.0: as authored).");
        add("get_animation_speed", {Entity, String}, Float, immediate, "The playback speed of a channel.");
        add("set_animation_speed", {Entity, Float}, None, immediate,
            "Sets the base channel's playback speed (0.001 to 1000); nothing restarts or pauses.");
        add("set_animation_speed", {Entity, Float, String}, None, immediate,
            "Sets a channel's playback speed (0.001 to 1000); the channel keeps it for later animations.");
        // Movement.
        add("walk_to", {Actor, Vec2}, None, NativeCategory::Suspending,
            "Walks to the nearest reachable point of the destination and waits until the actor arrives.");
        add("force_walk_to", {Actor, Vec2}, None, NativeCategory::Suspending,
            "Walks in a straight line to the destination, ignoring the walkable areas, and waits until the actor arrives.");
        add("walk_to_entity", {Actor, Entity}, None, NativeCategory::Suspending,
            "Waits for the actor to approach the target's authored interaction point and apply its optional facing.");
        add("stop_walking", {Actor}, None, immediate, "Stops the actor where it is (a coroutine waiting for the walk is cancelled).");
        add("is_walking", {Actor}, Bool, immediate, "Whether the actor is walking.");
        // Scale and speed.
        add("get_scale", {Entity}, Vec2, immediate, "The entity's manual scale, per axis.");
        add("set_scale", {Entity, Float}, None, immediate, "Sets the manual scale of both axes (0.001 to 1000).");
        add("set_scale", {Entity, Vec2}, None, immediate, "Sets the manual scale of each axis (0.001 to 1000; flip instead of negative).");
        add("get_effective_scale", {Entity}, Vec2, immediate,
            "The manual scale times the room's perspective scale where the room entity takes part (else the manual scale).");
        add("get_walk_speed", {Actor}, Float, immediate, "Walking speed in room pixels per second at perspective scale 1.");
        add("set_walk_speed", {Actor, Float}, None, immediate, "Sets the walking speed (also of a walk in progress).");
        // Camera.
        add("get_camera_position", {}, Vec2, immediate, "The centre of the camera view, in room coordinates.");
        add("set_camera_position", {Vec2}, None, immediate,
            "Moves the camera at once (kept inside its bounds); stops following and a camera movement.");
        add("get_camera_zoom", {}, Float, immediate, "The camera zoom.");
        add("set_camera_zoom", {Float}, None, immediate, "Sets the zoom at once (clamped to the camera's limits); stops a zoom.");
        add("set_camera_target", {Actor}, None, immediate,
            "The camera follows this actor (centred on it now, then with its smoothing and dead zone); stops a camera movement.");
        add("clear_camera_target", {}, None, immediate, "The camera stops following; it stays where it is.");
        add("get_camera_smoothing", {}, Float, immediate, "How quickly the camera follows its target (0: at once).");
        add("set_camera_smoothing", {Float}, None, immediate,
            "How quickly the camera follows: 0 at once; larger is quicker (the part of the distance left after t seconds is exp(-smoothing t)).");
        add("get_camera_dead_zone", {}, Vec2, immediate, "The half width and height of the dead zone, in virtual-screen pixels.");
        add("set_camera_dead_zone", {Vec2}, None, immediate,
            "The followed actor moves freely within this half width and height (virtual-screen pixels) of the centre; 0 turns an axis off.");
        {
            const NativeType easing(Enum, "Easing");
            const auto suspending = NativeCategory::Suspending;
            // Animated properties (Adventure.md, "Animated properties").
            for (const auto target : {Entity, Interface}) {
                add("move_to", {target, Vec2, Float}, None, suspending,
                    "Moves the entity in a straight line to this position over this many seconds (evenly): no walking, "
                    "path, facing or animation; an actor stops walking. Waits until it arrives.");
                add("move_to", {target, Vec2, Float, easing}, None, suspending, "The same, with this easing.");
                add("fade_to", {target, Float, Float}, None, suspending,
                    target == Interface ? "Changes the opacity of the whole interface (0 to 1) over this many seconds; "
                                          "its visibility stays. Waits until it arrives."
                                        : "Changes the opacity (0 to 1) over this many seconds; visibility and picking rules "
                                          "stay those of set_opacity. Waits until it arrives.");
                add("fade_to", {target, Float, Float, easing}, None, suspending, "The same, with this easing.");
            }
            for (const auto target : {Actor, Object, Layer}) {
                add("rotate", {target, Float, Float}, None, suspending,
                    "Turns the artwork by this many degrees (positive: clockwise; 720 is two turns) over this many seconds. "
                    "Waits until it is done.");
                add("rotate", {target, Float, Float, easing}, None, suspending, "The same, with this easing.");
            }
            for (const auto scale : {Float, Vec2}) {
                add("scale_to", {Entity, scale, Float}, None, suspending,
                    "Changes the manual scale (one number for both axes, or x and y; 0.001 to 1000) over this many seconds; "
                    "perspective scaling stays separate. Waits until it arrives.");
                add("scale_to", {Entity, scale, Float, easing}, None, suspending, "The same, with this easing.");
            }
            add("tint_to", {Entity, String, Float}, None, suspending,
                "Changes the tint to this colour (\"#RRGGBB\") over this many seconds. Waits until it arrives.");
            add("tint_to", {Entity, String, Float, easing}, None, suspending, "The same, with this easing.");
            add("move_camera_to", {Vec2, Float}, None, suspending,
                "Moves the camera to this position over this many seconds (evenly); stops following. Waits until it arrives.");
            add("move_camera_to", {Vec2, Float, easing}, None, suspending, "The same, with this easing.");
            add("zoom_camera_to", {Float, Float}, None, suspending,
                "Changes the zoom to this value over this many seconds (evenly); following goes on. Waits until it is done.");
            add("zoom_camera_to", {Float, Float, easing}, None, suspending, "The same, with this easing.");
        }
        add("get_screen_width", {}, Int, immediate, "Width of the configured virtual screen.");
        add("get_screen_height", {}, Int, immediate, "Height of the configured virtual screen.");
        add("get_screen_size", {}, Vec2, immediate, "Dimensions of the configured virtual screen.");
        add("get_width", {Entity}, Int, immediate, "Width of the current unscaled artwork.");
        add("get_height", {Entity}, Int, immediate, "Height of the current unscaled artwork.");
        add("get_size", {Entity}, Vec2, immediate, "Dimensions of the current unscaled artwork.");
        add("get_hotspot", {Entity}, Vec2, immediate, "The artwork-local anchor of the current artwork.");
        // Sounds (playback handles of the game's named recordings).
        const NativeCategory suspending = NativeCategory::Suspending;
        add("play_sound", {String}, Sound, NativeCategory::Background, "Plays a recording once on the effects bus; returns its playback.");
        add("play_sound", {String, Bool}, Sound, NativeCategory::Background, "Plays a recording, looping if asked; returns its playback.");
        add("stop_sound", {Sound}, None, immediate, "Stops the playback (its waits complete).");
        add("pause_sound", {Sound}, None, immediate, "Pauses the playback (its waits keep waiting).");
        add("resume_sound", {Sound}, None, immediate, "Resumes a paused playback.");
        add("is_playing", {Sound}, Bool, immediate, "Whether the playback is playing (not paused, not ended).");
        add("is_paused", {Sound}, Bool, immediate, "Whether the playback is paused.");
        add("set_volume", {Sound, Float}, None, immediate, "The playback's own volume, 0 to 1.");
        add("get_volume", {Sound}, Float, immediate, "The playback's own volume (0 once it ended).");
        add("set_volume", {audioBus, Float}, None, immediate, "A bus volume, 0 to 1 (MASTER applies to every bus).");
        add("get_volume", {audioBus}, Float, immediate, "A bus volume.");
        add("set_pan", {Sound, Float}, None, immediate, "The playback's balance: -1 left, 0 as recorded, 1 right.");
        add("get_pan", {Sound}, Float, immediate, "The playback's balance (0 once it ended).");
        add("wait", {Sound}, None, suspending, "Waits until the playback ends (plays out or is stopped).");
        // Music: one logical, looping track on the music bus (the session's).
        add("play_music", {String}, None, immediate, "Plays a track (looping); the current track again does nothing.");
        add("play_music", {String, Float}, None, immediate, "Fades a track in, crossfading from the current one, over this many seconds.");
        add("stop_music", {}, None, immediate, "Stops the music.");
        add("stop_music", {Float}, None, immediate, "Fades the music out over this many seconds.");
        add("pause_music", {}, None, immediate, "Pauses the music (and its fades).");
        add("resume_music", {}, None, immediate, "Resumes paused music.");
        add("restart_music", {}, None, immediate, "Plays the current track again from the beginning.");
        add("get_music", {}, String, immediate, "The current track, or \"\" without one.");
        add("is_music_paused", {}, Bool, immediate, "Whether the music is paused.");
        // Speech.
        add("say", {Entity, String}, None, suspending, "The entity says the line and waits until it ends.");
        add("say", {Entity, String, Float}, None, suspending, "The entity says the line for this many seconds and waits.");
        add("say", {String}, None, suspending, "Shows the line without a speaker and waits until it ends.");
        add("say", {String, Float}, None, suspending, "Shows the line without a speaker for this many seconds and waits.");
        add("say", {Entity, String, String}, None, suspending, "The entity says the line with a recorded voice (an audio id) and waits.");
        add("say", {String, String}, None, suspending, "Shows the line without a speaker with a recorded voice and waits.");
        add("set_speech_text_enabled", {Bool}, None, immediate, "Whether lines that start from now on show their text.");
        add("is_speech_text_enabled", {}, Bool, immediate, "Whether lines show their text.");
        add("set_speech_voice_enabled", {Bool}, None, immediate, "Whether lines that start from now on play their recorded voice.");
        add("is_speech_voice_enabled", {}, Bool, immediate, "Whether lines play their recorded voice.");
        add("skip_speech", {}, None, immediate, "Ends every line spoken now (their say() calls continue).");
        add("skip_speech", {Entity}, None, immediate, "Ends the entity's line (its say() call continues).");
        add("is_speaking", {}, Bool, immediate, "Whether any line is spoken now.");
        add("is_speaking", {Entity}, Bool, immediate, "Whether the entity is speaking.");
        add("set_speech_speed", {Float}, None, immediate, "Characters per second for lines that start from now on.");
        add("get_speech_speed", {}, Float, immediate, "Characters per second of automatically timed lines.");
        add("set_speech_auto_advance", {Bool}, None, immediate, "Whether lines that start from now on end by themselves.");
        add("get_speech_auto_advance", {}, Bool, immediate, "Whether lines end by themselves.");
        add("set_speech_color", {Entity, String}, None, immediate, "The entity's speech colour (\"#RRGGBB\" or \"#RRGGBBAA\").");
        add("get_speech_color", {Entity}, String, immediate, "The entity's speech colour.");
        add("set_speech_outline_color", {Entity, String}, None, immediate, "The entity's speech outline colour.");
        add("get_speech_outline_color", {Entity}, String, immediate, "The entity's speech outline colour.");
        add("set_speech_outline_width", {Entity, Int}, None, immediate, "The entity's speech outline width (0 to 32 pixels).");
        add("get_speech_outline_width", {Entity}, Int, immediate, "The entity's speech outline width.");
        add("set_speech_font", {Entity, String}, None, immediate, "The entity's speech font (a game font id).");
        add("get_speech_font", {Entity}, String, immediate, "The entity's speech font.");
        add("set_speech_offset", {Entity, Vec2}, None, immediate, "Speech stands at the entity's origin plus this offset.");
        add("get_speech_offset", {Entity}, Vec2, immediate, "The explicit speech offset, or vec2(0, 0) without one.");
        add("has_speech_offset", {Entity}, Bool, immediate, "Whether the entity's speech uses an explicit offset.");
        add("clear_speech_offset", {Entity}, None, immediate, "Speech stands above the entity's artwork again.");
        add("set_speech_position", {Entity, Vec2, speechSpace}, None, immediate, "The entity's speech stands at this room or screen point.");
        add("clear_speech_position", {Entity}, None, immediate, "The entity's speech follows the entity again.");
        add("set_narration_position", {Vec2, speechSpace}, None, immediate, "Lines without a speaker stand at this room or screen point.");
        add("clear_narration_position", {}, None, immediate, "Lines without a speaker stand at the default screen point again.");
        // Text objects (objects authored with a text appearance).
        add("get_text", {Object}, String, immediate, "The text a text object shows.");
        add("set_text", {Object, String}, None, immediate, "Changes the text a text object shows; it is laid out again at once.");
        add("get_text_font", {Object}, String, immediate, "The id of the game font a text object uses.");
        add("set_text_font", {Object, String}, None, immediate, "Changes the font of a text object to a declared game font.");
        add("get_text_color", {Object}, String, immediate, "The fill colour of a text object, as \"#RRGGBB\" or \"#RRGGBBAA\".");
        add("set_text_color", {Object, String}, None, immediate, "Changes the fill colour of a text object (\"#RRGGBB\" or \"#RRGGBBAA\").");
        add("get_text_outline_color", {Object}, String, immediate, "The outline colour of a text object.");
        add("set_text_outline_color", {Object, String}, None, immediate, "Changes the outline colour of a text object.");
        add("get_text_outline_width", {Object}, Int, immediate, "The outline width of a text object in pixels (0: none).");
        add("set_text_outline_width", {Object, Int}, None, immediate, "Changes the outline width of a text object (0 to 32 pixels).");
        add("get_text_max_width", {Object}, Float, immediate, "The width a text object wraps at (0: no wrapping).");
        add("set_text_max_width", {Object, Float}, None, immediate, "Changes the width a text object wraps at (0: no wrapping).");
        add("get_text_line_spacing", {Object}, Float, immediate, "Extra pixels between the lines of a text object.");
        add("set_text_line_spacing", {Object, Float}, None, immediate, "Changes the extra pixels between the lines of a text object.");
        add("get_text_horizontal_alignment", {Object}, horizontal, immediate, "How a text object is aligned on its position, horizontally.");
        add("set_text_horizontal_alignment", {Object, horizontal}, None, immediate, "Aligns a text object's lines and block horizontally.");
        add("get_text_vertical_alignment", {Object}, vertical, immediate, "How a text object is aligned on its position, vertically.");
        add("set_text_vertical_alignment", {Object, vertical}, None, immediate, "Aligns a text object's block vertically on its position.");
        add("set_interface", {Item, Interface}, None, immediate, "Place the item in a scene, or detach it with None.");
        add("load_interface", {String}, Interface, immediate, "Loads the interface (running its init()) unless it is loaded; returns it.");
        add("unload_interface", {Interface}, None, NativeCategory::Suspending, "Destroys the interface (after its exit()); waits until it is gone.");
        add("get_interface", {Item}, Interface, immediate, "The item's assigned interface, or None.");
        add("get_interface", {String}, Interface, immediate, "Find a persistent interface scene by id.");
        add("get_interface_object", {Interface, String}, Object, immediate, "Find an object in the given interface.");
        add("get_interface_layer", {Interface, String}, Layer, immediate, "Find a scenery layer in the given interface.");
        add("is_valid", {Interface}, Bool, immediate, "Whether the interface is live in this session.");
        add("get_position", {Interface}, Vec2, immediate, "Origin of the scene in virtual screen coordinates.");
        add("set_position", {Interface, Vec2}, None, immediate, "Set the virtual-screen origin of the interface.");
        add("is_visible", {Interface}, Bool, immediate, "Read the interface visibility.");
        add("set_visible", {Interface, Bool}, None, immediate, "Change the interface visibility.");
        add("is_modal", {Interface}, Bool, immediate, "Read the interface modality.");
        add("set_modal", {Interface, Bool}, None, immediate, "Change the interface modality.");
        add("get_order", {Interface}, Int, immediate, "Read the interface stacking order (higher is in front).");
        add("set_order", {Interface, Int}, None, immediate, "Change the interface stacking order (higher is in front).");
        add("has_event", {Interface, String}, Bool, immediate, "Whether the interface implements the given handler.");
        add("trigger_event", {Interface, String}, Bool, NativeCategory::Suspending, "Invoke an interface handler with typed arguments and await it.", true);
        return result;
    }();
    return interface;
}

} // namespace schuimm::adventure
