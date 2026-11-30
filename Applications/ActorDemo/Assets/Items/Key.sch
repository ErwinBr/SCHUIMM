item:
	func combine_with(other: item):
		if other == get_item("cord"):
			combine_key_and_cord()
		else:
			print("The brass key needs a cord.")
