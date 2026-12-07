# Saving and loading in this game: a save menu and a load menu (from the pause menu and the main
# menu), quicksave (F5), quickload (F9) and one autosave. Everything here is this game's own
# policy, written with the ordinary save functions: four save slots, saves listed four to a page,
# newest first. The engine has no save menu, no slots and no save policy of its own.
#
# What a save keeps is the whole game as it is: walking actors, speech, music, waiting scripts,
# and the script that called save_game() itself, which continues after the call again whenever
# the save is loaded. So "Saved." shows once after saving and once more after loading.

var menu_preview: image            # The game as it was when the pause menu opened (Esc).
var saves_loading: bool = False    # The menu lists saves to load; otherwise slots to save in.
var saves_page: int = 0
var saves_shown: array[string] = []   # The save ids of the rows, top to bottom.
var saves_selected: int = -1       # The chosen row of the load menu.
var notice_task: coroutine


# A short message at the top of the screen for a few seconds.
func show_notice(text: string):
	cancel(notice_task)
	notice_task = spawn notice_for(text)


func notice_for(text: string):
	set_text(notice_text, text)
	set_visible(notice, True)
	wait(2.5)
	set_visible(notice, False)


# The name a save gets: where the player is.
func room_title() -> string:
	var current = get_current_room()
	if current == courtyard:
		return "Courtyard"
	if current == hall:
		return "Hall"
	if current == garden:
		return "Garden"
	if current == kitchen:
		return "Kitchen"
	return "Title screen"


