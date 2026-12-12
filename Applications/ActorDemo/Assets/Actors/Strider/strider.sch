# The hall's two striders (strider.actor.json keeps the walk's phase when it turns,
# strider_plain.actor.json starts each direction's clip over). Their walk clips differ per
# direction in length and frame rate, and mark each footfall with a "step" event.

actor:
	func step():
		strider_step(self)

	func look_at():
		print(describe_striders())
