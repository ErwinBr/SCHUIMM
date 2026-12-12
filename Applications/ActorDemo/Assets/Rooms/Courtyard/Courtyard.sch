# The courtyard's room script. The game build compiles it with the game's other scripts and the
# adventure interface (schuimmc --game), so walk_to, Direction and the rest need no declarations,
# and the game's authored entities (hero, gardener, fan, brass_key, ...) are named directly.
#
# Its global variables and functions (courtyard_visits, fan_repaired, describe_fountain, patrol,
# left_of) are game-wide like every global declaration: the garden and the walkers use them. The
# room's handlers are in the "room:" declaration below. Interface.sch binds the controls.

var courtyard_visits: int = 0
var fan_repaired: bool = False
var courtyard_demonstrations: int = 0
var key_taken: bool = False
var cord_taken: bool = False
var chest_unlocked: bool = False


# Also called by the garden's script, while the courtyard does not exist.
func describe_fountain():
	print("An old stone fountain stands in the courtyard; its water still runs.")


# A gardener's rounds. walk_to waits until the walker arrives; wait() pauses the round.
func patrol(walker: actor):
	while True:
		walk_to(walker, vec2(820, 300))
		set_direction(walker, Direction.SOUTH)
		wait(1.5)
		walk_to(walker, vec2(120, 260))
		walk_to(walker, vec2(140, 500))
		set_direction(walker, Direction.EAST)
		wait(1.0)
		walk_to(walker, vec2(880, 490))


# A point beside `target`, `gap` pixels to its left.
func left_of(target: entity, gap: float) -> vec2:
	var point = get_position(target)
	point.x = point.x - gap
	return point


# The engine runs init() while the room is still covered, ready() once it is shown, and exit()
# before leaving. The interface script invokes the walkthrough on demo_control, which owns it
# alongside the other courtyard behaviour.
room:
	func init():
		set_visible(key_pickup, not key_taken)
		set_visible(cord_pickup, not cord_taken)
		place_at_entry(hero)

	func ready():
		courtyard_visits += 1
		courtyard_demonstrations = 0
		rooms_entered += 1
		# The garden asks for the same theme: walking between them never restarts it.
		play_music("courtyard_theme", 1.5)
		print("courtyard: the gardener starts its rounds")
		spawn patrol(gardener)
		if touring:
			smoke()

	func exit():
		print("courtyard: leaving after " + str(courtyard_demonstrations) + " demonstration(s), visit " + str(courtyard_visits))

	func demonstrate():
		trigger_event(demo_control, "demonstrate")

	# The graphical smoke run (auto_tour) runs this independently of desktop input.
	func smoke():
		spawn demonstrate()
		trigger_event(fan, "use")


object demo_control:
	func demonstrate():
		courtyard_demonstrations += 1
		print("demonstrate: start")

		# A second patrol for the gardener, in its own coroutine. Its first walk replaces the room's
		# patrol walk: that coroutine is cancelled and does not continue its sequence.
		var patrol_task: coroutine = spawn patrol(gardener)

		# The balcony cannot be reached from the floor: the hero walks to the nearest reachable point.
		walk_to(hero, vec2(800, 150))
		print("demonstrate: nearest reachable point " + str(int(get_position(hero).x)) + ", " + str(int(get_position(hero).y)))

		# Vectors: a point beside the fan, computed from its position.
		var stand = left_of(fan, 36) + vec2(0, 24)
		walk_to(hero, stand)
		set_direction(hero, Direction.EAST)

		# Wait for a non-looping animation, then start a looping one that runs on its own.
		wait(play_animation(hero, "press_button"))
		play_animation(fan, "spinning")
		print("demonstrate: the fan spins (" + get_animation(fan) + ")")

		# A native spawned directly: the hero walks off while this coroutine zooms the camera.
		spawn walk_to(hero, vec2(320, 480))
		var zoom = get_camera_zoom()
		set_camera_zoom(zoom * 1.25)
		print(get_camera_position())
		wait(1.5)
		set_camera_zoom(zoom)
		while is_walking(hero):
			yield()

		# Cancel the second patrol: the gardener stops where it is.
		cancel(patrol_task)
		set_position(gardener, get_position(hero) + vec2(70, 0))
		set_direction(gardener, Direction.WEST)
		print("demonstrate: the gardener came over, facing " + str(get_direction(gardener) == Direction.WEST))
		wait(2.0)
		spawn patrol(gardener)
		print("demonstrate: done")


object fan:
	var switches: int = 0    # this fan's own

	func use():
		switches += 1
		if get_animation(self) == "spinning":
			play_animation(self, "idle")
			print("fan: off")
		else:
			play_animation(self, "spinning")
			print("fan: on")
		if not fan_repaired:
			fan_repaired = True
			award_points(10, "the fan works")

	func look_at():
		print("The fan is mounted beside a flower bed.")


object chest:
	func look_at():
		print("A wooden chest with a brass latch.")

	func use_with(tool: item):
		if tool != brass_key and tool != tethered_key:
			print("The brass latch needs a key.")
		elif chest_unlocked:
			print("The chest is already open.")
		else:
			chest_unlocked = True
			print("The brass latch clicks open.")
			change_money(3)


object key_pickup:
	func look_at():
		print("A brass key lies on the path.")

	func use():
		key_taken = True
		add_inventory(brass_key)
		set_visible(self, False)
		print("picked up: brass key")


object cord_pickup:
	func look_at():
		print("Someone left a coil of cord.")

	func use():
		cord_taken = True
		add_inventory(cord)
		set_visible(self, False)
		print("picked up: cord")


object plaque:
	func look_at():
		print("The plaque reads: COURTYARD.")


object window:
	func look_at():
		print("The courtyard window is painted into the wall.")

	func use():
		print("The window won't open.")


object signal:
	func look_at():
		print("This painted plate is active. Press M to move its clickable area to the other plate.")

	func use():
		move()

	func move():
		# Both plates are in the background. Only this invisible rectangle moves.
		if get_position(self).x < 300:
			set_position(self, vec2(370, 473))
			print("The right plate is now active.")
		else:
			set_position(self, vec2(260, 473))
			print("The left plate is now active.")


object courtyard_kitchen_door:
	func look_at():
		print("The kitchen door. Something smells good.")

	func use():
		go_through(self, kitchen, "kitchen_courtyard_door", "Let's see what's cooking.")

	# An animation event of the door's "open" clip (Rooms/Shared/door.anim.json, frame 4): the
	# latch clicks as the door starts to swing. Other doors have no handler: theirs is ignored.
	func unlatch():
		doors_unlatched += 1
		play_sound("click")
		print("door: unlatched")
