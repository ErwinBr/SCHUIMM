# The point-and-click policy of this game. The engine supplies input, picking and approaches.
# Scripts name authored entities by their ids: hero, verb_bar, coin_walk, fan and so on.

enum Verb:
	WALK
	LOOK
	USE
	TALK

var selected_verb: Verb = Verb.WALK
var demonstration_task: coroutine

# How speech is presented: the player's choice (key T).
enum Presentation:
	TEXT_AND_VOICE
	TEXT_ONLY
	VOICE_ONLY

var presentation: Presentation = Presentation.TEXT_AND_VOICE


func verb_name(verb: Verb) -> string:
	if verb == Verb.WALK:
		return "walk"
	if verb == Verb.LOOK:
		return "look at"
	if verb == Verb.USE:
		return "use"
	return "talk to"


# The character the player controls: the courtyard's hero, or the visitor of the hall and garden.
func player() -> actor:
	if is_valid(hero):
		return hero
	return visitor


# Whether `target` is in the room (not an interface object or an inventory item).
func is_room_entity(target: entity) -> bool:
	return is_valid(target) and target == get_entity_at(get_mouse_position())


# The status line of the verb bar: an ordinary interface text object.
func update_status_line(target: entity):
	var text = verb_name(selected_verb)
	if is_valid(selected_item):
		text = "use " + get_name(selected_item) + " with"
	if is_room_entity(target) and target != player():
		text += " " + get_name(target)
	set_text(status_line, text)


# Y: the busy cursor, an animated cursor (Interface/busy.anim.json) that turns on its own clock,
# also while the game is paused. While it is shown, hovering keeps it.
var busy: bool = False


func toggle_busy_cursor():
	busy = not busy
	if busy:
		set_cursor("busy")
	else:
		mouse_over_changed(get_mouse_over())
	print("cursor: " + get_cursor())


func mouse_over_changed(target: entity):
	highlight_reply(target)
	update_status_line(target)
	if busy:
		set_cursor("busy")
	elif is_valid(selected_item):
		set_cursor(selected_item)
	elif selected_verb != Verb.WALK and is_valid(target) and target != player():
		set_cursor("interact")
	else:
		set_cursor("default")


func choose_verb(verb: Verb):
	selected_verb = verb
	deselect_item()
	update_status_line(get_mouse_over())
	print("verb: " + verb_name(verb))


func cycle_verb():
	if selected_verb == Verb.WALK:
		choose_verb(Verb.LOOK)
	elif selected_verb == Verb.LOOK:
		choose_verb(Verb.USE)
	elif selected_verb == Verb.USE:
		choose_verb(Verb.TALK)
	else:
		choose_verb(Verb.WALK)


# A verb button of the verb bar or the verb coin.
func choose_interface_verb(target: entity) -> bool:
	if not is_valid(target):
		return False
	if target == verb_walk or target == coin_walk:
		choose_verb(Verb.WALK)
	elif target == verb_look or target == coin_look:
		choose_verb(Verb.LOOK)
	elif target == verb_use or target == coin_use:
		choose_verb(Verb.USE)
	elif target == verb_talk or target == coin_talk:
		choose_verb(Verb.TALK)
	else:
		return False
	return True


func toggle_verb_coin():
	if inventory_open():
		return
	if is_visible(verb_coin):
		set_visible(verb_coin, False)
		return
	var point = get_mouse_screen_position() - vec2(50, 32)
	var limit = get_screen_size() - vec2(104, 64)
	if point.x < 0:
		point.x = 0
	elif point.x > limit.x:
		point.x = limit.x
	if point.y < 0:
		point.y = 0
	elif point.y > limit.y:
		point.y = limit.y
	set_position(verb_coin, point)
	set_visible(verb_coin, True)


func mouse_pressed(button: MouseButton, position: vec2, target: entity):
	# The save and load menu (Saves.sch) handles its own clicks.
	if is_valid(saves_menu):
		if button == MouseButton.LEFT and is_valid(target):
			saves_menu_click(target)
		return
	# An open menu (main or pause) takes every click: its buttons get them, the rest waits.
	if is_valid(main_menu) or is_valid(pause_menu):
		if button == MouseButton.LEFT and is_valid(target):
			trigger_event(target, "click")
		return

	# During a conversation this game lets clicks skip speech and choose replies, and nothing
	# else: the room and the verbs wait. Outside conversations speech is never skipped by a click.
	if in_conversation:
		if is_speaking():
			skip_speech()
		elif button == MouseButton.LEFT and is_valid(target) and is_visible(dialogue):
			trigger_event(target, "click")
		return

	if inventory_open():
		if button == MouseButton.RIGHT:
			deselect_item()
		elif button == MouseButton.LEFT:
			if not is_valid(target):
				toggle_inventory()
			else:
				var choice = as_item(target)
				if is_valid(choice):
					use_on_inventory(choice)
				else:
					trigger_event(target, "click")
		return

	if button == MouseButton.LEFT:
		if is_visible(verb_coin):
			set_visible(verb_coin, False)
			if choose_interface_verb(target):
				return
		if target == verb_bag:
			toggle_inventory()
			return
		if choose_interface_verb(target):
			return

	var character: actor = player()
	if not is_valid(character) or is_interacting(character):
		return
	if button == MouseButton.RIGHT:
		if is_valid(selected_item):
			deselect_item()
		else:
			cycle_verb()
		return
	if button != MouseButton.LEFT:
		return

	if is_valid(selected_item) and is_valid(target) and target != character:
		var tool = selected_item
		deselect_item()
		if not interact(character, target, "use_with", tool):
			print("That doesn't work here.")
		return

	cancel(demonstration_task)
	if selected_verb == Verb.WALK or not is_valid(target) or target == character:
		cancel_interaction(character)
		if get_walk_speed(character) > 0:
			walk_to(character, position)
		return

	if selected_verb == Verb.LOOK:
		if not interact(character, target, "look_at"):
			print("Nothing interesting.")
	elif selected_verb == Verb.USE:
		if not interact(character, target, "use"):
			print("I don't know how to use that.")
	elif not interact(character, target, "talk_to"):
		print("I can't talk to that.")


