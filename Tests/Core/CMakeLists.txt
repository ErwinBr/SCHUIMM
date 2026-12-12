schuimm_add_test(CoreTests
    SOURCES
        ApplicationTests.cpp
        CheckedMathTests.cpp
        ClockTests.cpp
        CommonTests.cpp
        EasingTests.cpp
        ImageTests.cpp
        InputStateTests.cpp
        LoggerTests.cpp
        PresentationTests.cpp
        Sha256Tests.cpp
        Transform2DTests.cpp
        Utf8Tests.cpp
        WideMathTests.cpp
    LIBRARIES Schuimm::Application
    LABELS unit)
target_compile_definitions(CoreTests PRIVATE SCHUIMM_TEST_OUTPUT_DIR="${CMAKE_CURRENT_BINARY_DIR}")
