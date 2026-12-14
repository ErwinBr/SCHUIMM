# The game's lifecycle, written as scripts: the engine starts the game with start_game() and
# carries out the room transitions, fades and interface loading these functions ask for.

var touring: bool = False    # The graphical smoke run (auto_tour): rooms run their smoke().

# Animation events counted by their handlers (the puppet's wave, the courtyard door, the orb).
var wave_peaks: int = 0
var waves_done: int = 0
var doors_unlatched: int = 0
var orb_flashes: int = 0


# The smoke run's assertions: a failed one prints "CHECK FAILED", which fails the ctest run
# (Tests/Platform/CMakeLists.txt) while the tour goes on.
func check(ok: bool, what: string):
	if ok:
		print("tour: ok, " + what)
	else:
		print("tour: CHECK FAILED, " + what)


# The orb (Items/Orb): its animation, whether it is held and shown.
func describe_orb() -> string:
	return get_animation(orb) + ", held " + str(has_inventory(orb)) + ", visible " + str(is_visible(orb))


# The engine calls this once when the game starts: no room is entered yet.
func start_game():
	set_visible(verb_bar, False)
	# The courtyard plays the same theme, so starting a game does not interrupt it.
	play_music("courtyard_theme", 1.0)
	spawn session_clock()
	load_interface("main_menu")
	fade_in(main_menu, 0.6)


# The main menu's "New game", and the smoke run's first step.
func new_game():
	if is_valid(main_menu):
		fade_out(main_menu, 0.4)
	set_visible(verb_bar, True)
	change_room(courtyard, Transition.FADE)


# In a room's init(): the player stands in front of the door it came in through (the entry point
# of the transition), facing into the room. Without an entry point the authored position stays.
func place_at_entry(character: actor):
	var door = get_entry_point()
	if not is_valid(door) or not has_interaction_position(door):
		return
	set_position(character, get_interaction_position(door))
	set_direction(character, Direction.SOUTH)


# Leaving through a door: it swings open while the room fades out, and the player's line stays
# on screen during the fade (the room fade never covers speech). This handler belongs to the
# room, so it ends when the room is left.
func go_through(door: object, target: room, entry: string, line: string):
	play_animation(door, "open")
	spawn say(player(), line)
	change_room(target, entry)


# Esc: the menu with Resume, Save game, Load game, Restart and Quit. The game pauses behind it:
# walks, animations, speech, sounds and room scripts wait, while the music, the beacon in the
# courtyard (not pauseable) and the menu itself go on. Restart and Quit need no resume. The
# game is pictured before the menu shows: a save made from the menu gets that picture.
#
# The menu slides down into place while it fades in, and back up while it fades out: two
# animated properties of the interface at once (move_to, fade_in). Its panel, title and buttons
# overlap, and fade as one picture. The menu is not pauseable, so it moves during the pause,
# while the room's pauseable entities and their operations wait behind it.
func toggle_pause_menu():
	if is_valid(pause_menu):
		resume_game()
		spawn slide_pause_menu(vec2(200, 35))
		fade_out(pause_menu, 0.2)
		unload_interface(pause_menu)
	else:
		pause_game()
		play_sound("clang")
		menu_preview = capture_thumbnail()
		load_interface("pause_menu")
		set_position(pause_menu, vec2(200, 35))
		spawn slide_pause_menu(vec2(200, 75))
		fade_in(pause_menu, 0.2)


func slide_pause_menu(to: vec2):
	if is_valid(pause_menu):
		move_to(pause_menu, to, 0.2, Easing.EASE_OUT)


# I (and Shift+I for a 96 x 96 box): a thumbnail of the game as it is now, without the cursor,
# shown on two objects of the preview panel; the small one at a size of its own. The capture
# comes first, so the panel is not in it. Showing a new capture replaces the old one.
func show_preview(width: int, height: int):
	var shot: image
	if width == 0:
		shot = capture_thumbnail()
	else:
		shot = capture_thumbnail(width, height)
	if not is_valid(preview):
		load_interface("preview")
		fade_in(preview, 0.2)
	set_image(preview_large, shot)
	set_image(preview_small, shot, vec2(56, 32))
	set_text(preview_size, str(get_image_width(shot)) + "x" + str(get_image_height(shot)))
	print("preview: " + str(get_image_width(shot)) + "x" + str(get_image_height(shot)))


# The preview's Close button: the objects show their own (empty) artwork again, then the panel goes.
func close_preview():
	if not is_valid(preview):
		return
	fade_out(preview, 0.2)
	reset_image(preview_large)
	reset_image(preview_small)
	unload_interface(preview)


# Tab: the rooms in turn (the hall and the street can only be reached this way).
func next_room() -> room:
	var current = get_current_room()
	if current == courtyard:
		return hall
	if current == hall:
		return garden
	if current == garden:
		return kitchen
	if current == kitchen:
		return street
	return courtyard


