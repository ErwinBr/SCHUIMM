# The main menu: a temporary interface that start_game() loads. Its buttons are text objects;
# the game's mouse_pressed() sends them their clicks while a menu is open.

object menu_new_game:
	func click():
		new_game()


object menu_load:
	func click():
		open_saves_menu(True)     # Saves.sch, over the main menu.


object menu_quit:
	func click():
		quit_game()
