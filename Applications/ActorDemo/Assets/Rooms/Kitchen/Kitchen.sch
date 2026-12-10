# The kitchen's room script: the cook's conversations (Scripts/Conversation.sch) take place here.
# The radio hums on a loop that belongs to the room: it stops when the kitchen is left.

var kitchen_visits: int = 0
var radio_sound: sound    # The radio's playback; a stale handle once the kitchen is left.


# Where the cook stands at the stove.
func cook_home() -> vec2:
	return vec2(470, 262)


# A radio broadcast: concurrent speech and a replaced line.
func radio_report():
	set_volume(radio_sound, 0.8)
	# The radio talks on its own coroutine while the cook comments.
	spawn say(radio, "...and now the weather for the coastal districts and the long valleys beyond the hills: sunshine, with a light breeze from the west.", "radio_weather")
	wait(1.5)
	say(cook, "Every day the same forecast.")
	# A new line of the radio replaces the forecast; the spawned say() above is cancelled.
	say(radio, "We interrupt this forecast for an important soup announcement!", "radio_soup")
	say(cook, "Ha! Did you hear that?")
	set_volume(radio_sound, 0.35)


# The tour's errand: the cook walks to the window (about 1.8 s). Its walk cycle changes texture
# page on every other drawing (cook.sprites.json), and the smoke run's snapshots and relaunches
# capture and restore it on the way.
func cook_errand():
	walk_to(cook, vec2(330, 240))
	print("kitchen: the cook reached the window")


room:
	# Two doors: the cook's guest stands at whichever one it came in by.
	func init():
		place_at_entry(hero)

	func ready():
		kitchen_visits += 1
		rooms_entered += 1
		# The courtyard's theme crossfades into the kitchen's over two seconds.
		play_music("kitchen_theme", 2.0)
		print("kitchen: music '" + get_music() + "', visit " + str(kitchen_visits))
		# A room-owned loop, quiet and to the left, where the radio stands.
		radio_sound = play_sound("radio_hum", True)
		set_volume(radio_sound, 0.35)
		set_pan(radio_sound, -0.8)
		if kitchen_visits == 1:
			spawn say("The kitchen smells of mushrooms and warm radio valves.")
		if touring:
			smoke()

	func exit():
		# A conversation that was going on is abandoned: resetting it is the game's job.
		end_conversation()
		print("kitchen: goodbye")

	# The graphical smoke run (auto_tour): a broadcast with concurrent speech.
	func smoke():
		spawn radio_report()
		spawn cook_errand()


object stove:
	func look_at():
		say(hero, "A big iron stove with a pot of soup on it.")

	func use():
		# Waiting for a sound effect: the line comes when the clang has died away.
		wait(play_sound("clang"))
		say(hero, "Ouch. Hot.")


object radio:
	func look_at():
		say(hero, "An old valve radio. It hums.")

	func use():
		if is_paused(radio_sound):
			resume_sound(radio_sound)
			say(radio, "...and back to the programme.")
		else:
			pause_sound(radio_sound)
			print("radio: paused")

	func talk_to():
		radio_report()


object kitchen_courtyard_door:
	func look_at():
		say(hero, "Back to the courtyard.")

	func use():
		go_through(self, courtyard, "courtyard_kitchen_door", "Back outside.")


object kitchen_garden_door:
	func look_at():
		say(hero, "The garden door.")

	func use():
		go_through(self, garden, "garden_kitchen_door", "Some fresh air.")