# 754.2 seconds as "12:34".
func playtime_text(seconds: float) -> string:
	var total: int = int(seconds)
	var rest: int = total % 60
	var text: string = str(total // 60) + ":"
	if rest < 10:
		text += "0"
	return text + str(rest)


func row_of(index: int) -> object:
	if index == 0:
		return saves_row_1
	if index == 1:
		return saves_row_2
	if index == 2:
		return saves_row_3
	return saves_row_4


func thumb_of(index: int) -> object:
	if index == 0:
		return saves_thumb_1
	if index == 1:
		return saves_thumb_2
	if index == 2:
		return saves_thumb_3
	return saves_thumb_4


# One row: the save's thumbnail (or none), name, date and playtime; an empty slot says so.
func show_row(index: int):
	var row: object = row_of(index)
	var thumb: object = thumb_of(index)
	reset_image(thumb)
	set_text_color(row, "#F9E7BF")
	if index >= len(saves_shown):
		set_visible(row, False)
		return
	set_visible(row, True)
	var id: string = saves_shown[index]
	var label: string = ""
	if not saves_loading:
		label = "Slot " + str(index + 1) + ": "
	if not has_save(id):
		set_text(row, label + "empty")
		return
	var details: string = get_save_date(id) + "   " + playtime_text(get_save_playtime(id)) + " played"
	var picture: image = get_save_thumbnail(id)
	if picture != None:
		set_image(thumb, picture, vec2(80, 45))
	else:
		details += "   (no preview)"
	set_text(row, label + get_save_name(id) + "\n" + details)


# The rows of the current page, and which buttons apply.
func fill_saves_menu():
	saves_shown = []
	saves_selected = -1
	set_text(saves_status, "")
	if saves_loading:
		set_text(saves_title, "Load game")
		var all: array[string] = get_saves()
		if get_save_error() != "":
			set_text(saves_status, get_save_error())
		elif len(all) == 0:
			set_text(saves_status, "There are no saves yet.")
		var first: int = saves_page * 4
		for i in range(4):
			if first + i < len(all):
				append(saves_shown, all[first + i])
		set_visible(saves_newer, saves_page > 0)
		set_visible(saves_older, first + 4 < len(all))
	else:
		set_text(saves_title, "Save game")
		saves_shown = ["slot_1", "slot_2", "slot_3", "slot_4"]
		set_visible(saves_newer, False)
		set_visible(saves_older, False)
	set_visible(saves_load, saves_loading)
	set_visible(saves_delete, saves_loading)
	for i in range(4):
		show_row(i)


# The pause menu's Save game and Load game, and the main menu's Load game. From the pause menu
# the game stays paused; the pause menu goes (the save menu takes its place).
func open_saves_menu(loading: bool):
	saves_loading = loading
	saves_page = 0
	if not is_valid(saves_menu):
		load_interface("saves_menu")
	fill_saves_menu()
	fade_in(saves_menu, 0.2)
	if is_valid(pause_menu):
		unload_interface(pause_menu)   # Ends the pause menu's click handler (this caller) too.


# Close (or Esc): back to the game, or to the main menu if that is where it was opened.
func close_saves_menu():
	if not is_valid(saves_menu):
		return
	fade_out(saves_menu, 0.2)
	unload_interface(saves_menu)
	if not is_valid(main_menu):
		resume_game()


# A click while the menu is open. It runs in the game's mouse_pressed(), a coroutine of the whole
# game session, so closing the menu does not end it (an object's click handler would end with
# the menu).
func saves_menu_click(target: entity):
	if target == saves_close:
		close_saves_menu()
		return
	if target == saves_newer:
		saves_page -= 1
		fill_saves_menu()
		return
	if target == saves_older:
		saves_page += 1
		fill_saves_menu()
		return
	if target == saves_load:
		load_selected()
		return
	if target == saves_delete:
		delete_selected()
		return
	for i in range(len(saves_shown)):
		if target == row_of(i):
			if saves_loading:
				choose_save(i)
			else:
				save_in_slot(i)
			return


# Saving: the menu closes first (it is not part of the save) and the game resumes; the picture
# is the one taken when the pause menu opened.
func save_in_slot(index: int):
	var id: string = saves_shown[index]
	var name: string = "Slot " + str(index + 1) + ": " + room_title()
	close_saves_menu()
	var saved: bool
	if menu_preview != None:
		saved = save_game(id, name, menu_preview)
	else:
		saved = save_game(id, name)
	if saved:
		show_notice("Saved in slot " + str(index + 1) + ".")
	else:
		show_notice(get_save_error())


func choose_save(index: int):
	saves_selected = index
	for i in range(len(saves_shown)):
		set_text_color(row_of(i), "#F9E7BF")
	set_text_color(row_of(index), "#F6CA74")
	set_text(saves_status, "Load or delete \"" + get_save_name(saves_shown[index]) + "\"?")


# Loading replaces the game, menus and all; it only returns when the save cannot be loaded
# (damaged, or made by another version of the game), and then the game goes on as it was.
func load_selected():
	if saves_selected < 0:
		set_text(saves_status, "Choose a save first.")
		return
	set_text(saves_status, "Loading...")
	if not load_game(saves_shown[saves_selected]):
		set_text(saves_status, get_save_error())


func delete_selected():
	if saves_selected < 0:
		set_text(saves_status, "Choose a save first.")
		return
	var id: string = saves_shown[saves_selected]
	if delete_save(id):
		fill_saves_menu()
		set_text(saves_status, "Deleted.")
	else:
		set_text(saves_status, get_save_error())


# F5: during play only (not in a menu). The thumbnail is the frame at the moment of saving.
func quicksave():
	if not is_valid(get_current_room()) or is_valid(main_menu) or is_valid(pause_menu) or is_valid(saves_menu):
		show_notice("Quicksave works during play.")
		return
	if save_game("quicksave", "Quicksave: " + room_title()):
		show_notice("Quicksaved.")
	else:
		show_notice(get_save_error())


# F9: also from the title screen and the menus.
func quickload():
	if not has_save("quicksave"):
		if get_save_error() != "":
			show_notice(get_save_error())
		else:
			show_notice("There is no quicksave yet.")
		return
	if not load_game("quicksave"):
		show_notice(get_save_error())


# The one autosave of this game, when the key is tied to the cord (Inventory.sch).
func autosave():
	if save_game("autosave", "Autosave: the key on a cord"):
		show_notice("Autosaved.")
	else:
		print("autosave failed: " + get_save_error())
