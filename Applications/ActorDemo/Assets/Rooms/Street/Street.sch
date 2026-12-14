# The street's room script: scenery layers and scene composition.
#
# The room is wider and taller than the screen and the camera follows the visitor, so the layers'
# parallax shows: the sky and the mountains move more slowly than the houses, the lamp post in
# front more quickly. The frame around the screen does not move at all (parallax and zoom factor
# 0). The stall and the railing have depth lines: the visitor and the ghost walk in front of and
# behind them. Keys (street_key, called by Interface.sch) change the layers; F5 and F9 save and
# load them.
#
# Light and perspective: the room has three light maps (day, dusk, night) that tint the actors, the
# inn sign, the stall and the plank by where they stand; the sky, the mountains, the houses and
# the lamp post are left as painted. The scale map is a picture: the street grows nearer
# downwards and slopes up towards the east, and the plank on the cobbles follows it as the actors
# do. The courier (8) comes in from off-screen, walks across and leaves through the right edge
# in one movement, then comes back and stops.
#
# The camera: it follows the visitor with the room's smoothing and dead zone (Street.room.json).
# G cycles how it follows (at once, smoothly, with a dead zone, both); - and = halve and double
# the smoothing; V glides along the street and back with the next easing; 9 is a short cinematic:
# the camera follows the courier while it zooms in, then moves and zooms out at the same time,
# then follows the visitor again. The tour saves in the middle of it.
#
# Animated properties (, : street_transforms): the ghost stretches wide and flat while it walks
# its rounds, and the scale map still scales it as it goes (the manual scale and the perspective
# multiply); the visitor's tint turns rose and back while the light map lights it as before; the
# plank slides along the cobbles and back, its perspective following; the inn sign turns once;
# the fog fades out and in. The tour saves in the middle of it, and pauses in the middle of it
# again: under the pause menu everything of the street waits.

var street_coins_taken: bool = False
var street_zoomed: bool = False
var tree_in_front: bool = False
var fog_style: int = 0
var mountains_flat: bool = False
var flag_paused: bool = False
var stall_moved: bool = False
var visitor_tint: int = 0
var courier_task: coroutine
var camera_preset: int = 3   # The room's own: smoothing and a dead zone.
var camera_easing: int = 0
var camera_task: coroutine
var street_transforms_done: int = 0


# The ghost's rounds: behind the stall, then in front of it, crossing its depth line both ways.
func haunt(walker: actor):
	while True:
		walk_to(walker, vec2(620, 240))
		walk_to(walker, vec2(620, 380))
		walk_to(walker, vec2(150, 380))
		walk_to(walker, vec2(150, 240))


# The courier's round. force_walk_to ignores the walkable areas, so it can start and end off the
# street; walk_to and force_walk_to in the same direction continue one walking animation (no idle
# in between). Coming back, the last walk ends in the idle animation.
func courier_round():
	set_position(courier, vec2(-80, 390))
	force_walk_to(courier, vec2(120, 390))
	walk_to(courier, vec2(860, 390))
	force_walk_to(courier, vec2(1360, 390))
	wait(1.0)
	set_position(courier, vec2(1360, 400))
	force_walk_to(courier, vec2(1180, 400))
	walk_to(courier, vec2(1000, 400))
	print("street: the courier is back")


func start_courier():
	cancel(courier_task)
	courier_task = spawn courier_round()


# --- The camera ---

func easing_name(index: int) -> string:
	if index == 1:
		return "EASE_IN"
	if index == 2:
		return "EASE_OUT"
	if index == 3:
		return "EASE_IN_OUT"
	return "LINEAR"


func easing_of(index: int) -> Easing:
	if index == 1:
		return Easing.EASE_IN
	if index == 2:
		return Easing.EASE_OUT
	if index == 3:
		return Easing.EASE_IN_OUT
	return Easing.LINEAR


# G: how the camera follows. The dead zone is in screen pixels: it keeps its size when zoomed.
func apply_camera_preset():
	if camera_preset == 0:
		set_camera_smoothing(0)
		set_camera_dead_zone(vec2(0, 0))
		print("street: the camera follows at once")
	elif camera_preset == 1:
		set_camera_smoothing(4)
		set_camera_dead_zone(vec2(0, 0))
		print("street: the camera follows smoothly")
	elif camera_preset == 2:
		set_camera_smoothing(0)
		set_camera_dead_zone(vec2(80, 40))
		print("street: the camera follows at once, with a dead zone")
	else:
		set_camera_smoothing(4)
		set_camera_dead_zone(vec2(80, 40))
		print("street: the camera follows smoothly, with a dead zone")


# V: along the street and back with one easing, then following the visitor again.
func glide_street(index: int):
	var easing: Easing = easing_of(index)
	print("street: the camera glides " + easing_name(index))
	move_camera_to(vec2(1100, 220), 2.0, easing)
	wait(0.3)
	move_camera_to(vec2(180, 220), 2.0, easing)
	set_camera_target(visitor)
	print("street: the camera follows the visitor again")


