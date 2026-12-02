# The game's lifecycle, written as scripts: the engine starts the game with start_game() and
# carries out the room transitions, fades and interface loading these functions ask for.

var touring: bool = False    # The graphical smoke run (auto_tour): rooms run their smoke().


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


# Esc: the menu with Resume, Restart and Quit. The game goes on behind it.
func toggle_pause_menu():
	if is_valid(pause_menu):
		fade_out(pause_menu, 0.2)
		unload_interface(pause_menu)
	else:
		load_interface("pause_menu")
		fade_in(pause_menu, 0.2)


# Tab: the rooms in turn (the hall can only be reached this way).
func next_room() -> room:
	var current = get_current_room()
	if current == courtyard:
		return hall
	if current == hall:
		return garden
	if current == garden:
		return kitchen
	return courtyard


# ActorDemo --auto starts this: a tour through the menu, the rooms (by their doors), the
# inventory and the pause menu. It ends the game, so the smoke run ends when the tour does.
func auto_tour():
	touring = True
	wait(1.0)
	new_game()
	wait(2.0)
	spawn trigger_event(courtyard_kitchen_door, "use")
	wait(3.0)
	toggle_inventory()
	wait(1.0)
	toggle_inventory()
	spawn trigger_event(kitchen_garden_door, "use")
	wait(2.5)
	change_room(hall)
	wait(1.0)
	toggle_pause_menu()
	wait(1.0)
	toggle_pause_menu()
	print("tour: done")
	quit_game()
