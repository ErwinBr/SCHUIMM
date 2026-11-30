item:
	func combine_with(other: item):
		if other == get_item("brass_key"):
			combine_key_and_cord()
		else:
			print("A cord alone won't help there.")
