if(NOT DEFINED SCALPS_EXECUTABLE)
    message(FATAL_ERROR "SCALPS_EXECUTABLE is required")
endif()
if(NOT DEFINED SCALPS_INDEX_INSPECT)
    message(FATAL_ERROR "SCALPS_INDEX_INSPECT is required")
endif()

file(REMOVE_RECURSE "${TEST_DIRECTORY}")
file(MAKE_DIRECTORY "${TEST_DIRECTORY}")
file(MAKE_DIRECTORY "${TEST_DIRECTORY}/build")
file(MAKE_DIRECTORY "${TEST_DIRECTORY}/configured")
file(MAKE_DIRECTORY "${TEST_DIRECTORY}/malformed")
file(MAKE_DIRECTORY "${TEST_DIRECTORY}/.git/refs/heads")
set(revision "0123456789abcdef0123456789abcdef01234567")
file(WRITE "${TEST_DIRECTORY}/.git/HEAD" "ref: refs/heads/main\n")
file(WRITE "${TEST_DIRECTORY}/.git/refs/heads/main" "${revision}\n")
file(WRITE "${TEST_DIRECTORY}/shared.hxx"
    "namespace fixture { inline int shared() { return 1; } }\n")
file(WRITE "${TEST_DIRECTORY}/source.cxx"
    "#include \"shared.hxx\"\nnamespace fixture { int source() { return shared(); } }\n")
file(WRITE "${TEST_DIRECTORY}/source_second.cxx"
    "#include \"shared.hxx\"\nnamespace fixture { int sourceSecond() { return shared(); } }\n")
file(WRITE "${TEST_DIRECTORY}/malformed.cxx"
    "namespace fixture { int malformed( { return 0; } }\n")
set(compile_command
    "{\"directory\":\"${TEST_DIRECTORY}\",\"file\":\"source.cxx\",\"arguments\":[\"clang++\",\"-std=c++17\",\"-I${TEST_DIRECTORY}\",\"-c\",\"source.cxx\"]}")
set(second_compile_command
    "{\"directory\":\"${TEST_DIRECTORY}\",\"file\":\"source_second.cxx\",\"arguments\":[\"clang++\",\"-std=c++17\",\"-I${TEST_DIRECTORY}\",\"-c\",\"source_second.cxx\"]}")
set(malformed_compile_command
    "{\"directory\":\"${TEST_DIRECTORY}\",\"file\":\"malformed.cxx\",\"arguments\":[\"clang++\",\"-std=c++17\",\"-c\",\"malformed.cxx\"]}")
file(WRITE "${TEST_DIRECTORY}/build/compile_commands.json"
    "[${compile_command},${second_compile_command}]")
file(WRITE "${TEST_DIRECTORY}/configured/compile_commands.json"
    "[${compile_command},{\"directory\":\"${TEST_DIRECTORY}\",\"file\":\"missing.cxx\",\"arguments\":[\"clang++\",\"-c\"]}]")
file(WRITE "${TEST_DIRECTORY}/malformed/compile_commands.json"
    "[${malformed_compile_command}]")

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
    "Indexing summary:\n  compilation commands: 2 accepted of 2\n  translation units: 2 successful, 0 failed of 2\n  extracted appearances: 4\n  repeated appearances: 1\n  skipped definitions: 0\n  conflicting definitions: 0\n  merged definitions: 3\nIndex written: ${TEST_DIRECTORY}/.scalps/index.sqlite\n"
    "index defaults")
require_equal("${error}" "" "index stderr")
execute_process(
    COMMAND "${SCALPS_INDEX_INSPECT}"
        "${TEST_DIRECTORY}/.scalps/index.sqlite"
        "${revision}" 3 fixture::shared fixture::source fixture::sourceSecond
    RESULT_VARIABLE inspect_result
    ERROR_VARIABLE inspect_error
)
require_equal("${inspect_result}" "0" "stored index inspection")
require_equal("${inspect_error}" "" "stored index inspection stderr")
file(GLOB temporary_indexes
    "${TEST_DIRECTORY}/.scalps/index.sqlite.tmp-*")
if(temporary_indexes)
    message(FATAL_ERROR "temporary indexes remain: ${temporary_indexes}")
endif()

run_scalps(result output error index
    --compile-commands configured
    --project-root .
    --index state/search.sqlite)
require_equal("${result}" "1" "incomplete command exit status")
require_equal("${output}"
    "Indexing summary:\n  compilation commands: 1 accepted of 2\n  translation units: 1 successful, 0 failed of 1\n  extracted appearances: 2\n  repeated appearances: 0\n  skipped definitions: 0\n  conflicting definitions: 0\n  merged definitions: 2\n"
    "incomplete command summary")
if(NOT error MATCHES
    "scalps: error: compilation command 2 \\(missing.cxx\\): translation-unit file does not exist or is not a regular file")
    message(FATAL_ERROR "missing source diagnostic:\n${error}")
endif()
if(NOT error MATCHES "indexing was incomplete; no index was written")
    message(FATAL_ERROR "incomplete index error:\n${error}")
endif()
if(EXISTS "${TEST_DIRECTORY}/state/search.sqlite")
    message(FATAL_ERROR "incomplete indexing created a database")
endif()

run_scalps(result output error index
    --compile-commands malformed
    --index .scalps/index.sqlite)
require_equal("${result}" "1" "parse failure exit status")
if(NOT output MATCHES "translation units: 0 successful, 1 failed of 1")
    message(FATAL_ERROR "parse failure summary:\n${output}")
endif()
if(NOT error MATCHES "malformed.cxx:[0-9]+:[0-9]+:")
    message(FATAL_ERROR "parse failure location:\n${error}")
endif()
execute_process(
    COMMAND "${SCALPS_INDEX_INSPECT}"
        "${TEST_DIRECTORY}/.scalps/index.sqlite"
        "${revision}" 3 fixture::shared fixture::source fixture::sourceSecond
    RESULT_VARIABLE inspect_result
    ERROR_VARIABLE inspect_error
)
require_equal("${inspect_result}" "0" "incomplete run preserves index")
require_equal("${inspect_error}" "" "preserved index inspection stderr")

file(WRITE "${TEST_DIRECTORY}/occupied" "not a directory\n")
run_scalps(result output error index --index occupied/index.sqlite)
require_equal("${result}" "2" "storage path failure exit status")
require_equal("${output}" "" "storage path preflight stdout")
if(NOT error MATCHES "index parent is not a directory")
    message(FATAL_ERROR "storage path failure:\n${error}")
endif()

run_scalps(result output error index --compile-commands missing.json)
require_equal("${result}" "2" "missing compilation database exit status")
require_equal("${output}" "" "missing compilation database stdout")
if(NOT error MATCHES "compilation database path does not exist")
    message(FATAL_ERROR "missing compilation database error:\n${error}")
endif()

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