# The tour saves itself to a file and loads it again. The save keeps the rest of the tour (this
# coroutine waits in save_game()), so after the load the tour goes on from there, as it did after
# saving. The marker save tells the two apart: it is deleted before loading, and files on disk
# are not part of a save. The save "tour" stays for ActorDemo --load tour; the hall's
# "tour_hall" for ActorDemo --load tour_hall.
func save_and_load_tour():
	save_and_load("tour", "Tour: the street")


func save_and_load(name: string, title: string):
	var marked: bool = save_game("tour_marker", "Tour marker")
	if save_game(name, title) and has_save("tour_marker"):
		var deleted: bool = delete_save("tour_marker")
		print("tour: saved, loading the save")
		var loaded: bool = load_game(name)
		print("tour: the save could not be loaded: " + get_save_error())
		return
	print("tour: continued after loading the save")


# ActorDemo --auto starts this: a tour through the menu, the rooms (by their doors), the
# inventory, the pause menu with a thumbnail preview while paused. It ends the game, so the smoke
# run ends when the tour does. The tour pauses the game itself, so its steps run in a coroutine
# that is not pauseable (spawned children keep that).
func auto_tour():
	touring = True
	var tour: coroutine = spawn tour_steps()
	set_pauseable(tour, False)


func tour_steps():
	wait(1.0)
	new_game()
	wait(2.0)
	spawn trigger_event(courtyard_kitchen_door, "use")
	wait(3.0)
	# The door's "unlatch" event (frame 4 of its opening) clicked before the room faded out.
	check(doors_unlatched == 1, "the courtyard door unlatched once")
	toggle_inventory()
	wait(1.0)
	toggle_inventory()
	spawn trigger_event(kitchen_garden_door, "use")
	wait(2.5)
	change_room(hall)
	wait(1.0)
	# Saved while the rigged puppet walks (base), waves (gesture), looks surprised (face) and
	# has its blinking paused: all four channels continue after loading.
	hall_tour()
	change_room(street)
	wait(2.0)
	# Saved at night, in the middle of the courier's forced entrance (a walk the save continues)
	# and of the camera cinematic: following the courier while zooming in (both continue).
	street_key(Key.DIGIT_3)
	street_key(Key.DIGIT_9)
	# Animated properties too: the save keeps them half way.
	var sign_rotation: float = get_rotation(inn_sign)
	var ghost_size: vec2 = get_scale(ghost)
	street_transforms_done = 0
	street_key(Key.COMMA)
	# The busy cursor (an animated cursor) is saved turning; the orb comes along from the hall.
	toggle_busy_cursor()
	wait(0.8)
	print("tour: before saving, " + describe_street())
	print("tour: before saving, " + camera_text())
	save_and_load_tour()
	print("tour: after loading, " + describe_street())
	print("tour: after loading, " + camera_text())
	check(get_cursor() == "busy", "the busy cursor is selected after loading")
	check(has_inventory(orb) and get_animation(orb) == "glow", "the orb glows in the street: " + describe_orb())
	check(orb_flashes == 1, "the orb flashed once in the hall")
	# The loaded cinematic finishes (about 3.7 s are left): it zooms out while it moves, then
	# follows the visitor.
	wait(4.5)
	check(street_transforms_done == 5, "the street's transforms ended after loading: " + str(street_transforms_done))
	check(get_rotation(inn_sign) == sign_rotation, "the inn sign turned once, to where it was")
	check(get_scale(ghost) == ghost_size, "the ghost is its own size again")
	# Again, and the pause menu comes in the middle of it: the street's operations wait.
	street_key(Key.COMMA)
	wait(0.5)
	toggle_pause_menu()
	var paused_rotation: float = get_rotation(inn_sign)
	wait(0.3)
	# (The host's relaunch every few seconds restores the game unpaused, as every load does; the
	# sign must wait only while the game is still paused.)
	check(not is_game_paused() or get_rotation(inn_sign) == paused_rotation, "the inn sign waits under the pause menu")
	# The busy cursor turns on behind the menu while the game is paused.
	wait(0.2)
	show_preview(0, 0)
	wait(0.5)
	show_preview(96, 96)
	wait(0.5)
	close_preview()
	check(get_position(pause_menu) == vec2(200, 75), "the pause menu slid into place during the pause")
	toggle_pause_menu()
	wait(2.0)
	check(street_transforms_done == 10, "the street's transforms ended after the pause: " + str(street_transforms_done))
	check(get_rotation(inn_sign) == sign_rotation, "the inn sign turned once more, to where it was")
	toggle_busy_cursor()
	check(get_cursor() != "busy", "the busy cursor is put away")
	print("tour: done")
	quit_game()
