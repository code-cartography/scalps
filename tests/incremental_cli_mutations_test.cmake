if(NOT DEFINED SCALPS_EXECUTABLE)
    message(FATAL_ERROR "SCALPS_EXECUTABLE is required")
endif()
if(NOT DEFINED SCALPS_INDEX_COMPARE)
    message(FATAL_ERROR "SCALPS_INDEX_COMPARE is required")
endif()

function(require_equal actual expected description)
    if(NOT "${actual}" STREQUAL "${expected}")
        message(FATAL_ERROR
            "${description}\nExpected:\n${expected}\nActual:\n${actual}")
    endif()
endfunction()

function(run_scalps result_variable output_variable error_variable)
    execute_process(
        COMMAND "${SCALPS_EXECUTABLE}" ${ARGN}
        WORKING_DIRECTORY "${project_directory}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
    )
    set(${result_variable} "${result}" PARENT_SCOPE)
    set(${output_variable} "${output}" PARENT_SCOPE)
    set(${error_variable} "${error}" PARENT_SCOPE)
endfunction()

function(write_commands first_arguments second_arguments)
    set(first
        "{\"directory\":\"${project_directory}\",\"file\":\"first.cxx\",\"arguments\":[${first_arguments}]}")
    set(second
        "{\"directory\":\"${project_directory}\",\"file\":\"second.cxx\",\"arguments\":[${second_arguments}]}")
    file(WRITE "${project_directory}/build/compile_commands.json"
        "[${first},${second}]")
endfunction()

function(reset_fixture name)
    set(project_directory "${TEST_DIRECTORY}/${name}/project" PARENT_SCOPE)
    set(external_directory "${TEST_DIRECTORY}/${name}/external" PARENT_SCOPE)
    set(project "${TEST_DIRECTORY}/${name}/project")
    set(external "${TEST_DIRECTORY}/${name}/external")
    file(REMOVE_RECURSE "${TEST_DIRECTORY}/${name}")
    file(MAKE_DIRECTORY "${project}/build" "${project}/generated" "${project}/.scalps"
         "${external}")
    file(WRITE "${project}/.scalps/query-driver" "none\n")
    file(WRITE "${project}/shared.hxx"
        "#pragma once\nnamespace fixture { inline int sharedValue() { return 1; } }\n")
    file(WRITE "${project}/generated/value.hxx"
        "#pragma once\nnamespace fixture { inline int generatedValue() { return 2; } }\n")
    file(WRITE "${external}/external.hxx"
        "#pragma once\nnamespace fixture { inline int externalValue() { return 3; } }\n")
    file(WRITE "${project}/first.cxx" [=[#include "shared.hxx"
#include "generated/value.hxx"
#include <external.hxx>
namespace fixture {
int firstValue() { return sharedValue() + generatedValue() + externalValue() + MODE; }
}
]=])
    file(WRITE "${project}/second.cxx" [=[#include "shared.hxx"
namespace fixture { int secondValue() { return sharedValue(); } }
]=])
    file(WRITE "${project}/options.rsp"
        "-std=c++17\n-I${project}\n-I${external}\n-DMODE=1\n")
endfunction()

function(use_standard_commands)
    set(common
        "\"clang++\",\"-std=c++17\",\"-I${project_directory}\",\"-I${external_directory}\"")
    write_commands(
        "${common},\"-DMODE=1\",\"-c\",\"first.cxx\""
        "${common},\"-DMODE=1\",\"-c\",\"second.cxx\"")
endfunction()

function(build_baseline)
    run_scalps(result output error index --full --project-root .)
    require_equal("${result}" "0" "${scenario} baseline exit status")
endfunction()

function(require_incremental_counts output reused reextracted added removed description)
    foreach(pair IN ITEMS
            "reused translation units:${reused}"
            "re-extracted translation units:${reextracted}"
            "added translation units:${added}"
            "removed translation units:${removed}")
        string(REPLACE ":" ";" fields "${pair}")
        list(GET fields 0 label)
        list(GET fields 1 count)
        if(NOT output MATCHES "${label}: ${count}([^0-9]|$)")
            message(FATAL_ERROR "${description} ${label}:\n${output}")
        endif()
    endforeach()
endfunction()

function(compare_with_full description)
    set(full_index "${project_directory}/.scalps/clean.sqlite")
    run_scalps(result output error index --full --project-root .
        --index "${full_index}")
    require_equal("${result}" "0" "${description} clean index status")
    execute_process(
        COMMAND "${SCALPS_INDEX_COMPARE}"
            "${project_directory}/.scalps/index.sqlite" "${full_index}" ${ARGN}
        RESULT_VARIABLE compare_result
        ERROR_VARIABLE compare_error
    )
    require_equal("${compare_result}" "0" "${description} index equivalence")
    require_equal("${compare_error}" "" "${description} comparison stderr")
