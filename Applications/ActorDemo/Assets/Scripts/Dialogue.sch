# The dialogue interface: up to four replies, laid out by their measured heights. Nothing here is
# an engine feature: the replies are ordinary text objects, a click is an ordinary event, and the
# rules (which reply may be chosen, and when) are this game's.

var in_conversation: bool = False  # Clicks skip speech and choose replies (Interface.sch).
var reply_count: int = 0           # How many replies are shown.
var replying: bool = False         # A reply's branch is running: further clicks are ignored.
var choosing: bool = False         # A sequential choose() is waiting for a click.
var selected_reply: int = -1       # What choose() waits for.


interface:
	func init():
		hide_dialogue()


func reply_labels() -> array[object]:
	return [reply_1, reply_2, reply_3, reply_4]


func begin_conversation():
	in_conversation = True


# Also called when a conversation is abandoned (the kitchen is left): every flag goes back.
func end_conversation():
	in_conversation = False
	replying = False
	choosing = False
	selected_reply = -1
	hide_dialogue()


# Shows the options as replies, each below the previous one: a text's height is known as soon as
# its text is set, so a long option that wraps pushes the next one down. Unused replies are hidden.
func show_dialogue_options(options: array[string]):
	var labels = reply_labels()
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
	highlight_reply(get_mouse_over())


func hide_dialogue():
	set_visible(dialogue, False)
	for label in reply_labels():
		set_visible(label, False)
	reply_count = 0


# Hover highlighting (from mouse_over_changed): the reply under the pointer turns yellow.
func highlight_reply(target: entity):
	for label in reply_labels():
		if label == target:
			set_text_color(label, "#FFE070")
		else:
			set_text_color(label, "#F0E8D0")


# A click on reply `index`. The guards are the game's own: no dialogue on screen, an index that
# is not shown (a stale click), or a reply already being answered.
func reply_clicked(index: int):
	if not is_visible(dialogue) or index < 0 or index >= reply_count:
		return
	if choosing:
		selected_reply = index    # choose() picks it up at its next wait(0).
		return
	if replying:
		return
	select_reply(index)


# A sequential choice: shows the options and waits, one update at a time, until a reply is
# clicked. It returns the reply's index, or -1 if the conversation was ended meanwhile.
func choose(options: array[string]) -> int:
	selected_reply = -1
	choosing = True
	show_dialogue_options(options)
	while choosing and selected_reply == -1:
		wait(0)
	var choice = selected_reply
	choosing = False
	selected_reply = -1
	hide_dialogue()
	return choice


object reply_1:
	func click():
		reply_clicked(0)


object reply_2:
	func click():
		reply_clicked(1)


object reply_3:
	func click():
		reply_clicked(2)


object reply_4:
	func click():
		reply_clicked(3)
