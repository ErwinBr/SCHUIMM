# Conversations

SCHUIMM has no dialogue system. There are no dialogue trees, no conversation resources, no
engine-managed choices and no `choose()` native. A conversation is an ordinary script built from
mechanisms that exist for other reasons too:

| Need | Mechanism |
|---|---|
| lines that wait until they end | `say()` ([Speech.md](Speech.md)) |
| options on screen | interface text objects: `set_text`, `get_height`, `set_position`, `set_visible` ([Text.md](Text.md), [Adventure.md](Adventure.md#text-objects)) |
| picking an option | an ordinary `click` handler of an interface object |
| topics that depend on the game | global variables, arrays, enums, `has_inventory()` |
| waiting for the player | a loop with `wait(0)` in a coroutine |
| a modal conversation | the game's own input handlers (`mouse_pressed`), a modal interface scene |

**SCHUIMM provides speech, text and audio. Conversations are ordinary SCHUIMM scripts.** The
engine never knows whether a text object is a dialogue option, a menu entry or a description.

The ActorDemo's kitchen is a complete example: the dialogue interface
([Dialogue.sch](../../Applications/ActorDemo/Assets/Scripts/Dialogue.sch),
[Dialogue.interface.json](../../Applications/ActorDemo/Assets/Interface/Dialogue.interface.json))
and the cook's conversations
([Conversation.sch](../../Applications/ActorDemo/Assets/Scripts/Conversation.sch)). The
excerpts below are taken from it, some shortened.

## Showing the options

An interface scene holds a fixed number of text objects (`reply_1` … `reply_4`, hidden at
first, with a `max_width` so long options wrap). A designer-written function fills them in. A
text object is laid out as soon as its text is set, so its height is known at once and the next
option goes below it:

```python
func show_dialogue_options(options: array[string]):
	var labels = reply_labels()        # [reply_1, reply_2, reply_3, reply_4]
	var y: float = 10.0
	reply_count = 0
	for i in range(len(labels)):
		if i < len(options):
			set_text(labels[i], options[i])
			set_position(labels[i], vec2(16, y))
			set_visible(labels[i], True)
			y += get_height(labels[i]) + 4
			reply_count += 1
		else:
			set_visible(labels[i], False)
	set_visible(dialogue, True)
```

Hidden text objects are not picked, so unused options cannot be clicked. There is no scrolling
or paging; a game that needs more options pages them itself. **Hover highlighting** is the
game's `mouse_over_changed` handler changing a colour:

```python
func highlight_reply(target: entity):
	for label in reply_labels():
		if label == target:
			set_text_color(label, "#FFE070")
		else:
			set_text_color(label, "#F0E8D0")
```

## The topics depend on the game

The options are built each time from the game's state. Keep a parallel array of what each
option means, so a click by index can be turned back into a topic:

```python
enum Topic:
	COOKING
	KEY
	LOCKED_DOOR
	RADIO
	GOODBYE

var available_topics: array[Topic] = []

func show_cook_topics():
	var options: array[string] = []
	clear(available_topics)
	if not asked_about_cooking:
		append(options, "What's cooking?")
		append(available_topics, Topic.COOKING)
	if has_inventory(brass_key):
		append(options, "Which door does this key open?")
		append(available_topics, Topic.LOCKED_DOOR)
	else:
		append(options, "Have you seen my keys?")
		append(available_topics, Topic.KEY)
	append(options, "Nothing. Goodbye.")
	append(available_topics, Topic.GOODBYE)
	show_dialogue_options(options)
```

## Style 1: event-driven

The conversation shows its topics and **finishes**. Nothing waits for the player. A click on a
reply runs the reply's handler, which answers the topic and shows the topics again (or ends the
conversation):

```python
object reply_1:
	func click():
		reply_clicked(0)

func select_reply(index: int):
	if index < 0 or index >= len(available_topics):
		return
	var topic = available_topics[index]
	replying = True
	hide_dialogue()
	if topic == Topic.KEY:
		say(hero, "Have you seen my keys?", "hero_keys")
		say(cook, "No keys here. Try the courtyard, by the path.", "cook_courtyard")
	# ... the other topics ...
	replying = False
	if topic == Topic.GOODBYE:
		end_conversation()
	else:
		show_cook_topics()
```

**The guards are the game's.** The engine keeps no pending choice, so the scripts decide what
a click may do:

```python
func reply_clicked(index: int):
	if not is_visible(dialogue) or index < 0 or index >= reply_count:
		return                      # a hidden or stale option
	if choosing:
		selected_reply = index      # a sequential choose() is waiting (below)
		return
	if replying:
		return                      # a reply is being answered: ignore further clicks
	select_reply(index)
```

## Style 2: sequential

The same conversation can be one script that asks and goes on. `choose()` is a function the
designer writes; it shows the options and waits, one update at a time, until a click handler
sets the answer:

```python
var selected_reply: int = -1

func choose(options: array[string]) -> int:
	selected_reply = -1
	choosing = True
	show_dialogue_options(options)
	while choosing and selected_reply == -1:
		wait(0)                     # resumes at the next update: the game keeps running
	var choice = selected_reply
	choosing = False
	hide_dialogue()
	return choice

func chat_with_cook():
	begin_conversation()
	say(hero, "Hello there!", "hero_hello")
	var options: array[string] = []
	if has_inventory(brass_key):
		append(options, "Which door does this key open?")
	else:
		append(options, "Can I borrow your keys?")
	append(options, "Nothing. Goodbye.")
	var choice: int = choose(options)
	if choice == 0:
		say(hero, options[0])
		say(cook, "That key opens the chest in the courtyard.", "cook_chest")
	else:
		say(hero, "Nothing. Goodbye.")
	end_conversation()
```

`wait(0)` suspends the coroutine until the next update, so the loop never spins within one
frame. The two styles mix: the kitchen's event-driven cooking topic asks a question with
`choose()` in the middle of its branch.

## Input during a conversation

The engine never locks input, never skips speech and never hides the cursor by itself. The
game decides in its `mouse_pressed` handler. The demo's rule: during a conversation a click
skips speech or picks a reply, and does nothing else:

```python
func mouse_pressed(button: MouseButton, position: vec2, target: entity):
	if in_conversation:
		if is_speaking():
			skip_speech()
		elif button == MouseButton.LEFT and is_valid(target) and is_visible(dialogue):
			trigger_event(target, "click")
		return
	# ... the game's normal click handling ...
```

Skipping (`skip_speech`) ends the current lines successfully, so the conversation goes on with
its next line. It is not cancelling: see [Speech.md](Speech.md#when-a-line-ends).

## Ending and abandoning a conversation

Ending a conversation is the game's job too: hide the interface and reset the flags. A
conversation that runs in a room's coroutine (the cook's `talk_to` handler) is cancelled when
its room is destroyed, and its lines end with their speakers; the flags it set stay as they
were. The kitchen therefore resets them on exit:

```python
func end_conversation():
	in_conversation = False
	replying = False
	choosing = False
	selected_reply = -1
	hide_dialogue()

room:
	func exit():
		end_conversation()
```

A `choose()` loop that tests its own flag (`while choosing and ...`) also returns (with -1)
when the conversation is ended from elsewhere.