endfunction()

file(REMOVE_RECURSE "${TEST_DIRECTORY}")
file(MAKE_DIRECTORY "${TEST_DIRECTORY}")

set(scenario "source edit")
reset_fixture(source_edit)
use_standard_commands()
build_baseline()
file(APPEND "${project_directory}/first.cxx"
    "namespace fixture { int sourceEdit() { return 8; } }\n")
run_scalps(result output error index -v --project-root .)
require_equal("${result}" "0" "source edit exit status")
require_incremental_counts("${output}" 1 1 0 0 "source edit")
if(NOT error MATCHES
   "^Indexing 1/1: first.cxx\nFinalizing\\.\\.\\.\n" OR
   error MATCHES "second.cxx")
    message(FATAL_ERROR "source edit extraction set:\n${error}")
endif()
run_scalps(result output error search --limit 1 sourceEdit)
require_equal("${result}" "0" "source edit search status")
if(NOT output MATCHES "fixture::sourceEdit")
    message(FATAL_ERROR "source edit search result:\n${output}")
endif()
compare_with_full("source edit" sourceEdit sharedValue)

set(scenario "shared project header edit")
reset_fixture(shared_header)
use_standard_commands()
build_baseline()
file(APPEND "${project_directory}/shared.hxx"
    "namespace fixture { inline int sharedAdded() { return 9; } }\n")
run_scalps(result output error index -v --project-root .)
require_equal("${result}" "0" "shared header edit exit status")
require_incremental_counts("${output}" 0 2 0 0 "shared header edit")
if(NOT error MATCHES "Indexing 1/2: first.cxx" OR
   NOT error MATCHES "Indexing 2/2: second.cxx" OR
   NOT error MATCHES "Finalizing\\.\\.\\.")
    message(FATAL_ERROR "shared header extraction set:\n${error}")
endif()
compare_with_full("shared header edit" sharedAdded firstValue)

foreach(input_kind IN ITEMS generated external)
    set(scenario "${input_kind} input edit")
    reset_fixture(${input_kind}_input)
    use_standard_commands()
    build_baseline()
    if(input_kind STREQUAL "generated")
        set(changed_input "${project_directory}/generated/value.hxx")
    else()
        set(changed_input "${external_directory}/external.hxx")
    endif()
    file(APPEND "${changed_input}" "// changed ${input_kind} input\n")
    run_scalps(result output error index -v --project-root .)
    require_equal("${result}" "0" "${input_kind} input exit status")
    require_incremental_counts("${output}" 1 1 0 0 "${input_kind} input")
    if(NOT error MATCHES
       "^Indexing 1/1: first.cxx\nFinalizing\\.\\.\\.\n" OR
       error MATCHES "second.cxx")
        message(FATAL_ERROR "${input_kind} extraction set:\n${error}")
    endif()
    compare_with_full("${input_kind} input edit" firstValue ${input_kind}Value)
endforeach()

set(scenario "response file edit")
reset_fixture(response_file)
write_commands(
    "\"clang++\",\"@${project_directory}/options.rsp\",\"-c\",\"first.cxx\""
    "\"clang++\",\"-std=c++17\",\"-I${project_directory}\",\"-c\",\"second.cxx\"")
build_baseline()
file(APPEND "${project_directory}/options.rsp" "-DRESPONSE_CHANGED=1\n")
run_scalps(result output error index -v --project-root .)
require_equal("${result}" "0" "response file edit exit status")
require_incremental_counts("${output}" 1 1 0 0 "response file edit")
compare_with_full("response file edit" firstValue generatedValue)

set(scenario "compile option change")
reset_fixture(compile_option)
use_standard_commands()
build_baseline()
set(common
    "\"clang++\",\"-std=c++17\",\"-I${project_directory}\",\"-I${external_directory}\"")
write_commands(
    "${common},\"-DMODE=2\",\"-c\",\"first.cxx\""
    "${common},\"-DMODE=2\",\"-c\",\"second.cxx\"")
run_scalps(result output error index -v --project-root .)
require_equal("${result}" "0" "compile option change exit status")
require_incremental_counts("${output}" 0 2 0 0 "compile option change")
if(NOT error MATCHES "Indexing 1/2: first.cxx" OR
   NOT error MATCHES "Indexing 2/2: second.cxx")
    message(FATAL_ERROR "compile option extraction set:\n${error}")
