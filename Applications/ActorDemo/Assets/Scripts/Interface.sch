# The point-and-click policy of this game. The engine supplies input, picking and approaches.
# Scripts name authored entities by their ids: hero, verb_bar, coin_walk, fan and so on.

enum Verb:
	WALK
	LOOK
	USE
	TALK

var selected_verb: Verb = Verb.WALK
var demonstration_task: coroutine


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


func mouse_over_changed(target: entity):
	if is_valid(selected_item):
		set_cursor(selected_item)
	elif selected_verb != Verb.WALK and is_valid(target) and target != player():
		set_cursor("interact")
	else:
		set_cursor("default")


func choose_verb(verb: Verb):
	selected_verb = verb
	deselect_item()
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
	if is_visible(inventory):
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
	if is_visible(inventory):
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


func key_pressed(key: Key):
	if key == Key.B:
		toggle_inventory()
		return
	if key == Key.Q:
		toggle_verb_coin()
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
