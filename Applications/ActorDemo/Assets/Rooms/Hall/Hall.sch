# The hall's room script: the puppet, a rigged actor (Actors/Puppet), next to the walkers that
# use traditional sprite animations.
#
# The puppet plays clips on four channels at once. Each channel animates only the node
# properties its clip has tracks for, and per property the channel started last wins, base
# included. Keys (hall_key, called by Interface.sch):
#   1 wave (gesture; it ends with the arm up, and "release" drops it again), the coroutine waits
#     for the wave to end
#   2 bow or stand up (base; the bow holds its last pose)
#   3 squash and stretch (gesture: the root scaled differently along x and y)
#   4 swap the arms in front of and behind the body (gesture, loops; 4 again stops it)
#   5 spin the head twice (gesture: rotation past 360 degrees)
#   6 the face: surprised, sad, then none (face; the sad face also tilts the head, over the idle)
#   7 pause or resume the blinking (blink)     8 pause or resume the gesture (gesture)
#   9 stroll: walk across and back (base) while the other channels go on
#   U walk, wave and look surprised at once    0 everything back to idle
#   L the puppet says a line: "talk" plays on its speech channel (the mouth) while it walks,
#     waves and pulls faces; a second into the line "surprised" replaces the talking there,
#     and the line's end then leaves that alone
#   H the puppet's speed (base): normal, half, double    J the same for its gesture channel
#     (also while the gesture is paused: 8)
# The two striders walk squares (W starts and stops them; D: their speed). Their walk clips
# differ per direction in length and frame rate and mark each footfall with a "step" event
# (a sound). The left one keeps its step when it turns (preserve_phase); the right one starts
# each direction's clip over.
#   O the orb: into the inventory, then "activate" (waited for; its last frame flashes)
#   G animated properties, all at once (demonstrate_transforms): the visitor slides across and
#     back (it has no walk: move_to) while it turns twice and stretches; the puppet turns to and fro while it blinks (and
#     whatever else it does: the rig keeps animating, and its hit area turns with it); the left guard slides
#     across while it waves (move_to: no walking); the right one fades out and back; the right
#     lamp glows orange and white again. The tour saves in the middle of it.
#   V everything of G back at once (the setters end the operations)
# Click the puppet with Look: only its painted pixels count, wherever its arms are.

var gesture_paused: bool = False
var blink_paused: bool = False
var puppet_face: int = 0
var puppet_stroll_task: coroutine
var strider_task: coroutine
var strider_plain_task: coroutine
var striders_walking: bool = False
var strider_steps: int = 0
var strider_plain_steps: int = 0
var transforms_done: int = 0


# Normal, half, double, normal again.
func next_speed(speed: float) -> float:
	if speed == 1.0:
		return 0.5
	if speed == 0.5:
		return 2.0
	return 1.0


func speed_text(speed: float) -> string:
	if speed == 1.0:
		return ""
	return " x" + str(speed)


func describe_puppet() -> string:
	var text = "base " + get_animation(puppet) + speed_text(get_animation_speed(puppet))
	text += ", gesture " + get_animation(puppet, "gesture") + speed_text(get_animation_speed(puppet, "gesture"))
	if gesture_paused:
		text += " (paused)"
	text += ", speech " + get_animation(puppet, "speech")
	text += ", face " + get_animation(puppet, "face")
	text += ", blink " + get_animation(puppet, "blink")
	if blink_paused:
		text += " (paused)"
	text += ", at " + vec2_text(get_position(puppet)) + " walking " + str(is_walking(puppet))
	return text


func puppet_wave():
	wait(play_animation(puppet, "wave", "gesture"))
	print("hall: the wave ended, " + describe_puppet())


func puppet_stroll():
	force_walk_to(puppet, vec2(440, 300))
	force_walk_to(puppet, vec2(220, 300))
	set_direction(puppet, Direction.EAST)
	print("hall: the stroll ended, " + describe_puppet())


func start_puppet_stroll():
	cancel(puppet_stroll_task)
	puppet_stroll_task = spawn puppet_stroll()


