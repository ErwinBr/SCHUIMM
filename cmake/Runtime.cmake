# Compatibility is tied to the exact sources of the compiler, player and formats.
file(GLOB_RECURSE inputs CONFIGURE_DEPENDS RELATIVE "${PROJECT_SOURCE_DIR}"
    "Source/*.h" "Source/*.cpp" "Source/*.mm" "Applications/GamePlayer/*.cpp"
    "Applications/GamePlayer/*.h" "Applications/ScriptCompiler/*.cpp" "Applications/ScriptCompiler/*.h"
    "Source/*.inc" "Source/*.inl" "ThirdParty/*.h" "ThirdParty/*.hpp" "ThirdParty/*.c"
    "ThirdParty/*.inc" "ThirdParty/*.patch" "ThirdParty/*.diff" "ThirdParty/*.cpp")
list(APPEND inputs "Applications/ToolMain.h" "ThirdParty/README.md")
list(SORT inputs)
set(contract "runtime-v1")
foreach(input IN LISTS inputs)
    if(input MATCHES "^Source/Editor/")
        continue()
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/${input}")
    file(READ "${PROJECT_SOURCE_DIR}/${input}" source)
    string(REPLACE "\r\n" "\n" source "${source}")
    string(SHA256 digest "${source}")
    string(APPEND contract "${input}:${digest}\n")
endforeach()
string(SHA256 SCHUIMM_COMPAT "${contract}")
# Native configurations differ. Match the source/build recipe across all
# players, and additionally bind CI artifacts to the same checkout.
file(GLOB_RECURSE recipes CONFIGURE_DEPENDS RELATIVE "${PROJECT_SOURCE_DIR}"
    "Source/CMakeLists.txt" "Applications/GamePlayer/CMakeLists.txt"
    "Applications/ScriptCompiler/CMakeLists.txt" "ThirdParty/CMakeLists.txt" "cmake/*.cmake")
list(APPEND recipes "CMakeLists.txt")
set(SCHUIMM_REVISION "" CACHE STRING "Source revision for release assembly")
set(provenance "${SCHUIMM_COMPAT}:${SCHUIMM_REVISION}")
foreach(recipe IN LISTS recipes)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/${recipe}")
    file(READ "${PROJECT_SOURCE_DIR}/${recipe}" source)
    string(REPLACE "\r\n" "\n" source "${source}")
    string(SHA256 digest "${source}")
    string(APPEND provenance "${recipe}:${digest}\n")
endforeach()
string(SHA256 SCHUIMM_PROVENANCE "${provenance}")
set(SCHUIMM_RUNTIMES "" CACHE PATH "Directory containing the four release packages")