endif()
compare_with_full("compile option change" firstValue sharedValue)

set(scenario "new and removed commands")
reset_fixture(command_list)
use_standard_commands()
build_baseline()
file(WRITE "${project_directory}/third.cxx"
    "namespace fixture { int thirdValue() { return 3; } }\n")
file(WRITE "${project_directory}/fourth.cxx"
    "namespace fixture { int fourthValue() { return 4; } }\n")
set(common
    "\"clang++\",\"-std=c++17\",\"-I${project_directory}\",\"-I${external_directory}\"")
set(first
    "{\"directory\":\"${project_directory}\",\"file\":\"first.cxx\",\"arguments\":[${common},\"-DMODE=1\",\"-c\",\"first.cxx\"]}")
set(second
    "{\"directory\":\"${project_directory}\",\"file\":\"second.cxx\",\"arguments\":[${common},\"-DMODE=1\",\"-c\",\"second.cxx\"]}")
set(third
    "{\"directory\":\"${project_directory}\",\"file\":\"third.cxx\",\"arguments\":[${common},\"-DMODE=1\",\"-c\",\"third.cxx\"]}")
set(fourth
    "{\"directory\":\"${project_directory}\",\"file\":\"fourth.cxx\",\"arguments\":[${common},\"-DMODE=1\",\"-c\",\"fourth.cxx\"]}")
file(WRITE "${project_directory}/build/compile_commands.json"
    "[${first},${second},${third},${fourth}]")
run_scalps(result output error index -v --project-root .)
require_equal("${result}" "0" "new command exit status")
require_incremental_counts("${output}" 2 0 2 0 "new command")
run_scalps(result output error search --limit 1 thirdValue)
if(NOT output MATCHES "fixture::thirdValue")
    message(FATAL_ERROR "new file search result:\n${output}")
endif()
run_scalps(result output error search --limit 1 fourthValue)
if(NOT output MATCHES "fixture::fourthValue")
    message(FATAL_ERROR "second new file search result:\n${output}")
endif()
compare_with_full("new commands" thirdValue fourthValue)
file(WRITE "${project_directory}/build/compile_commands.json"
    "[${first},${third}]")
file(REMOVE "${project_directory}/second.cxx"
            "${project_directory}/fourth.cxx")
run_scalps(result output error index -v --project-root .)
require_equal("${result}" "0" "removed command exit status")
require_incremental_counts("${output}" 2 0 0 2 "removed command")
run_scalps(result output error search --limit 1 secondValue)
if(output MATCHES "fixture::secondValue")
    message(FATAL_ERROR "deleted file definition remains:\n${output}")
endif()
compare_with_full("removed command" thirdValue secondValue)

set(scenario "mixed parallel replacements")
reset_fixture(mixed_replacements)
use_standard_commands()
build_baseline()
file(APPEND "${project_directory}/shared.hxx"
    "namespace fixture { inline int mixedShared() { return 5; } }\n")
file(WRITE "${project_directory}/third.cxx"
    "namespace fixture { int mixedAdded() { return 6; } }\n")
set(common
    "\"clang++\",\"-std=c++17\",\"-I${project_directory}\",\"-I${external_directory}\"")
set(first
    "{\"directory\":\"${project_directory}\",\"file\":\"first.cxx\",\"arguments\":[${common},\"-DMODE=1\",\"-c\",\"first.cxx\"]}")
set(second
    "{\"directory\":\"${project_directory}\",\"file\":\"second.cxx\",\"arguments\":[${common},\"-DMODE=2\",\"-c\",\"second.cxx\"]}")
set(third
    "{\"directory\":\"${project_directory}\",\"file\":\"third.cxx\",\"arguments\":[${common},\"-DMODE=1\",\"-c\",\"third.cxx\"]}")
file(WRITE "${project_directory}/build/compile_commands.json"
    "[${first},${second},${third}]")
run_scalps(result output error index -v --project-root .)
require_equal("${result}" "0" "mixed replacement exit status")
require_incremental_counts("${output}" 0 2 1 0 "mixed replacement")
if(NOT error MATCHES "Indexing 1/3: first.cxx" OR
   NOT error MATCHES "Indexing 2/3: second.cxx" OR
   NOT error MATCHES "Indexing 3/3: third.cxx")
    message(FATAL_ERROR "mixed replacement extraction set:\n${error}")
endif()
compare_with_full("mixed replacement" mixedShared mixedAdded secondValue)

