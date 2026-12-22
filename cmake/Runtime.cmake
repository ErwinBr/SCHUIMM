# Compatibility is tied to the exact sources of the compiler, player and formats.
file(GLOB_RECURSE inputs CONFIGURE_DEPENDS RELATIVE "${PROJECT_SOURCE_DIR}"
    "Source/*.h" "Source/*.cpp" "Source/*.mm" "Applications/GamePlayer/*.cpp"
    "Applications/GamePlayer/*.h" "Applications/ScriptCompiler/*.cpp")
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
set(SCHUIMM_RUNTIMES "" CACHE PATH "Directory containing the four release packages")
