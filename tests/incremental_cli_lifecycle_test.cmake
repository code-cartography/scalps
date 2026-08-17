foreach(required IN ITEMS SCALPS_EXECUTABLE SCALPS_INDEX_PREPARE CLANG_COMPILER
                          CLANG_PCH_COMPILER CLANG_RESOURCE_DIRECTORY)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} is required")
    endif()
endforeach()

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

function(prepare_index mode)
    execute_process(
        COMMAND "${SCALPS_INDEX_PREPARE}" "${index_path}" "${mode}"
        RESULT_VARIABLE result
        ERROR_VARIABLE error
    )
    require_equal("${result}" "0" "prepare ${mode} index")
    require_equal("${error}" "" "prepare ${mode} stderr")
endfunction()

function(write_commands first_extra)
    set(common "\"${CLANG_COMPILER}\",\"-std=c++17\",\"-I${project_directory}\"")
    set(first
        "{\"directory\":\"${project_directory}\",\"file\":\"first.cxx\",\"arguments\":[${common}${first_extra},\"-c\",\"first.cxx\"]}")
    set(second
        "{\"directory\":\"${project_directory}\",\"file\":\"second.cxx\",\"arguments\":[${common},\"-c\",\"second.cxx\"]}")
    file(WRITE "${project_directory}/build/compile_commands.json"
        "[${first},${second}]")
endfunction()

function(reset_fixture name)
    set(directory "${TEST_DIRECTORY}/${name}")
    file(REMOVE_RECURSE "${directory}")
    file(MAKE_DIRECTORY "${directory}/build" "${directory}/.scalps")
    # Lifecycle coverage is for unqueried incremental behavior. Disable Nix
    # store auto-authorization when the test clang lives under /nix/store/.
    file(WRITE "${directory}/.scalps/query-driver" "none\n")
    file(WRITE "${directory}/shared.hxx"
        "#pragma once\nnamespace fixture { inline int sharedValue() { return 4; } }\n")
    file(WRITE "${directory}/first.cxx" [=[#include "shared.hxx"
namespace fixture { int firstValue() { return sharedValue(); } }
]=])
    file(WRITE "${directory}/second.cxx" [=[#include "shared.hxx"
namespace fixture { int secondValue() { return sharedValue(); } }
]=])
    set(project_directory "${directory}" PARENT_SCOPE)
    set(index_path "${directory}/.scalps/index.sqlite" PARENT_SCOPE)
endfunction()

function(build_baseline)
    run_scalps(result output error index --full --project-root .)
    require_equal("${result}" "0" "${scenario} baseline status")
endfunction()

function(require_full_rebuild output error description)
    if(NOT output MATCHES
       "translation units: 2 successful, 0 failed of 2" OR
       output MATCHES "Incremental work:" OR
       NOT output MATCHES "Index written:" OR
       NOT error MATCHES "Indexing 1/2: first.cxx" OR
       NOT error MATCHES "Indexing 2/2: second.cxx" OR
       NOT error MATCHES "Finalizing\\.\\.\\.")
        message(FATAL_ERROR "${description} did not rebuild fully:\n${output}\n${error}")
    endif()
endfunction()

function(require_old_index_searchable description)
    run_scalps(result output error search --limit 1 firstValue)
    require_equal("${result}" "0" "${description} search status")
    if(NOT output MATCHES "fixture::firstValue")
        message(FATAL_ERROR "${description} search result:\n${output}")
    endif()
endfunction()

file(REMOVE_RECURSE "${TEST_DIRECTORY}")
file(MAKE_DIRECTORY "${TEST_DIRECTORY}")

set(scenario "extractor change")
reset_fixture(extractor)
write_commands("")
build_baseline()
prepare_index(extractor)
run_scalps(result output error index -v --project-root .)
require_equal("${result}" "0" "extractor change status")
if(NOT output MATCHES "reused translation units: 0" OR
   NOT output MATCHES "re-extracted translation units: 2" OR
   NOT output MATCHES "extraction attempts: 2 successful, 0 failed of 2")
    message(FATAL_ERROR "extractor change work:\n${output}")
