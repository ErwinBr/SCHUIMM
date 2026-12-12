# The puppet's actor script. The puppet is a rigged actor (puppet.actor.json): a hierarchy of
# parts animated by keyframe clips on four channels: base (idle, walk, bow), gesture (wave,
# squash, swap, spin), face (surprised, sad), blink, and speech: its lines play "talk" on a
# channel of their own (the mouth only), so it can talk while it walks, waves and pulls faces.
# The wave clip has two animation events: "wave_peak" when the arm is up (frame 8) and
# "wave_done" on its last frame (an endpoint event, frame 48 of 48). Only its painted pixels can be clicked,
# wherever its parts are turned or stretched to.

actor:
	var looks: int = 0

	func look_at():
		looks += 1
		print("puppet: looked at " + str(looks) + " times, " + describe_puppet())

	func talk_to():
		spawn puppet_wave()

	func wave_peak():
		wave_peaks += 1
		print("puppet: the arm is up (wave event " + str(wave_peaks) + ")")

	func wave_done():
		waves_done += 1
