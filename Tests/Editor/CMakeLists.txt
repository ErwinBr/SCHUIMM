schuimm_add_test(EditorTests SOURCES EditorTests.cpp ResourceTests.cpp SheetTests.cpp AnimationEditTests.cpp RigEditTests.cpp NameTests.cpp BuildTests.cpp LIBRARIES Schuimm::Editor Schuimm::ResourceJson Schuimm::GameBuild LABELS unit)
target_compile_definitions(EditorTests PRIVATE
    EDITOR_TEST_ROOT="${CMAKE_CURRENT_BINARY_DIR}"
    ACTOR_ROOT="${PROJECT_SOURCE_DIR}/Applications/ActorDemo")

if(TARGET schuimmc AND TARGET schuimm_game_player)
    add_executable(BarePlayer BarePlayer.cpp)
    target_link_libraries(BarePlayer PRIVATE schuimm_game_player Schuimm::Editor Schuimm::ResourceJson)
    schuimm_configure_target(BarePlayer)
    add_test(NAME BareGame COMMAND "${CMAKE_COMMAND}" -DROOT=${CMAKE_CURRENT_BINARY_DIR}/Launch
        -DCOMPILER=$<TARGET_FILE:schuimmc> -DPLAYER=$<TARGET_FILE:BarePlayer>
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Launch.cmake")
    set_tests_properties(BareGame PROPERTIES LABELS integration RUN_SERIAL TRUE TIMEOUT 60)
endif()
if(TARGET schuimmc)
    add_dependencies(EditorTests schuimmc)
    target_compile_definitions(EditorTests PRIVATE TEST_COMPILER="$<TARGET_FILE:schuimmc>")
endif()
add_executable(EditorProcessProbe ProcessProbe.cpp)
target_link_libraries(EditorProcessProbe PRIVATE Schuimm::Editor)
schuimm_configure_target(EditorProcessProbe)
add_dependencies(EditorTests EditorProcessProbe)
target_compile_definitions(EditorTests PRIVATE TEST_PROBE="$<TARGET_FILE:EditorProcessProbe>")

if(SCHUIMM_BUILD_DEVKIT)
    add_executable(ExportTests ExportTests.cpp)
    target_link_libraries(ExportTests PRIVATE Schuimm::Editor)
    schuimm_configure_target(ExportTests)
    if(SCHUIMM_RUNTIMES)
        add_test(NAME ExportMatrix COMMAND "${CMAKE_COMMAND}"
            "-DTEST=$<TARGET_FILE:ExportTests>" "-DBIN=$<TARGET_FILE_DIR:DevKit>"
            "-DACTOR=${PROJECT_SOURCE_DIR}/Applications/ActorDemo/ActorDemo.schuimm-project.json"
            "-DROOT=${CMAKE_CURRENT_BINARY_DIR}" -P "${CMAKE_CURRENT_SOURCE_DIR}/Matrix.cmake")
        add_test(NAME DevKit-export COMMAND "${CMAKE_COMMAND}" "-DAPP=$<TARGET_FILE:DevKit>"
            "-DROOT=${CMAKE_CURRENT_BINARY_DIR}" -P "${CMAKE_CURRENT_SOURCE_DIR}/ExportDesk.cmake")
        set_tests_properties(DevKit-export PROPERTIES RUN_SERIAL TRUE LABELS "integration;devkit" TIMEOUT 150)
        set_tests_properties(ExportMatrix PROPERTIES LABELS "integration;devkit" TIMEOUT 300)
    endif()
endif()