# 9: following a walking actor while zooming in, then a movement and a zoom at the same time.
func cinematic():
	print("street: cinematic")
	start_courier()
	set_camera_target(courier)
	zoom_camera_to(1.5, 1.5, Easing.EASE_OUT)
	wait(1.0)
	spawn zoom_camera_to(1.0, 2.0, Easing.EASE_IN_OUT)
	move_camera_to(vec2(640, 220), 2.0, Easing.EASE_IN_OUT)
	print("street: cinematic over, " + camera_text())
	set_camera_target(visitor)


func start_camera_task(task: coroutine):
	cancel(camera_task) # Its operation stops where it is.
	camera_task = task


func camera_text() -> string:
	var text = "camera " + vec2_text(get_camera_position()) + " zoom " + decimals(get_camera_zoom())
	text += " smoothing " + decimals(get_camera_smoothing()) + " dead zone " + vec2_text(get_camera_dead_zone())
	return text


# A number with at most two decimals, for the log.
func decimals(value: float) -> string:
	return str(float(int(value * 100.0 + 0.5)) / 100.0)


func vec2_text(v: vec2) -> string:
	return "(" + decimals(v.x) + ", " + decimals(v.y) + ")"


# The street's layers, in a line for the log: the tour prints it before saving and after loading.
func describe_street() -> string:
	var text = "stall " + vec2_text(get_position(market_stall))
	text += ", tree depth " + str(get_depth(street_tree))
	text += ", fog " + str(is_visible(street_fog)) + " " + get_tint(street_fog) + " " + decimals(get_opacity(street_fog))
	text += ", mountains " + vec2_text(get_parallax(street_mountains)) + " zoom " + decimals(get_zoom_factor(street_mountains))
	text += ", sign " + str(get_rotation(inn_sign))
	text += ", banner flipped " + str(is_flipped_x(street_banner))
	text += ", old sign flipped " + str(is_flipped_y(old_sign))
	text += ", flag " + get_animation(street_flag)
	if flag_paused:
		text += " (paused)"
	text += ", light '" + get_light_map() + "'"
	text += ", sign lit " + str(is_light_map_enabled(inn_sign))
	text += ", visitor lit " + str(is_light_map_enabled(visitor)) + " tint " + get_tint(visitor)
	text += ", plank scale " + vec2_text(get_effective_scale(street_plank))
	text += ", courier walking " + str(is_walking(courier))
	return text


func street_transforms():
	spawn ghost_stretches()
	spawn visitor_blushes()
	spawn plank_slides()
	spawn sign_turns()
	spawn fog_fades()


func ghost_stretches():
	var size: vec2 = get_scale(ghost)
	scale_to(ghost, vec2(size.x * 1.4, size.y * 0.7), 1.0, Easing.EASE_OUT)
	scale_to(ghost, size, 1.0, Easing.EASE_IN)
	street_transform_done()


func visitor_blushes():
	var tint: string = get_tint(visitor)
	tint_to(visitor, "#FF8098", 0.8)
	tint_to(visitor, tint, 0.8)
	street_transform_done()


func plank_slides():
	var at: vec2 = get_position(street_plank)
	move_to(street_plank, at + vec2(160, 0), 1.0, Easing.EASE_IN_OUT)
	move_to(street_plank, at, 1.0, Easing.EASE_IN_OUT)
	street_transform_done()


func sign_turns():
	rotate(inn_sign, 360.0, 2.0, Easing.EASE_IN_OUT)
	street_transform_done()


func fog_fades():
	var opacity: float = get_opacity(street_fog)
	fade_to(street_fog, 0.0, 0.8)
	fade_to(street_fog, opacity, 0.8)
	street_transform_done()


func street_transform_done():
	street_transforms_done += 1
	if street_transforms_done % 5 == 0:
		print("street: the transforms ended, " + describe_street())