# L: the line plays "talk" on the speech channel only; a second in, the designer's "surprised"
# replaces it there. The line owned only the playback it started, so its end leaves "surprised".
func puppet_line():
	spawn say(puppet, "I talk while I walk and wave.")
	wait(1.0)
	play_animation(puppet, "surprised", "speech")
	print("hall: surprised mid-line, " + describe_puppet())


func describe_striders() -> string:
	var text = "striders: " + get_animation(strider) + speed_text(get_animation_speed(strider))
	text += " " + str(strider_steps) + " steps, plain " + get_animation(strider_plain)
	return text + " " + str(strider_plain_steps) + " steps"


# The handler of both striders' "step" events (strider.sch).
func strider_step(walker: actor):
	if walker == strider:
		strider_steps += 1
	else:
		strider_plain_steps += 1
	play_sound("step")


# A square, again and again: east, north, west (the east clip mirrored), south. Each leg is a
# new walk, so a stride kept across a turn shows on the left strider only.
func strider_square(walker: actor, left: float):
	while True:
		force_walk_to(walker, vec2(left + 70, 345))
		force_walk_to(walker, vec2(left + 70, 300))
		force_walk_to(walker, vec2(left, 300))
		force_walk_to(walker, vec2(left, 345))


func toggle_striders():
	striders_walking = not striders_walking
	if not striders_walking:
		cancel(strider_task)
		cancel(strider_plain_task)
		stop_walking(strider)
		stop_walking(strider_plain)
	else:
		strider_task = spawn strider_square(strider, 380)
		strider_plain_task = spawn strider_square(strider_plain, 500)


# O: the orb comes into the inventory; once held, "activate" plays to its end (the coroutine
# waits for it, and the "flash" event on its last frame chimes), then the glow again.
func orb_key():
	if not has_inventory(orb):
		add_inventory(orb)
		print("hall: the orb, " + describe_orb())
		return
	spawn orb_activate()


func orb_activate():
	wait(play_animation(orb, "activate"))
	print("orb: activated, " + describe_orb())
	play_animation(orb, "glow")


# G: every animated property at once, each in its own coroutine.
func demonstrate_transforms():
	spawn visitor_turns()
	spawn puppet_turns()
	spawn guard_slides()
	spawn guard_fades()
	spawn lamp_glows()


func visitor_turns():
	spawn visitor_walks()
	spawn visitor_stretches()
	rotate(visitor, 720.0, 2.4, Easing.EASE_IN_OUT)
	scale_to(visitor, 2.0, 0.4)  # The walker's default scale.
	move_to(visitor, vec2(320, 300), 0.8, Easing.EASE_IN_OUT)
	transform_done("the visitor turned twice, rotation " + str(get_rotation(visitor)))


func visitor_walks():
	move_to(visitor, vec2(440, 300), 1.2, Easing.EASE_IN_OUT)


func visitor_stretches():
	scale_to(visitor, vec2(2.6, 1.6), 1.0, Easing.EASE_OUT)


func puppet_turns():
	rotate(puppet, -25.0, 0.6, Easing.EASE_OUT)
	rotate(puppet, 50.0, 1.0, Easing.EASE_IN_OUT)
	rotate(puppet, -25.0, 0.6, Easing.EASE_IN)
	transform_done("the puppet turned back, rotation " + str(get_rotation(puppet)))


func guard_slides():
	play_animation(guard_01, "wave")
	move_to(guard_01, vec2(300, 230), 1.2, Easing.EASE_IN_OUT)
	move_to(guard_01, vec2(180, 230), 1.2, Easing.EASE_IN_OUT)
	play_animation(guard_01, "idle")
	transform_done("the guard slid back")


func guard_fades():
	fade_to(guard_02, 0.15, 1.0)
	fade_to(guard_02, 1.0, 1.0, Easing.EASE_IN)
	transform_done("the guard is back, opacity " + str(get_opacity(guard_02)))


