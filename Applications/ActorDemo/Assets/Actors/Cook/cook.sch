# The cook's actor script. The conversations are global functions (Scripts/Conversation.sch):
# the cook's handlers only start them. They run in the cook's coroutines, so leaving the kitchen
# cancels a conversation in progress; the kitchen's exit() resets its state (the designer's job).

actor:
	func look_at():
		say(player(), "A cook in a tall white hat. The soup smells wonderful.")

	# Talk: the event-driven conversation (topics on the dialogue interface, chosen by clicks).
	func talk_to():
		talk_to_cook()

	# Use: the same kind of chat written as one sequential script with a designer-written choose().
	func use():
		chat_with_cook()

	func use_with(tool: item):
		if tool == brass_key or tool == tethered_key:
			chat_with_cook()
		else:
			say(self, "I don't need that, thank you.")
