foreach(mode IN ITEMS --create --compose)
    string(RANDOM LENGTH 12 id)
    set(dir "${ROOT}/${id}")
    file(MAKE_DIRECTORY "${dir}")
    execute_process(COMMAND "${PLAYER}" "${mode}" "${dir}" COMMAND_ERROR_IS_FATAL ANY)
    execute_process(COMMAND "${COMPILER}" --game Bare.game.json --assets "${dir}/Bare/Assets"
        --compiled-assets "${dir}/Cache" --archive "${dir}/Bare.schuimm" COMMAND_ERROR_IS_FATAL ANY)
    execute_process(COMMAND "${PLAYER}" --game "${dir}/Bare.schuimm" --save-dir "${dir}/Saves"
        --no-error-dialog --no-audio --frames 5 COMMAND_ERROR_IS_FATAL ANY)
endforeach()
