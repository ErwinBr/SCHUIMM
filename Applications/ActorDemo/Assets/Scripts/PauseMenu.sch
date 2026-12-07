# The pause menu (Esc): it pauses the game while it is open. The menu itself is not pauseable
# ("pauseable": false in its resource), so its buttons and its fade work while the game waits.

object pause_resume:
	func click():
		toggle_pause_menu()    # Unloads this menu: the handler ends with it.


object pause_save:
	func click():
		open_saves_menu(False)    # Saves.sch; unloads this menu.


object pause_load:
	func click():
		open_saves_menu(True)


object pause_restart:
	func click():
		restart_game()


object pause_quit:
	func click():
		quit_game()