endif()

set(scenario "ranking change")
reset_fixture(ranking)
write_commands("")
build_baseline()
prepare_index(ranking)
run_scalps(result output error index -v --project-root .)
require_equal("${result}" "0" "ranking change status")
if(NOT output MATCHES "reused translation units: 2" OR
   NOT output MATCHES "re-extracted translation units: 0" OR
   NOT output MATCHES "extraction attempts: 0 successful, 0 failed of 0")
    message(FATAL_ERROR "ranking change work:\n${output}")
endif()
if(NOT error MATCHES "^Finalizing\\.\\.\\.\n$")
    message(FATAL_ERROR "ranking change progress:\n${error}")
endif()

foreach(case IN ITEMS previous-schema missing-manifest incompatible-manifest
                      corrupt-artifacts)
    set(scenario "${case}")
    reset_fixture(${case})
    write_commands("")
    build_baseline()
    prepare_index(${case})
    run_scalps(result output error index -v --project-root .)
    require_equal("${result}" "0" "${case} recovery status")
    require_full_rebuild("${output}" "${error}" "${case} recovery")
endforeach()

set(scenario "missing dependency")
reset_fixture(missing_dependency)
write_commands("")
build_baseline()
file(REMOVE "${project_directory}/shared.hxx")
run_scalps(result output error index --project-root .)
require_equal("${result}" "1" "missing dependency status")
if(NOT output MATCHES "re-extracted translation units: 2" OR
   NOT output MATCHES "extraction attempts: 0 successful, 2 failed of 2")
    message(FATAL_ERROR "missing dependency re-extraction:\n${output}")
endif()
if(NOT error MATCHES "Finalizing\\.\\.\\.")
    message(FATAL_ERROR "missing dependency finalizing:\n${error}")
endif()
require_old_index_searchable("missing dependency preserves index")

set(scenario "parallel extraction failure")
reset_fixture(parallel_failure)
write_commands("")
build_baseline()
file(APPEND "${project_directory}/shared.hxx"
    "namespace fixture { inline int unpublishedValue() { return 8; } }\n")
file(WRITE "${project_directory}/first.cxx"
    "namespace fixture { int broken( { return 0; } }\n")
run_scalps(result output error index -v --project-root .)
require_equal("${result}" "1" "parallel extraction failure status")
if(NOT output MATCHES
       "extraction attempts: 1 successful, 1 failed of 2" OR
   NOT error MATCHES "Indexing 1/2: first.cxx" OR
   NOT error MATCHES "Indexing 2/2: second.cxx" OR
   NOT error MATCHES "indexing was incomplete; no index was written")
    message(FATAL_ERROR
        "parallel extraction failure result:\n${output}\n${error}")
endif()
require_old_index_searchable("parallel failure preserves index")
run_scalps(result output error search --limit 1 unpublishedValue)
require_equal("${result}" "0" "parallel unpublished search status")
if(output MATCHES "fixture::unpublishedValue")
    message(FATAL_ERROR
        "parallel failure published a successful sibling:\n${output}")
endif()

set(scenario "response file expansion failure")
reset_fixture(response_file_failure)
set(response_file "${project_directory}/options.rsp")
file(WRITE "${response_file}" "-DRESPONSE_BASELINE=1\n")
write_commands(",\"@${response_file}\"")
build_baseline()
file(WRITE "${response_file}" "@${response_file}\n")
run_scalps(result output error index --project-root .)
require_equal("${result}" "1" "response file expansion failure status")
if(NOT output MATCHES "extraction attempts: 0 successful, 1 failed of 1" OR
   NOT error MATCHES "cannot expand response files" OR
   NOT error MATCHES "indexing was incomplete; no index was written" OR
   NOT error MATCHES "Finalizing\\.\\.\\.")
    message(FATAL_ERROR
        "response file expansion failure result:\n${output}\n${error}")
endif()
require_old_index_searchable("response file failure preserves index")

