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


# The inventory is a temporary interface: loaded when it opens, destroyed when it closes. Its
# init() places the items again (they are placed nowhere while it is closed); the selected item
# stays hidden while it is on the cursor.
func layout_inventory():
	if not is_valid(inventory):
		return
	var items = get_inventory()
	for slot in range(len(items)):
		set_interface(items[slot], inventory)
		set_position(items[slot], vec2(36 + 54 * slot, 65))
		set_visible(items[slot], items[slot] != selected_item)


func inventory_open() -> bool:
	return is_valid(inventory) and is_visible(inventory)


# B: fades the inventory in, or closes it.
func toggle_inventory():
	set_visible(verb_coin, False)
	if is_valid(inventory):
		unload_interface(inventory)
	else:
		load_interface("inventory")
		fade_in(inventory, 0.2)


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
	remove_inventory(brass_key)
	remove_inventory(cord)
	add_inventory(tethered_key)
	print("The cord is tied to the brass key.")
	spawn autosave()    # A story point: this game saves here by itself (Saves.sch).


func change_money(amount: int):
	money += amount
	if money < 0:
		money = 0
	update_money_item()
	print("purse: " + get_name(coins))


func update_money_item():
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
			if selected_item == coins:
				deselect_item()
			change_money(-1)
