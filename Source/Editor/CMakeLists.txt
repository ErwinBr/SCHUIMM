add_library(schuimm_editor STATIC Process.cpp Events.cpp Build.cpp Script.cpp Project.cpp Preferences.cpp Authoring.cpp Validation.cpp Inventory.cpp Documents.cpp Transactions.cpp)
add_library(Schuimm::Editor ALIAS schuimm_editor)
target_link_libraries(schuimm_editor PUBLIC Schuimm::FileSystem PRIVATE Schuimm::ScriptLexer Schuimm::AdventureApi Schuimm::GameResource Schuimm::ResourceJson)
schuimm_configure_target(schuimm_editor)
