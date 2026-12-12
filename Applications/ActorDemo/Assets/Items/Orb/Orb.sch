# The orb, an animated inventory item (Orb.item.json): its glow loops in the inventory, on the
# cursor and while nobody sees it; "activate" plays once and marks its last moment with a "flash"
# event (an endpoint event: frame 9 of a 9-frame clip).

item:
	func look_at():
		print("orb: " + describe_orb())

	func flash():
		orb_flashes += 1
		play_sound("chime")
		print("orb: flash " + str(orb_flashes))
