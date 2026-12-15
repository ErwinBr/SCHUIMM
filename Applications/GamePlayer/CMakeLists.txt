# The game player (GamePlayer.h): the launcher library every exported game links
# (cmake/SchuimmExport.cmake, schuimm_export_game). Its own executable is the exported game's.
add_library(schuimm_game_player STATIC GamePlayer.cpp)
target_include_directories(schuimm_game_player PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(schuimm_game_player PUBLIC
    Schuimm::Application
    Schuimm::GraphicsOpenGL
    Schuimm::Platform
    Schuimm::Adventure
    Schuimm::AudioMiniaudio
    Schuimm::RoomGraphics)
schuimm_configure_target(schuimm_game_player)
