# The point-and-click policy of this game. The engine supplies input, picking and approaches.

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


func mouse_over_changed(target: entity):
	if is_valid(selected_item):
		set_cursor(selected_item)
	elif selected_verb != Verb.WALK and is_valid(target) and target != get_actor("hero"):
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


func choose_interface_verb(scene: interface, target: entity) -> bool:
	if not is_valid(target):
		return False
	if target == get_interface_object(scene, "walk"):
		choose_verb(Verb.WALK)
	elif target == get_interface_object(scene, "look"):
		choose_verb(Verb.LOOK)
	elif target == get_interface_object(scene, "use"):
		choose_verb(Verb.USE)
	elif target == get_interface_object(scene, "talk"):
		choose_verb(Verb.TALK)
	else:
		return False
	return True


func toggle_verb_coin():
	if is_visible(get_interface("inventory")):
		return
	var scene = get_interface("verb_coin")
	if is_visible(scene):
		set_visible(scene, False)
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
	set_position(scene, point)
	set_visible(scene, True)


func mouse_pressed(button: MouseButton, position: vec2, target: entity):
	var inventory = get_interface("inventory")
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

	var bar = get_interface("verb_bar")
	if button == MouseButton.LEFT:
		var coin = get_interface("verb_coin")
		if is_visible(coin):
			set_visible(coin, False)
			if choose_interface_verb(coin, target):
				return
		if target == get_interface_object(bar, "bag"):
			toggle_inventory()
			return
		if choose_interface_verb(bar, target):
			return

	var hero: actor = get_actor("hero")
	if not is_valid(hero) or is_interacting(hero):
		return
	if button == MouseButton.RIGHT:
		if is_valid(selected_item):
			deselect_item()
		else:
			cycle_verb()
		return
	if button != MouseButton.LEFT:
		return

	if is_valid(selected_item) and is_valid(target) and target != hero:
		var tool = selected_item
		deselect_item()
		if not interact(hero, target, "use_with", tool):
			print("That doesn't work here.")
		return

	cancel(demonstration_task)
	if selected_verb == Verb.WALK or not is_valid(target) or target == hero:
		cancel_interaction(hero)
		if get_walk_speed(hero) > 0:
			walk_to(hero, position)
		return

	if selected_verb == Verb.LOOK:
		if not interact(hero, target, "look_at"):
			print("Nothing interesting.")
	elif selected_verb == Verb.USE:
		if not interact(hero, target, "use"):
			print("I don't know how to use that.")
	elif not interact(hero, target, "talk_to"):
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

	var hero: actor = get_actor("hero")
	if not is_valid(hero):
		return
	if key == Key.S:
		cancel(demonstration_task)
		cancel_interaction(hero)
		stop_walking(hero)
		return
	if is_interacting(hero):
		return
	if key == Key.C:
		cycle_verb()
	elif key == Key.F:
		var fan: object = get_object("fan")
		if is_valid(fan):
			# Direct event: the fan has an approach point, but this shortcut stays put.
			trigger_event(fan, "use")
	elif key == Key.M:
		var signal: object = get_object("signal")
		if is_valid(signal):
			trigger_event(signal, "move")
	elif key == Key.P:
		var control: object = get_object("demo_control")
		if is_valid(control):
			cancel(demonstration_task)
			cancel_interaction(hero)
			demonstration_task = spawn trigger_event(control, "demonstrate")
	elif key == Key.Z:
		if get_camera_zoom() >= 1.0:
			set_camera_zoom(0.666667)
		else:
			set_camera_zoom(1.0)