func lamp_glows():
	tint_to(lamp_right, "#FFA040", 1.2, Easing.EASE_OUT)
	tint_to(lamp_right, "#FFFFFF", 1.2)
	transform_done("the lamp glows white, tint " + get_tint(lamp_right))


func transform_done(what: string):
	transforms_done += 1
	print("hall: " + what)


# V: back at once; each setter ends its property's operation (the waiters are cancelled).
func reset_transforms():
	set_rotation(visitor, 0.0)
	set_scale(visitor, 2.0)
	set_rotation(puppet, 0.0)
	set_position(guard_01, vec2(180, 230))
	play_animation(guard_01, "idle")
	set_opacity(guard_02, 1.0)
	set_tint(lamp_right, "#FFFFFF")


func describe_transforms() -> string:
	var text = "visitor rotation " + str(get_rotation(visitor)) + " scale " + vec2_text(get_scale(visitor))
	text += ", puppet rotation " + str(get_rotation(puppet))
	text += ", guard at " + vec2_text(get_position(guard_01)) + " opacity " + str(get_opacity(guard_02))
	return text + ", lamp " + get_tint(lamp_right)


# The hall's keys. Returns whether the key was one of them (only while in the hall).
func hall_key(key: Key) -> bool:
	if not is_valid(puppet):
		return False
	if key == Key.DIGIT_1:
		spawn puppet_wave()
	elif key == Key.DIGIT_2:
		if get_animation(puppet) == "bow":
			play_animation(puppet, "idle")
		else:
			play_animation(puppet, "bow")
	elif key == Key.DIGIT_3:
		play_animation(puppet, "squash", "gesture")
	elif key == Key.DIGIT_4:
		if get_animation(puppet, "gesture") == "swap":
			stop_animation(puppet, "gesture")
		else:
			play_animation(puppet, "swap", "gesture")
	elif key == Key.DIGIT_5:
		play_animation(puppet, "spin", "gesture")
	elif key == Key.DIGIT_6:
		puppet_face = (puppet_face + 1) % 3
		if puppet_face == 1:
			play_animation(puppet, "surprised", "face")
		elif puppet_face == 2:
			play_animation(puppet, "sad", "face")
		else:
			stop_animation(puppet, "face")
	elif key == Key.DIGIT_7:
		blink_paused = not blink_paused
		if blink_paused:
			pause_animation(puppet, "blink")
		else:
			resume_animation(puppet, "blink")
	elif key == Key.DIGIT_8:
		gesture_paused = not gesture_paused
		if gesture_paused:
			pause_animation(puppet, "gesture")
		else:
			resume_animation(puppet, "gesture")
	elif key == Key.DIGIT_9:
		start_puppet_stroll()
	elif key == Key.U:
		start_puppet_stroll()
		spawn puppet_wave()
		puppet_face = 1
		play_animation(puppet, "surprised", "face")
	elif key == Key.L:
		spawn puppet_line()
	elif key == Key.H:
		set_animation_speed(puppet, next_speed(get_animation_speed(puppet)))
	elif key == Key.J:
		set_animation_speed(puppet, next_speed(get_animation_speed(puppet, "gesture")), "gesture")
	elif key == Key.W:
		toggle_striders()
		print("hall: " + describe_striders())
	elif key == Key.D:
		var speed = next_speed(get_animation_speed(strider))
		set_animation_speed(strider, speed)
		set_animation_speed(strider_plain, speed)
		print("hall: " + describe_striders())
	elif key == Key.O:
		orb_key()
	elif key == Key.G:
		demonstrate_transforms()
		print("hall: transforms, " + describe_transforms())
		return True
	elif key == Key.V:
		reset_transforms()
		print("hall: transforms reset, " + describe_transforms())
		return True
	elif key == Key.DIGIT_0:
		cancel(puppet_stroll_task)
		stop_walking(puppet)
		stop_animation(puppet, "gesture")
		stop_animation(puppet, "face")
		stop_animation(puppet, "speech")
		set_animation_speed(puppet, 1.0)
		set_animation_speed(puppet, 1.0, "gesture")
		puppet_face = 0
		gesture_paused = False
		blink_paused = False
		resume_animation(puppet, "blink")
		play_animation(puppet, "idle")
	else:
		return False
	print("hall: " + describe_puppet())
	return True


