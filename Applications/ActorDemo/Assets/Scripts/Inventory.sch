# Item identity comes from the game session. Quantities, selection and layout are game rules.
var selected_item: item
var saved_inventory: array[item] = []
var saved_money: int = 0
var has_snapshot: bool = False
var money: int = 0


interface:
	func init():
		layout_inventory()


func inventory_changed():
	layout_inventory()


func layout_inventory():
	var scene = get_interface("inventory")
	var items = get_inventory()
	for slot in range(len(items)):
		set_interface(items[slot], scene)
		set_position(items[slot], vec2(36 + 54 * slot, 65))


func toggle_inventory():
	var scene = get_interface("inventory")
	set_visible(get_interface("verb_coin"), False)
	set_visible(scene, not is_visible(scene))


func select_item(choice: item):
	selected_item = choice
	set_visible(choice, False)
	set_cursor(choice)
	print("selected: " + get_name(choice))


func deselect_item():
	if is_valid(selected_item):
		set_visible(selected_item, True)
	selected_item = None
	mouse_over_changed(get_mouse_over())


func use_on_inventory(target: item):
	if is_valid(selected_item):
		var tool = selected_item
		deselect_item()
		if not trigger_event(tool, "combine_with", target):
			print("Those items don't fit together.")
	else:
		select_item(target)
		toggle_inventory()


func combine_key_and_cord():
	remove_inventory(get_item("brass_key"))
	remove_inventory(get_item("cord"))
	add_inventory(get_item("tethered_key"))
	print("The cord is tied to the brass key.")


func change_money(amount: int):
	money += amount
	if money < 0:
		money = 0
	update_money_item()
	print("purse: " + get_name(get_item("coins")))


func update_money_item():
	var coins = get_item("coins")
	if money == 1:
		set_name(coins, "1 coin")
	else:
		set_name(coins, str(money) + " coins")
	if money > 0:
		add_inventory(coins)
	else:
		remove_inventory(coins)


object close:
	func click():
		toggle_inventory()


object save:
	func click():
		saved_inventory = get_inventory()
		saved_money = money
		has_snapshot = True
		print("inventory snapshot taken")


object load:
	func click():
		if has_snapshot:
			deselect_item()
			set_inventory(saved_inventory)
			money = saved_money
			update_money_item()
			print("inventory snapshot restored")


object spend:
	func click():
		if money > 0:
			if selected_item == get_item("coins"):
				deselect_item()
			change_money(-1)
