file(MAKE_DIRECTORY "${OUT}")
file(COPY_FILE "${PLAYER}" "${OUT}/Player" ONLY_IF_DIFFERENT)
file(WRITE "${OUT}/Notices.txt" "SCHUIMM ${VERSION}\nThis software uses FreeType. Portions copyright The FreeType Project (www.freetype.org). All rights reserved.\n")
foreach(license freetype/FTL.TXT zlib/LICENSE libpng/LICENSE nlohmann/LICENSE.MIT stb_vorbis/LICENSE miniaudio/LICENSE)
    file(READ "${ROOT}/ThirdParty/${license}" notice)
    file(APPEND "${OUT}/Notices.txt" "\n${license}\n${notice}\n")
endforeach()
file(SHA256 "${OUT}/Player" player)
file(SHA256 "${OUT}/Notices.txt" notices)
file(WRITE "${OUT}/Package.json" "{
  \"format\": 1, \"target\": \"${TARGET_ID}\", \"minimum\": \"${MINIMUM}\",
  \"engine\": \"${VERSION}\", \"compatibility\": \"${COMPAT}\", \"archive\": 1, \"gameRecord\": 2,
  \"files\": {
    \"Player\": {\"role\": \"launcher\", \"mode\": 493, \"sha256\": \"${player}\"},
    \"Notices.txt\": {\"role\": \"notices\", \"mode\": 420, \"sha256\": \"${notices}\"}
  }
}\n")