func mouse_scrolled(delta: vec2):
	set_camera_zoom(get_camera_zoom() + delta.y * 0.1)


func cycle_volume(bus: AudioBus, name: string):
	var volume = get_volume(bus)
	if volume > 0.75:
		volume = 0.5
	elif volume > 0.25:
		volume = 0.0
	else:
		volume = 1.0
	set_volume(bus, volume)
	print(name + " volume: " + str(volume))


func cycle_presentation():
	if presentation == Presentation.TEXT_AND_VOICE:
		presentation = Presentation.TEXT_ONLY
		print("speech: text only")
	elif presentation == Presentation.TEXT_ONLY:
		presentation = Presentation.VOICE_ONLY
		print("speech: voice only (lines without a recording still show their text)")
	else:
		presentation = Presentation.TEXT_AND_VOICE
		print("speech: text and voice")
	set_speech_text_enabled(presentation != Presentation.VOICE_ONLY)
	set_speech_voice_enabled(presentation != Presentation.TEXT_ONLY)


func key_pressed(key: Key):
	if key == Key.ESCAPE:
		if is_valid(saves_menu):
			close_saves_menu()
		elif not is_valid(main_menu):
			toggle_pause_menu()
		return
	# F5 and F9: quicksave and quickload (Saves.sch). With Shift they belong to the host (an
	# in-memory snapshot for debugging).
	if key == Key.F5 or key == Key.F9:
		if is_key_down(Key.LEFT_SHIFT) or is_key_down(Key.RIGHT_SHIFT):
			return
		if key == Key.F5:
			quicksave()
		else:
			quickload()
		return
	# I: a thumbnail preview, also while paused (input handlers are never paused).
	if key == Key.I:
		if is_valid(get_current_room()):
			if is_key_down(Key.LEFT_SHIFT) or is_key_down(Key.RIGHT_SHIFT):
				spawn show_preview(96, 96)
			else:
				spawn show_preview(0, 0)
		return
	# Y: the busy cursor, also while a menu holds the game.
	if key == Key.Y:
		toggle_busy_cursor()
		return
	if is_valid(main_menu) or is_valid(pause_menu) or is_valid(saves_menu):
		return
	# Tab and R: the rooms in turn, and the current room afresh.
	if key == Key.TAB:
		if not is_transitioning():
			change_room(next_room(), Transition.FADE)
		return
	if key == Key.R:
		if is_valid(get_current_room()) and not is_transitioning():
			change_room(get_current_room(), Transition.IMMEDIATE)
		return
	if key == Key.B:
		toggle_inventory()
		return
	if key == Key.A:
		set_speech_auto_advance(not get_speech_auto_advance())
		if get_speech_auto_advance():
			print("speech: lines end by themselves")
		else:
			print("speech: lines wait for a click during conversations, or K")
		return
	if key == Key.K:
		skip_speech()
		return
	if key == Key.T:
		cycle_presentation()
		return
	if key == Key.N:
		cycle_volume(AudioBus.MUSIC, "music")
		return
	if key == Key.E:
		cycle_volume(AudioBus.EFFECTS, "effects")
		return
	if key == Key.X:
		if get_music() == "":
			return
		if is_music_paused():
			resume_music()
			print("music: resumed")
		else:
			pause_music()
			print("music: paused")
		return
	if key == Key.Q:
		toggle_verb_coin()
		return
	# The street's keys (Street.sch), only while the street is the room.
	if street_key(key):
		return
	# The hall's keys (Hall.sch): the rigged puppet.
	if hall_key(key):
		return

	var character: actor = player()
	if not is_valid(character):
		return
	if key == Key.S:
		cancel(demonstration_task)
		cancel_interaction(character)
		stop_walking(character)
		return
	if is_interacting(character):
		return
	if key == Key.C:
		cycle_verb()
	elif key == Key.F:
		if is_valid(fan):
			# Direct event: the fan has an approach point, but this shortcut stays put.
			trigger_event(fan, "use")
	elif key == Key.M:
		if is_valid(signal):
			trigger_event(signal, "move")
	elif key == Key.P:
		if is_valid(demo_control):
			cancel(demonstration_task)
			cancel_interaction(character)
			demonstration_task = spawn trigger_event(demo_control, "demonstrate")
	elif key == Key.Z:
		if get_camera_zoom() >= 1.0:
			set_camera_zoom(0.666667)
		else:
			set_camera_zoom(1.0)
