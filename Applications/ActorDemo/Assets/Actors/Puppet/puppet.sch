# The puppet's actor script. The puppet is a rigged actor (puppet.actor.json): a hierarchy of
# parts animated by keyframe clips on four channels: base (idle, walk, bow), gesture (wave,
# squash, swap, spin), face (surprised, sad) and blink. Only its painted pixels can be clicked,
# wherever its parts are turned or stretched to.

actor:
	var looks: int = 0

	func look_at():
		looks += 1
		print("puppet: looked at " + str(looks) + " times, " + describe_puppet())

	func talk_to():
		spawn puppet_wave()
