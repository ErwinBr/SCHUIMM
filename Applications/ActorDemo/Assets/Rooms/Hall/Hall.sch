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
# Click the puppet with Look: only its painted pixels count, wherever its arms are.

var gesture_paused: bool = False
var blink_paused: bool = False
var puppet_face: int = 0
var puppet_stroll_task: coroutine


func describe_puppet() -> string:
	var text = "base " + get_animation(puppet)
	text += ", gesture " + get_animation(puppet, "gesture")
	if gesture_paused:
		text += " (paused)"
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
	elif key == Key.DIGIT_0:
		cancel(puppet_stroll_task)
		stop_walking(puppet)
		stop_animation(puppet, "gesture")
		stop_animation(puppet, "face")
		puppet_face = 0
		gesture_paused = False
		blink_paused = False
		resume_animation(puppet, "blink")
		play_animation(puppet, "idle")
	else:
		return False
	print("hall: " + describe_puppet())
	return True


# The graphical smoke run (auto_tour): every demonstration once, then the puppet strolls, waves
# and looks surprised with its blinking paused while the tour saves and loads.
func hall_tour():
	for key in [Key.DIGIT_2, Key.DIGIT_3, Key.DIGIT_4, Key.DIGIT_5, Key.DIGIT_6, Key.DIGIT_6, Key.DIGIT_8, Key.DIGIT_8]:
		hall_key(key)
		wait(0.3)
	hall_key(Key.DIGIT_0)
	hall_key(Key.U)
	hall_key(Key.DIGIT_7)
	wait(0.6)
	print("tour: before saving, " + describe_puppet())
	save_and_load("tour_hall", "Tour: the hall")
	print("tour: after loading, " + describe_puppet())
	wait(2.5)
	print("tour: hall, " + describe_puppet())


room:
	func init():
		gesture_paused = False
		blink_paused = False
		puppet_face = 0
		play_animation(puppet, "blink", "blink")

	func ready():
		rooms_entered += 1
		print("hall: 1 wave, 2 bow, 3 squash, 4 swap arms, 5 spin, 6 face, 7 pause blink, 8 pause gesture, 9 stroll, U all at once, 0 reset")
