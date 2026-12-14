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

# The easing and colour tests again, with floating-point contraction forced (fused multiply-add
# wherever the compiler may): they must give the same bits as CoreTests (Easing.h). On x86-64
# the compiler can fuse only with FMA instructions, which are enabled when this machine runs them.
schuimm_add_test(EasingContractionTests SOURCES EasingTests.cpp LIBRARIES Schuimm::Core LABELS unit)
include(CheckCXXSourceRuns)
if(MSVC)
    target_compile_options(EasingContractionTests PRIVATE /fp:contract)
    check_cxx_source_runs([=[
#include <intrin.h>
int main() { int info[4]; __cpuid(info, 1); return ((info[2] >> 12) & 1) && ((info[2] >> 28) & 1) ? 0 : 1; }
]=] SCHUIMM_HOST_RUNS_FMA)
    if(SCHUIMM_HOST_RUNS_FMA)
        target_compile_options(EasingContractionTests PRIVATE /arch:AVX2)
    endif()
else()
    target_compile_options(EasingContractionTests PRIVATE -ffp-contract=fast)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$" AND NOT CMAKE_OSX_ARCHITECTURES MATCHES "arm64")
        set(CMAKE_REQUIRED_FLAGS "-mfma")
        check_cxx_source_runs([=[
int main() { __builtin_cpu_init(); return __builtin_cpu_supports("fma") ? 0 : 1; }
]=] SCHUIMM_HOST_RUNS_FMA)
        unset(CMAKE_REQUIRED_FLAGS)
        if(SCHUIMM_HOST_RUNS_FMA)
            target_compile_options(EasingContractionTests PRIVATE -mfma)
        endif()
    endif()
endif()
