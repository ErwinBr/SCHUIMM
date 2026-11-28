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
	if selected_verb != Verb.WALK and is_valid(target) and target != get_actor("hero"):
		set_cursor("interact")
	else:
		set_cursor("default")


func cycle_verb():
	if selected_verb == Verb.WALK:
		selected_verb = Verb.LOOK
	elif selected_verb == Verb.LOOK:
		selected_verb = Verb.USE
	elif selected_verb == Verb.USE:
		selected_verb = Verb.TALK
	else:
		selected_verb = Verb.WALK
	print("verb: " + verb_name(selected_verb))
	mouse_over_changed(get_mouse_over())


func mouse_pressed(button: MouseButton, position: vec2):
	var hero: actor = get_actor("hero")
	if not is_valid(hero) or is_interacting(hero):
		return
	if button == MouseButton.RIGHT:
		cycle_verb()
		return
	if button != MouseButton.LEFT:
		return

	cancel(demonstration_task)
	# Pick the point captured for this click, even if the pointer has moved since then.
	var target: entity = get_entity_at(position)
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
