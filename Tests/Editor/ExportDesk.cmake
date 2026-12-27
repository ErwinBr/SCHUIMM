string(RANDOM LENGTH 12 token)
execute_process(COMMAND "${APP}" --test-export "${ROOT}/Studio café & test ${token}"
                TIMEOUT 140 COMMAND_ERROR_IS_FATAL ANY)
