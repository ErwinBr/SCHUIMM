# Resource layer: asset location, identification, CPU-side loading and decoding, caching.
# Depends on Core and the file system layer only: no windowing, no graphics API. libpng and zlib
# are private implementation details (only Image/PngDecoder.cpp includes png.h). FreeType is
# private too (only Font/FontFace.cpp includes its headers), and so is stb_vorbis (only
# Audio/VorbisDecoder.cpp).
add_library(schuimm_resource STATIC
    AssetLocator.cpp
    AssetPath.cpp
    Audio/VorbisDecoder.cpp
    Audio/WavDecoder.cpp
    Font/FontFace.cpp
    GameArchive.cpp
    Image/ImageDecoder.cpp
    Image/IconSet.cpp
    Image/ImageLoader.cpp
    Image/PngDecoder.cpp
    Image/PngEncoder.cpp
    CompiledResource.cpp
    RecordIO.cpp)
add_library(Schuimm::Resource ALIAS schuimm_resource)
target_link_libraries(schuimm_resource
    PUBLIC Schuimm::Core Schuimm::FileSystem
    PRIVATE Schuimm::ThirdParty::PNG Schuimm::ThirdParty::FreeType Schuimm::ThirdParty::StbVorbis)
schuimm_configure_target(schuimm_resource)

# Shared decoding helpers for the engine's JSON resource formats (rooms, animations, actors).
# Internal: libraries link it PRIVATE and include Resource/Json/JsonDecoder.h only from .cpp
# files, so nlohmann/json never appears in a public header.
add_library(schuimm_resource_json STATIC
    Json/JsonDecoder.cpp)
add_library(Schuimm::ResourceJson ALIAS schuimm_resource_json)
target_link_libraries(schuimm_resource_json
    PUBLIC Schuimm::Resource Schuimm::ThirdParty::Json)
schuimm_configure_target(schuimm_resource_json)
if(MSVC)
    # nlohmann's sax_parse also instantiates its binary reader, whose byte swap has code after a
    # constant branch (C4702).
    set_source_files_properties(Json/JsonDecoder.cpp PROPERTIES COMPILE_OPTIONS /wd4702)
endif()