set(scenario "multiple commands for one source")
reset_fixture(multiple_commands)
file(APPEND "${project_directory}/first.cxx" [=[
#if MODE == 1
namespace fixture { int firstModeOne() { return MODE; } }
#else
namespace fixture { int firstModeTwo() { return MODE; } }
#endif
]=])
set(common
    "\"clang++\",\"-std=c++17\",\"-I${project_directory}\",\"-I${external_directory}\"")
set(first_one
    "{\"directory\":\"${project_directory}\",\"file\":\"first.cxx\",\"arguments\":[${common},\"-DMODE=1\",\"-c\",\"first.cxx\"]}")
set(first_two
    "{\"directory\":\"${project_directory}\",\"file\":\"first.cxx\",\"arguments\":[${common},\"-DMODE=2\",\"-c\",\"first.cxx\"]}")
set(second
    "{\"directory\":\"${project_directory}\",\"file\":\"second.cxx\",\"arguments\":[${common},\"-DMODE=1\",\"-c\",\"second.cxx\"]}")
file(WRITE "${project_directory}/build/compile_commands.json"
    "[${first_one},${first_two},${second}]")
build_baseline()
run_scalps(result output error search --limit 1 firstModeOne)
if(NOT output MATCHES "fixture::firstModeOne")
    message(FATAL_ERROR "first duplicate command result:\n${output}")
endif()
run_scalps(result output error search --limit 1 firstModeTwo)
if(NOT output MATCHES "fixture::firstModeTwo")
    message(FATAL_ERROR "second duplicate command result:\n${output}")
endif()
file(WRITE "${project_directory}/build/compile_commands.json"
    "[${first_two},${second}]")
run_scalps(result output error index -v --project-root .)
require_equal("${result}" "0" "duplicate source command removal status")
require_incremental_counts("${output}" 2 0 0 1
    "duplicate source command removal")
run_scalps(result output error search --limit 1 firstModeOne)
if(output MATCHES "fixture::firstModeOne")
    message(FATAL_ERROR "removed duplicate command definition remains:\n${output}")
endif()
run_scalps(result output error search --limit 1 firstModeTwo)
require_equal("${result}" "0" "retained duplicate command definition status")
compare_with_full("multiple commands for one source" firstModeOne firstModeTwo)

set(scenario "selective extraction work metrics")
set(project_directory "${TEST_DIRECTORY}/work_metrics/project")
file(REMOVE_RECURSE "${TEST_DIRECTORY}/work_metrics")
file(MAKE_DIRECTORY "${project_directory}/build")
set(commands "")
foreach(unit RANGE 1 12)
    set(source "unit_${unit}.cxx")
    file(WRITE "${project_directory}/${source}"
        "namespace fixture { int unit${unit}Value() { return ${unit}; } }\n")
    set(command
        "{\"directory\":\"${project_directory}\",\"file\":\"${source}\",\"arguments\":[\"clang++\",\"-std=c++17\",\"-c\",\"${source}\"]}")
    if(commands STREQUAL "")
        set(commands "${command}")
    else()
        string(APPEND commands ",${command}")
    endif()
endforeach()
file(WRITE "${project_directory}/build/compile_commands.json" "[${commands}]")
build_baseline()
file(APPEND "${project_directory}/unit_7.cxx"
    "namespace fixture { int selectivelyExtracted() { return 77; } }\n")
run_scalps(result output error index -v --project-root .)
require_equal("${result}" "0" "selective extraction exit status")
require_incremental_counts("${output}" 11 1 0 0 "selective extraction")
if(NOT output MATCHES
   "extraction attempts: 1 successful, 0 failed of 1" OR
   NOT output MATCHES
   "translation units in complete generation: 12")
    message(FATAL_ERROR "selective extraction work summary:\n${output}")
endif()
string(REGEX MATCHALL "Indexing [0-9]+/[0-9]+:"
    extraction_progress "${error}")
list(LENGTH extraction_progress extraction_progress_count)
if(NOT error MATCHES
   "(^|\n)Indexing 1/1: unit_7\\.cxx\nFinalizing\\.\\.\\.\n" OR
   NOT extraction_progress_count EQUAL 1)
    message(FATAL_ERROR "selective extraction progress:\n${error}")
endif()
if(NOT output MATCHES "elapsed time: ([0-9]+\\.[0-9][0-9]) seconds")
    message(FATAL_ERROR "selective extraction elapsed time:\n${output}")
endif()
message(STATUS
    "Selective extraction diagnostic time: ${CMAKE_MATCH_1} seconds")
compare_with_full("selective extraction" selectivelyExtracted unit12Value)
