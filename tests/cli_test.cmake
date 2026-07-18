if(NOT DEFINED SCALPS_EXECUTABLE)
    message(FATAL_ERROR "SCALPS_EXECUTABLE is required")
endif()

file(REMOVE_RECURSE "${TEST_DIRECTORY}")
file(MAKE_DIRECTORY "${TEST_DIRECTORY}")

function(run_scalps result_variable output_variable error_variable)
    execute_process(
        COMMAND "${SCALPS_EXECUTABLE}" ${ARGN}
        WORKING_DIRECTORY "${TEST_DIRECTORY}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
    )
    set(${result_variable} "${result}" PARENT_SCOPE)
    set(${output_variable} "${output}" PARENT_SCOPE)
    set(${error_variable} "${error}" PARENT_SCOPE)
endfunction()

function(require_equal actual expected description)
    if(NOT "${actual}" STREQUAL "${expected}")
        message(FATAL_ERROR
            "${description}\nExpected:\n${expected}\nActual:\n${actual}")
    endif()
endfunction()

run_scalps(result output error --help)
require_equal("${result}" "0" "--help exit status")
if(NOT output MATCHES "scalps index.*scalps search")
    message(FATAL_ERROR "--help does not describe both commands:\n${output}")
endif()
require_equal("${error}" "" "--help stderr")

run_scalps(result output error index)
require_equal("${result}" "0" "index exit status")
require_equal("${output}"
    "index command ready\ncompilation database: build/compile_commands.json\nindex: .scalps/index.sqlite\n"
    "index defaults")
require_equal("${error}" "" "index stderr")

run_scalps(result output error index
    --compile-commands configured/compile_commands.json
    --index state/search.sqlite)
require_equal("${result}" "0" "index options exit status")
require_equal("${output}"
    "index command ready\ncompilation database: configured/compile_commands.json\nindex: state/search.sqlite\n"
    "index options")
require_equal("${error}" "" "index options stderr")

run_scalps(result output error search set line wrap mode)
require_equal("${result}" "0" "search exit status")
require_equal("${output}"
    "search command ready\nindex: .scalps/index.sqlite\nquery: set line wrap mode\n"
    "search defaults")
require_equal("${error}" "" "search stderr")

run_scalps(result output error search)
require_equal("${result}" "2" "missing query exit status")
require_equal("${output}" "" "missing query stdout")
require_equal("${error}"
    "scalps: error: search requires a query\nTry 'scalps --help' for usage.\n"
    "missing query stderr")

run_scalps(result output error unknown)
require_equal("${result}" "2" "unknown command exit status")
require_equal("${output}" "" "unknown command stdout")
require_equal("${error}"
    "scalps: error: unknown command 'unknown'\nTry 'scalps --help' for usage.\n"
    "unknown command stderr")
