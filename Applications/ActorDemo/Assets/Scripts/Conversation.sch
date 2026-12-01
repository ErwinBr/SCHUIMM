# The cook's conversations, written two ways with the same engine mechanisms (speech, text
# objects, events and coroutines). There is no dialogue system: topics, choices and their order
# are ordinary script state.
#
# talk_to_cook(): event-driven. It shows the topics and finishes; clicking a reply runs
#   select_reply(), which answers it and shows the topics again (Dialogue.sch routes the click).
# chat_with_cook(): sequential. One script asks, waits for choose() and goes on.

enum Topic:
	COOKING
	KEY
	LOCKED_DOOR
	RADIO
	GOODBYE

var asked_about_cooking: bool = False
var asked_about_radio: bool = False
var available_topics: array[Topic] = []


func has_key() -> bool:
	return has_inventory(brass_key) or has_inventory(tethered_key)


# --- Event-driven ----------------------------------------------------------------------------

func talk_to_cook():
	begin_conversation()
	say(hero, "Hello there!", "hero_hello")
	say(cook, "Welcome to my kitchen. Mind the soup!", "cook_welcome")
	show_cook_topics()


# The topics depend on the game's state: what was asked already, and whether the hero carries a key.
func show_cook_topics():
	var options: array[string] = []
	clear(available_topics)
	if not asked_about_cooking:
		append(options, "What's cooking? Something wonderful seems to be simmering in that enormous pot of yours.")
		append(available_topics, Topic.COOKING)
	if has_key():
		append(options, "Which door does this key open?")
		append(available_topics, Topic.LOCKED_DOOR)
	else:
		append(options, "Have you seen my keys?")
		append(available_topics, Topic.KEY)
	if not asked_about_radio:
		append(options, "What's on the radio?")
		append(available_topics, Topic.RADIO)
	append(options, "Nothing. Goodbye.")
	append(available_topics, Topic.GOODBYE)
	show_dialogue_options(options)


# A reply was clicked (through reply_clicked, which has checked the index).
func select_reply(index: int):
	if index < 0 or index >= len(available_topics):
		return
	var topic = available_topics[index]
	replying = True
	hide_dialogue()
	if topic == Topic.COOKING:
		cooking_branch()
	elif topic == Topic.KEY:
		key_branch()
	elif topic == Topic.LOCKED_DOOR:
		say(hero, "Which door does this key open?")
		say(cook, "That key opens the chest in the courtyard.", "cook_chest")
	elif topic == Topic.RADIO:
		asked_about_radio = True
		say(hero, "What's on the radio?")
		say(cook, "The weather. Listen.")
		radio_report()
	else:
		say(hero, "Nothing. Goodbye.")
		say(cook, "Come back when you're hungry!", "cook_bye")
	replying = False
	if topic == Topic.GOODBYE:
		end_conversation()
	else:
		show_cook_topics()


func cooking_branch():
	asked_about_cooking = True
	say(hero, "What's cooking?")
	# The cook starts talking (its talking animation), then stirs: an explicit animation replaces
	# the talking animation, and stays when the line ends.
	spawn say(cook, "Mushroom soup, my grandmother's recipe. Let me give it a stir.", "cook_soup")
	wait(1.2)
	set_direction(cook, Direction.EAST)
	play_animation(cook, "stir")
	wait(play_sound("clang"))
	while is_speaking(cook):
		wait(0)
	# A question inside the event-driven conversation, answered with the sequential choose().
	var answers: array[string] = ["Yes, please!", "No, thank you. I had an enormous breakfast on the way here and could not eat another bite.", "What's in it?"]
	var answer: int = choose(answers)
	play_animation(cook, "idle")
	set_direction(cook, Direction.WEST)
	if answer == 0:
		say(hero, answers[0])
		# A runtime speech offset: the cook reaches up to the shelf, and its lines move up too.
		set_speech_offset(cook, vec2(0, -96))
		say(cook, "Careful, it's hot!")
		clear_speech_offset(cook)
	elif answer == 1:
		say(hero, answers[1])
		say(cook, "Suit yourself.")
	elif answer == 2:
		say(hero, answers[2])
		say(cook, "Mushrooms, onions and a secret. Mostly mushrooms.")


func key_branch():
	say(hero, "Have you seen my keys?", "hero_keys")
	# The cook talks while it walks: the walk replaces the talking animation, and the walk's
	# end, not the line's, brings it back to idle.
	spawn say(cook, "Keys? Let me have a look by the window.")
	walk_to(cook, vec2(330, 240))
	set_direction(cook, Direction.NORTH)
	wait(0.8)
	walk_to(cook, cook_home())
	set_direction(cook, Direction.WEST)
	say(cook, "No keys here. Try the courtyard, by the path.", "cook_courtyard")


# --- Sequential -----------------------------------------------------------------------------

func chat_with_cook():
	begin_conversation()
	say(hero, "Hello there!", "hero_hello")
	say(cook, "Back again? Ask away.")
	var options: array[string] = []
	if has_key():
		append(options, "Which door does this key open?")
	else:
		append(options, "Can I borrow your keys?")
	append(options, "Nothing. Goodbye.")
	var choice: int = choose(options)
	if choice == 0:
		say(hero, options[0])
		if has_key():
			say(cook, "That key opens the chest in the courtyard.", "cook_chest")
		else:
			say(cook, "My keys? Certainly not. Try the courtyard, by the path.")
	elif choice == 1:
		say(hero, "Nothing. Goodbye.")
		say(cook, "Come back when you're hungry!", "cook_bye")
	end_conversation()
