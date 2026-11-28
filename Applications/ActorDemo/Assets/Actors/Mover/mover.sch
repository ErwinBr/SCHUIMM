# The courtyard's moving actors use the same model. The interface keeps the hero out of its
# target list, while the gardener can be addressed as it walks its patrol.

actor:
	func look_at():
		print("The gardener is making the rounds.")

	func talk_to():
		print("The gardener listens while making the rounds.")
		wait(0.6)
		print("Try the switch by the flower bed.")