set(scenario "unreadable dependency")
reset_fixture(unreadable_dependency)
write_commands("")
build_baseline()
file(REMOVE "${project_directory}/shared.hxx")
file(MAKE_DIRECTORY "${project_directory}/shared.hxx")
run_scalps(result output error index --project-root .)
require_equal("${result}" "1" "unreadable dependency status")
if(output MATCHES "Incremental work:" OR
   NOT output MATCHES "translation units: 0 successful, 2 failed of 2" OR
   NOT error MATCHES "indexing was incomplete; no index was written" OR
   NOT error MATCHES "Finalizing\\.\\.\\.")
    message(FATAL_ERROR "unreadable dependency fallback:\n${output}\n${error}")
endif()
require_old_index_searchable("unreadable dependency preserves index")

foreach(mode IN ITEMS modules pch)
    set(scenario "unsupported ${mode}")
    reset_fixture(${mode})
    write_commands("")
    build_baseline()
    if(mode STREQUAL "modules")
        write_commands(",\"-fmodules\"")
    else()
        # Build an empty PCH with the unwrapped Clang frontend and scalps'
        # resource directory so predefined macros match in-process extraction.
        # Using the project header as the PCH body conflicts with the normal
        # #include, and Nix wrappers inject PIC/optimize flags that diverge.
        file(WRITE "${project_directory}/empty.hxx" "")
        execute_process(
            COMMAND "${CLANG_PCH_COMPILER}"
                -resource-dir "${CLANG_RESOURCE_DIRECTORY}"
                -std=c++17
                -x c++-header empty.hxx
                -o empty.pch
            WORKING_DIRECTORY "${project_directory}"
            RESULT_VARIABLE pch_result
            ERROR_VARIABLE pch_error
        )
        if(NOT pch_result EQUAL 0)
            message(FATAL_ERROR
                "create precompiled header failed:\n${pch_error}")
        endif()
        write_commands(
            ",\"-include-pch\",\"${project_directory}/empty.pch\"")
    endif()
    run_scalps(result output error index -v --project-root .)
    require_equal("${result}" "0" "unsupported ${mode} status")
    require_full_rebuild("${output}" "${error}" "unsupported ${mode}")
endforeach()

set(scenario "forced full rebuild")
reset_fixture(forced_full)
write_commands("")
build_baseline()
file(APPEND "${project_directory}/first.cxx"
    "namespace fixture { int forcedFullAdded() { return 7; } }\n")
run_scalps(result output error index --full -v --project-root .)
require_equal("${result}" "0" "forced full status")
require_full_rebuild("${output}" "${error}" "forced full")
run_scalps(result output error search --limit 1 forcedFullAdded)
if(NOT output MATCHES "fixture::forcedFullAdded")
    message(FATAL_ERROR "forced full search result:\n${output}")
endif()

set(scenario "failed incremental retry")
reset_fixture(retry)
write_commands("")
build_baseline()
file(WRITE "${project_directory}/first.cxx"
    "namespace fixture { int broken( { return 0; } }\n")
run_scalps(result output error index --project-root .)
require_equal("${result}" "1" "failed incremental status")
if(NOT output MATCHES "extraction attempts: 0 successful, 1 failed of 1" OR
   NOT error MATCHES "indexing was incomplete; no index was written")
    message(FATAL_ERROR "failed incremental result:\n${output}\n${error}")
endif()
require_old_index_searchable("failed incremental preserves index")
file(WRITE "${project_directory}/first.cxx"
    "namespace fixture { int retrySucceeded() { return 10; } }\n")
run_scalps(result output error index -v --project-root .)
require_equal("${result}" "0" "incremental retry status")
if(NOT output MATCHES "extraction attempts: 1 successful, 0 failed of 1")
    message(FATAL_ERROR "incremental retry work:\n${output}")
endif()
run_scalps(result output error search --limit 1 retrySucceeded)
if(NOT output MATCHES "fixture::retrySucceeded")
    message(FATAL_ERROR "incremental retry search result:\n${output}")
endif()
run_scalps(result output error search --limit 10 firstValue)
if(output MATCHES "fixture::firstValue")
    message(FATAL_ERROR "incremental retry retained stale definition:\n${output}")
endif()
