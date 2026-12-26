schuimm_add_test(PlatformTests
    SOURCES KeyMapTests.cpp
    LIBRARIES Schuimm::Platform
    LABELS unit)

# Paths and file I/O; headless.
schuimm_add_test(FileSystemTests
    SOURCES
        FileSystemTests.cpp
        PathTests.cpp
    LIBRARIES Schuimm::FileSystem
    LABELS unit)
target_compile_definitions(FileSystemTests PRIVATE SCHUIMM_TEST_OUTPUT_DIR="${CMAKE_CURRENT_BINARY_DIR}")

# Native integration smoke test: creates a real window and OpenGL context, renders frames and
# shuts down. Needs a display (and on Linux an X server), so it is labelled separately:
#   ctest -L integration
if(SCHUIMM_BUILD_DEMO)
    add_test(NAME EngineDemoSmoke COMMAND EngineDemo --frames 30)
    set_tests_properties(EngineDemoSmoke PROPERTIES LABELS integration RUN_SERIAL TRUE TIMEOUT 60)
    # Runs the game's auto_tour() (menus, doors, every room), which quits the game when it ends;
    # the scripts' clock is real time, so no frame count. A script error fails the run. Saves go
    # to the build tree: the tour saves and loads itself, and the host saves, closes and reopens
    # the game every few seconds.
    set(SCHUIMM_ACTOR_DEMO_SAVES "${CMAKE_CURRENT_BINARY_DIR}/ActorDemoSaves")
    add_test(NAME ActorDemoSmoke COMMAND ActorDemo --auto --save-dir "${SCHUIMM_ACTOR_DEMO_SAVES}")
    # The tour's own assertions (check() in Game.sch) print "CHECK FAILED" and go on.
    set_tests_properties(ActorDemoSmoke PROPERTIES LABELS integration RUN_SERIAL TRUE TIMEOUT 120 FIXTURES_SETUP ActorDemoSaves
                         FAIL_REGULAR_EXPRESSION "CHECK FAILED")
    # A new process loads the save the tour made: the rest of the tour runs from it (nothing of
    # the first process is left) and quits the game. Fails when the save does not load.
    add_test(NAME ActorDemoRelaunch COMMAND ActorDemo --unattended --load tour --save-dir "${SCHUIMM_ACTOR_DEMO_SAVES}")
    set_tests_properties(ActorDemoRelaunch PROPERTIES LABELS integration RUN_SERIAL TRUE TIMEOUT 60 FIXTURES_REQUIRED ActorDemoSaves
                         FAIL_REGULAR_EXPRESSION "CHECK FAILED")
    # The exported ActorDemo (schuimm_export_game), moved and launched as a player would.
    add_test(NAME ExportedGameSmoke
             COMMAND "${CMAKE_COMMAND}" -DRELEASE=${CMAKE_BINARY_DIR}/Export/ActorDemoExport/$<CONFIG>
                     -DLAUNCHER=$<TARGET_FILE:ActorDemoExport> -DWORK=${CMAKE_CURRENT_BINARY_DIR}/ExportedGame/$<CONFIG>
                     -DIDENTIFIER=org.schuimm.actordemo -DFILE=ActorDemo
                     -P "${CMAKE_CURRENT_SOURCE_DIR}/exported_game_smoke.cmake")
    set_tests_properties(ExportedGameSmoke PROPERTIES LABELS integration RUN_SERIAL TRUE TIMEOUT 180)
endif()

if(SCHUIMM_PLATFORM STREQUAL "macOS")
    schuimm_add_test(CocoaFocusTests
        SOURCES CocoaFocusTests.mm
        LIBRARIES Schuimm::Platform
        LABELS integration)
    target_compile_options(CocoaFocusTests PRIVATE -fobjc-arc)
endif()