# The street's keys. Returns whether the key was one of them (only while in the street).
func street_key(key: Key) -> bool:
	if not is_valid(market_stall):
		return False
	if key == Key.U:
		# The camera zoom: the sky and mountains follow it less, the lamp post more.
		street_zoomed = not street_zoomed
		if street_zoomed:
			set_camera_zoom(1.6)
		else:
			set_camera_zoom(1.0)
	elif key == Key.H:
		# Moving the stall moves its depth line with it.
		stall_moved = not stall_moved
		if stall_moved:
			set_position(market_stall, get_position(market_stall) + vec2(0, 60))
		else:
			set_position(market_stall, get_position(market_stall) - vec2(0, 60))
	elif key == Key.J:
		# A fixed depth: the tree in front of everyone, or back at its foot.
		tree_in_front = not tree_in_front
		if tree_in_front:
			set_depth(street_tree, 2000)
		else:
			set_depth(street_tree, 222)
	elif key == Key.L:
		# The fog: tinted and faint, white and thick, or gone.
		fog_style = (fog_style + 1) % 3
		set_visible(street_fog, fog_style != 2)
		if fog_style == 0:
			set_tint(street_fog, "#C8D8FF")
			set_opacity(street_fog, 0.45)
		else:
			set_tint(street_fog, "#FFFFFF")
			set_opacity(street_fog, 0.8)
	elif key == Key.O:
		# The mountains flattened onto the houses (parallax 1, zoom factor 1), or in the distance.
		mountains_flat = not mountains_flat
		if mountains_flat:
			set_parallax(street_mountains, vec2(1, 1))
			set_zoom_factor(street_mountains, 1)
		else:
			set_parallax(street_mountains, vec2(0.3, 0.15))
			set_zoom_factor(street_mountains, 0.5)
	elif key == Key.Y:
		set_rotation(inn_sign, get_rotation(inn_sign) + 15)
	elif key == Key.W:
		set_flip_x(street_banner, not is_flipped_x(street_banner))
		set_flip_y(old_sign, not is_flipped_y(old_sign))
	elif key == Key.D:
		flag_paused = not flag_paused
		if flag_paused:
			pause_animation(street_flag)
		else:
			resume_animation(street_flag)
	elif key == Key.DIGIT_1:
		set_light_map("day")
	elif key == Key.DIGIT_2:
		set_light_map("dusk")
	elif key == Key.DIGIT_3:
		set_light_map("night")
	elif key == Key.DIGIT_0:
		# No light map: everything as painted (the tint stays).
		set_light_map("")
	elif key == Key.DIGIT_4:
		set_light_map_enabled(inn_sign, not is_light_map_enabled(inn_sign))
	elif key == Key.DIGIT_5:
		set_light_map_enabled(visitor, not is_light_map_enabled(visitor))
	elif key == Key.DIGIT_6:
		set_perspective_scaling(street_plank, not is_perspective_scaling(street_plank))
	elif key == Key.DIGIT_7:
		# The tint multiplies the light: rose at night is a dim, warm violet.
		visitor_tint = (visitor_tint + 1) % 3
		if visitor_tint == 0:
			set_tint(visitor, "#FFFFFF")
		elif visitor_tint == 1:
			set_tint(visitor, "#FFB0C0")
		else:
			set_tint(visitor, "#B0FFB8")
	elif key == Key.DIGIT_8:
		start_courier()
	elif key == Key.G:
		camera_preset = (camera_preset + 1) % 4
		apply_camera_preset()
	elif key == Key.MINUS:
		set_camera_smoothing(get_camera_smoothing() / 2.0)
	elif key == Key.EQUALS:
		if get_camera_smoothing() == 0.0:
			set_camera_smoothing(1.0)
		else:
			set_camera_smoothing(get_camera_smoothing() * 2.0)
	elif key == Key.V:
		start_camera_task(spawn glide_street(camera_easing))
		camera_easing = (camera_easing + 1) % 4
	elif key == Key.DIGIT_9:
		start_camera_task(spawn cinematic())
	elif key == Key.COMMA:
		street_transforms()
	else:
		return False
	print("street: " + describe_street())
	print("street: " + camera_text())
	return True


room:
	func init():
		set_visible(dropped_coins, not street_coins_taken)
		place_at_entry(visitor)
		set_camera_target(visitor)
		street_zoomed = False
		camera_preset = 3

	func ready():
		rooms_entered += 1
		play_music("courtyard_theme", 1.5)
		print("street: U zoom, H stall, J tree, L fog, O mountains, Y sign, W flips, D flag")
		print("street: 1 day, 2 dusk, 3 night, 0 no light, 4 sign light, 5 visitor light, 6 plank perspective, 7 tint, 8 courier")
		print("street: G camera following, - and = smoothing, V camera glide, 9 cinematic")
		print("street: , stretch, tint, slide, turn and fade at once")
		spawn haunt(ghost)
		if touring:
			smoke()

	# The graphical smoke run (auto_tour): every key once, then the tour saves and loads.
	func smoke():
		for key in [Key.H, Key.J, Key.L, Key.O, Key.Y, Key.W, Key.D, Key.DIGIT_2, Key.DIGIT_4, Key.DIGIT_5, Key.DIGIT_6, Key.DIGIT_7, Key.DIGIT_0, Key.DIGIT_4, Key.DIGIT_5, Key.DIGIT_6, Key.G, Key.G, Key.G, Key.G, Key.MINUS, Key.EQUALS, Key.V]:
			street_key(key)


object inn_sign:
	func look_at():
		print("The inn's sign hangs crooked from its chains.")

	func use():
		set_rotation(self, 0)
		print("You straighten the sign. (Y turns it again.)")


# The lamp post in front hides the coins when the camera is near the middle of the street: they
# cannot be clicked through it, while the fog over them does not stop a click.
object dropped_coins:
	func look_at():
		print("A few coins, lying between the cobbles.")

	func use():
		street_coins_taken = True
		set_visible(self, False)
		change_money(2)


object street_courtyard_door:
	func look_at():
		print("A door back to the courtyard.")

	func use():
		go_through(self, courtyard, "courtyard_kitchen_door", "Back to the courtyard.")
