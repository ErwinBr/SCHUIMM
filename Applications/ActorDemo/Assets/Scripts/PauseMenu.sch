# The pause menu (Esc): loaded and faded in on request, faded out and unloaded again.

object pause_resume:
	func click():
		toggle_pause_menu()    # Unloads this menu: the handler ends with it.


object pause_restart:
	func click():
		restart_game()


object pause_quit:
	func click():
		quit_game()