# The graphical smoke run (auto_tour): every demonstration once (the gesture's speed changes
# while it is paused), then the striders walk at half speed, the puppet strolls at half speed,
# waves at double speed, looks surprised and talks with its blinking paused, and the orb is
# taken, selected (hidden in the inventory, shown on the cursor) and put back while the tour
# saves and loads. Then the orb flashes and the checks run.
func hall_tour():
	for key in [Key.DIGIT_2, Key.DIGIT_3, Key.DIGIT_4, Key.DIGIT_5, Key.DIGIT_6, Key.DIGIT_6, Key.DIGIT_8, Key.J, Key.DIGIT_8]:
		hall_key(key)
		wait(0.3)
	check(get_animation_speed(puppet, "gesture") == 0.5, "the gesture's speed changed while it was paused")
	hall_key(Key.DIGIT_0)
	hall_key(Key.W)
	hall_key(Key.D)
	hall_key(Key.H)
	hall_key(Key.J)
	hall_key(Key.J)
	hall_key(Key.O)
	select_item(orb)
	hall_key(Key.U)
	hall_key(Key.DIGIT_7)
	hall_key(Key.L)
	transforms_done = 0
	hall_key(Key.G)
	wait(0.6)
	print("tour: before saving, " + describe_puppet())
	print("tour: before saving, " + describe_transforms())
	save_and_load("tour_hall", "Tour: the hall")
	print("tour: after loading, " + describe_puppet())
	print("tour: after loading, " + describe_transforms())
	print("tour: after loading, " + describe_striders() + ", orb " + describe_orb())
	check(get_animation(puppet, "speech") == "talk", "the puppet talks on its speech channel after loading")
	var speeds_kept: bool = get_animation_speed(puppet) == 0.5 and get_animation_speed(puppet, "gesture") == 2.0
	check(speeds_kept, "the puppet's channel speeds are kept")
	check(get_animation_speed(strider) == 0.5 and get_animation(strider) == "walk", "the striders walk at half speed")
	check(not is_visible(orb), "the selected orb is hidden in the inventory")
	deselect_item()
	hall_key(Key.O)
	wait(2.5)
	print("tour: hall, " + describe_puppet())
	print("tour: hall, " + describe_striders() + ", orb " + describe_orb())
	check(get_animation(puppet, "speech") == "surprised", "the line's end left the designer's speech animation")
	check(wave_peaks >= 1 and waves_done >= 1, "the wave's events arrived (peak and endpoint)")
	check(strider_steps > 0 and strider_plain_steps > 0, "both striders stepped")
	check(orb_flashes == 1 and is_visible(orb), "the orb flashed once and is shown again")
	# The operations went on after loading and ended exactly: two whole turns, there and back.
	wait(2.0)
	print("tour: hall, " + describe_transforms())
	check(transforms_done == 5, "the five transform demonstrations ended: " + str(transforms_done))
	check(get_rotation(visitor) == 0.0 and get_scale(visitor) == vec2(2, 2), "the visitor turned twice and is its size again")
	check(get_rotation(puppet) == 0.0 and get_position(guard_01) == vec2(180, 230), "the puppet and the guard are back")
	check(get_opacity(guard_02) == 1.0 and get_tint(lamp_right) == "#FFFFFF", "the guard and the lamp are as they were")
	hall_key(Key.V)
	hall_key(Key.W)


room:
	func init():
		gesture_paused = False
		blink_paused = False
		puppet_face = 0
		striders_walking = False
		play_animation(puppet, "blink", "blink")

	func ready():
		rooms_entered += 1
		print("hall: 1 wave, 2 bow, 3 squash, 4 swap arms, 5 spin, 6 face, 7 pause blink, 8 pause gesture, 9 stroll, U all at once, 0 reset, L line, H/J speed, W striders, D their speed, O orb")
		print("hall: G turn, scale, slide, fade and tint at once, V back")
