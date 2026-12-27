string(RANDOM LENGTH 12 token)
execute_process(COMMAND "${TEST}" "${BIN}" "${ROOT}/Export café & test ${token}" "${ACTOR}"
                COMMAND_ERROR_IS_FATAL ANY)
