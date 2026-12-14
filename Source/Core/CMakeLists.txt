add_library(schuimm_core STATIC
    Audio/SoundData.cpp
    Common/Assert.cpp
    Common/BinaryIO.cpp
    Common/Crc32.cpp
    Common/Identifier.cpp
    Common/Error.cpp
    Common/GeometryPredicates.cpp
    Common/Sha256.cpp
    Common/StringBuilder.cpp
    Text/ColorCode.cpp
    Text/TextBlock.cpp
    Text/Utf8.cpp
    Image/Image.cpp
    Image/ImageOperations.cpp
    Input/InputState.cpp
    Input/InputTypes.cpp
    Logging/Logger.cpp
    Logging/StandardSinks.cpp
    Timing/Clock.cpp
)
add_library(Schuimm::Core ALIAS schuimm_core)
target_include_directories(schuimm_core PUBLIC "${PROJECT_SOURCE_DIR}/Source")
target_compile_features(schuimm_core PUBLIC cxx_std_23)
schuimm_configure_target(schuimm_core)

find_package(Threads REQUIRED)
target_link_libraries(schuimm_core PUBLIC Threads::Threads)
