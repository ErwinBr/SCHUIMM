add_library(schuimm_editor STATIC Project.cpp Preferences.cpp Authoring.cpp Validation.cpp Inventory.cpp Documents.cpp Transactions.cpp)
add_library(Schuimm::Editor ALIAS schuimm_editor)
target_link_libraries(schuimm_editor PUBLIC Schuimm::FileSystem PRIVATE Schuimm::GameResource Schuimm::ResourceJson)
schuimm_configure_target(schuimm_editor)
