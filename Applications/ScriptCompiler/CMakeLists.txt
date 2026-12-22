# schuimmc: the standalone script compiler. Runs without a window, GPU or audio; --game reads the
# game's resources through the game build library (GameBuild.h).
add_executable(schuimmc main.cpp Events.cpp)
target_link_libraries(schuimmc PRIVATE Schuimm::GameBuild Schuimm::ResourceJson) # With the compiler, the adventure API and the file system
schuimm_configure_target(schuimmc)
target_compile_definitions(schuimmc PRIVATE SCHUIMM_COMPAT="${SCHUIMM_COMPAT}")
