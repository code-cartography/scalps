foreach(required IN ITEMS SCALPS_EXECUTABLE SCALPS_INDEX_INSPECT
                          SCALPS_INDEX_COMPARE SCALPS_INDEX_PREPARE
                          SCALPS_CLI_JSON_CHECK PROJECT_VERSION QUERY_DRIVER)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} is required")
    endif()
endforeach()

file(REMOVE_RECURSE "${TEST_DIRECTORY}")
file(MAKE_DIRECTORY "${TEST_DIRECTORY}")
file(MAKE_DIRECTORY "${TEST_DIRECTORY}/build")
file(MAKE_DIRECTORY "${TEST_DIRECTORY}/configured")
file(MAKE_DIRECTORY "${TEST_DIRECTORY}/duplicate")
file(MAKE_DIRECTORY "${TEST_DIRECTORY}/malformed")
file(MAKE_DIRECTORY "${TEST_DIRECTORY}/.scalps")
file(MAKE_DIRECTORY "${TEST_DIRECTORY}/.git/refs/heads")
# Keep CLI coverage on the default unqueried path even when the build
# compiler lives under /nix/store/ (which would otherwise auto-authorize).
file(WRITE "${TEST_DIRECTORY}/.scalps/query-driver" "none\n")
set(revision "0123456789abcdef0123456789abcdef01234567")
file(WRITE "${TEST_DIRECTORY}/.git/HEAD" "ref: refs/heads/main\n")
file(WRITE "${TEST_DIRECTORY}/.git/refs/heads/main" "${revision}\n")
file(WRITE "${TEST_DIRECTORY}/shared.hxx"
    [=[namespace fixture {
inline int shared() { return 1; }
#define CLI_GENERATED_FUNCTION(name) inline int name() { return 0; }
CLI_GENERATED_FUNCTION(generatedByMacro)
}
]=])
# Keep CLI fixtures free of standard-library headers so default indexing
# (without --query-driver) remains covered. Wrapper discovery is exercised by
# scalps_extraction, scalps_query_driver_cli, and the wrapper agreement test.
file(WRITE "${TEST_DIRECTORY}/source.cxx"
    [=[#include "shared.hxx"
namespace fixture {
int source() { return shared(); }
class Editor {
public:
    void SetWrapMode(int mode);
    void SetWrapIndentMode(int mode);
    void SetWrapVisualFlags(int flags);
    int SearchInTarget(const char *text);
    int SearchFromAnchor(const char *text);
private:
    int state_ = 0;
};
void Editor::SetWrapMode(int mode) {
    state_ = mode;
}
void Editor::SetWrapIndentMode(int mode) { state_ = mode + 1; }
void Editor::SetWrapVisualFlags(int flags) { state_ = flags; }
int Editor::SearchInTarget(const char *text) { return text == nullptr || text[0] == '\0'; }
int Editor::SearchFromAnchor(const char *text) {
    int size = 0;
    if (text != nullptr) {
        while (text[size] != '\0') {
            ++size;
        }
    }
    return size;
}
class ScintillaBase {
public:
    void AutoCShow(int lengthEntered, const char *itemList);
    void AutoCCancel();
};
void ScintillaBase::AutoCShow(int, const char *) {}
void ScintillaBase::AutoCCancel() {}
}
]=])
file(WRITE "${TEST_DIRECTORY}/source_second.cxx"
    "#include \"shared.hxx\"\nnamespace fixture { int sourceSecond() { return shared(); } }\n")
file(WRITE "${TEST_DIRECTORY}/malformed.cxx"
    "namespace fixture { int malformed( { return 0; } }\n")
# Prefer the build's resolved absolute compiler so the recorded path is stable
# across environments where bare clang++ is not on PATH.
set(compile_command
    "{\"directory\":\"${TEST_DIRECTORY}\",\"file\":\"source.cxx\",\"arguments\":[\"${QUERY_DRIVER}\",\"-std=c++17\",\"-I${TEST_DIRECTORY}\",\"-c\",\"source.cxx\"]}")
set(second_compile_command
    "{\"directory\":\"${TEST_DIRECTORY}\",\"file\":\"source_second.cxx\",\"arguments\":[\"${QUERY_DRIVER}\",\"-std=c++17\",\"-I${TEST_DIRECTORY}\",\"-c\",\"source_second.cxx\"]}")
set(malformed_compile_command
    "{\"directory\":\"${TEST_DIRECTORY}\",\"file\":\"malformed.cxx\",\"arguments\":[\"${QUERY_DRIVER}\",\"-std=c++17\",\"-c\",\"malformed.cxx\"]}")
file(WRITE "${TEST_DIRECTORY}/build/compile_commands.json"
    "[${compile_command},${second_compile_command}]")
file(WRITE "${TEST_DIRECTORY}/configured/compile_commands.json"
    "[${compile_command},{\"directory\":\"${TEST_DIRECTORY}\",\"file\":\"missing.cxx\",\"arguments\":[\"${QUERY_DRIVER}\",\"-c\"]}]")
file(WRITE "${TEST_DIRECTORY}/duplicate/compile_commands.json"
    "[${compile_command},${compile_command}]")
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

function(run_scalps_in_locale result_variable output_variable error_variable)
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E env LC_ALL=de_DE.utf8
            "${SCALPS_EXECUTABLE}" ${ARGN}
        WORKING_DIRECTORY "${TEST_DIRECTORY}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
    )
    set(${result_variable} "${result}" PARENT_SCOPE)
    set(${output_variable} "${output}" PARENT_SCOPE)
    set(${error_variable} "${error}" PARENT_SCOPE)
endfunction()

function(run_scalps_with_fault fault result_variable output_variable
         error_variable)
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E env
            "SCALPS_TEST_INDEX_FAULT=${fault}"
            "${SCALPS_EXECUTABLE}" ${ARGN}
        WORKING_DIRECTORY "${TEST_DIRECTORY}"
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
        COMMAND "${SCALPS_INDEX_PREPARE}"
            "${TEST_DIRECTORY}/.scalps/index.sqlite" "${mode}"
        RESULT_VARIABLE result
        ERROR_VARIABLE error
    )
    require_equal("${result}" "0" "prepare ${mode} index")
    require_equal("${error}" "" "prepare ${mode} stderr")
endfunction()

function(check_cli_json document mode description)
    set(document_path "${TEST_DIRECTORY}/${description}.json")
    file(WRITE "${document_path}" "${document}")
    execute_process(
        COMMAND "${SCALPS_CLI_JSON_CHECK}" "${document_path}"
            "${mode}"
        RESULT_VARIABLE result
        ERROR_VARIABLE error
    )
    require_equal("${result}" "0" "${description} structural check")
    require_equal("${error}" "" "${description} structural check stderr")
endfunction()

function(require_equal actual expected description)
    if(NOT "${actual}" STREQUAL "${expected}")
        message(FATAL_ERROR
            "${description}\nExpected:\n${expected}\nActual:\n${actual}")
    endif()
endfunction()

function(require_json_search_failure description expected_error)
    run_scalps(result output error search --format json ${ARGN})
    require_equal("${result}" "2" "${description} exit status")
    require_equal("${output}" "" "${description} stdout")
    if(NOT error MATCHES "${expected_error}")
        message(FATAL_ERROR "${description} stderr:\n${error}")
    endif()
endfunction()

function(require_invalid_jobs description expected_error)
    run_scalps(result output error index ${ARGN})
    require_equal("${result}" "2" "${description} exit status")
    require_equal("${output}" "" "${description} stdout")
    if(NOT error MATCHES "${expected_error}")
        message(FATAL_ERROR "${description} stderr:\n${error}")
    endif()
endfunction()

function(compare_indexes first second description)
    execute_process(
        COMMAND "${SCALPS_INDEX_COMPARE}" "${first}" "${second}"
            "set line wrap mode" "find text in target"
        RESULT_VARIABLE result
        ERROR_VARIABLE error
    )
    require_equal("${result}" "0" "${description}")
    require_equal("${error}" "" "${description} stderr")
endfunction()

function(remove_index_time output_variable input description)
    if(NOT "${input}" MATCHES
        "  elapsed time: [0-9]+\\.[0-9][0-9] seconds\n")
        message(FATAL_ERROR "${description} elapsed time:\n${input}")
    endif()
    string(REGEX REPLACE
        "  elapsed time: [0-9]+\\.[0-9][0-9] seconds\n" "" result
        "${input}")
    set(${output_variable} "${result}" PARENT_SCOPE)
endfunction()

function(remove_refreshed_time output_variable input description)
    if(NOT "${input}" MATCHES
        "Refreshed in: [0-9]+\\.[0-9][0-9] seconds\n")
        message(FATAL_ERROR "${description} refresh time:\n${input}")
    endif()
    string(REGEX REPLACE
        "Refreshed in: [0-9]+\\.[0-9][0-9] seconds\n" "" result
        "${input}")
    set(${output_variable} "${result}" PARENT_SCOPE)
endfunction()

run_scalps(result output error --help)
require_equal("${result}" "0" "--help exit status")
if(NOT output MATCHES
    "scalps index.*scalps status.*scalps search.*scalps context")
    message(FATAL_ERROR "--help does not describe all commands:\n${output}")
endif()
if(NOT output MATCHES
    "-v, --verbose  Include non-fatal indexing warnings and detailed summaries")
    message(FATAL_ERROR "--help does not describe verbose indexing:\n${output}")
endif()
if(NOT output MATCHES
    "-j, --jobs <count>  Extract translation units with this many jobs")
    message(FATAL_ERROR "--help does not describe parallel indexing:\n${output}")
endif()
if(NOT output MATCHES "default: available hardware threads")
    message(FATAL_ERROR
        "--help does not describe automatic job selection:\n${output}")
endif()
if(NOT output MATCHES
    "Default completion reports refresh time and the index path")
    message(FATAL_ERROR
        "--help does not describe default index completion:\n${output}")
endif()
if(NOT output MATCHES "-v, --verbose  Include score explanations")
    message(FATAL_ERROR "--help does not describe verbose search:\n${output}")
endif()
if(NOT output MATCHES
    "--format <human\\|json>  Select search output \\(default: human\\)")
    message(FATAL_ERROR "--help does not describe search formats:\n${output}")
endif()
if(NOT output MATCHES "--full  Rebuild without reusing translation-unit")
    message(FATAL_ERROR "--help does not describe full indexing:\n${output}")
endif()
if(NOT output MATCHES "Index unchanged" OR
   NOT output MATCHES
       "A complete index is available, newly written or unchanged")
    message(FATAL_ERROR "--help does not describe no-op indexing:\n${output}")
endif()
if(NOT output MATCHES "Search exit statuses:" OR
   NOT output MATCHES "Results were printed")
    message(FATAL_ERROR "--help does not describe search statuses:\n${output}")
endif()
require_equal("${error}" "" "--help stderr")

run_scalps(result output error index --format json)
require_equal("${result}" "2" "JSON index option exit status")
require_equal("${output}" "" "JSON index option stdout")
if(NOT error MATCHES "unknown index option '--format'")
    message(FATAL_ERROR "JSON index option error:\n${error}")
endif()

run_scalps(result output error status --format json)
require_equal("${result}" "2" "JSON status option exit status")
require_equal("${output}" "" "JSON status option stdout")
if(NOT error MATCHES "unknown status option '--format'")
    message(FATAL_ERROR "JSON status option error:\n${error}")
endif()

require_invalid_jobs("missing long jobs value"
    "--jobs requires a count" --jobs)
require_invalid_jobs("missing short jobs value"
    "-j requires a count" -j)
execute_process(
    COMMAND "${SCALPS_EXECUTABLE}" index --jobs ""
    WORKING_DIRECTORY "${TEST_DIRECTORY}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error
)
require_equal("${result}" "2" "empty jobs value exit status")
require_equal("${output}" "" "empty jobs value stdout")
if(NOT error MATCHES "invalid index job count ''")
    message(FATAL_ERROR "empty jobs value stderr:\n${error}")
endif()
foreach(invalid_jobs IN ITEMS 0 -1 word 1.5 18446744073709551616)
    require_invalid_jobs("invalid jobs value ${invalid_jobs}"
        "invalid index job count '${invalid_jobs}'" --jobs "${invalid_jobs}")
endforeach()

foreach(command IN ITEMS status search context)
    foreach(option IN ITEMS --jobs -j)
        run_scalps(result output error "${command}" "${option}" 2)
        require_equal("${result}" "2"
            "${command} ${option} exit status")
        require_equal("${output}" "" "${command} ${option} stdout")
        if(NOT error MATCHES "unknown ${command} option '${option}'")
            message(FATAL_ERROR
                "${command} ${option} stderr:\n${error}")
        endif()
    endforeach()
endforeach()

run_scalps(result output error --version)
require_equal("${result}" "0" "--version exit status")
require_equal("${output}" "scalps ${PROJECT_VERSION}\n" "--version output")
require_equal("${error}" "" "--version stderr")

run_scalps(result output error index)
require_equal("${result}" "0" "index exit status")
remove_refreshed_time(output_without_time "${output}" "index defaults")
require_equal("${output_without_time}"
    "Index written: ${TEST_DIRECTORY}/.scalps/index.sqlite\n"
    "index defaults")
if(output MATCHES "Indexing summary:" OR output MATCHES "Incremental work:")
    message(FATAL_ERROR "default indexing printed a detailed report:\n${output}")
endif()
if(NOT error MATCHES
    "^Indexing 1/2: source.cxx\nIndexing 2/2: source_second.cxx\nFinalizing\\.\\.\\.\n")
    message(FATAL_ERROR "translation-unit progress:\n${error}")
endif()
if(error MATCHES "scalps: warning:")
    message(FATAL_ERROR "default indexing warning:\n${error}")
endif()
execute_process(
    COMMAND "${SCALPS_INDEX_INSPECT}"
        "${TEST_DIRECTORY}/.scalps/index.sqlite"
        "${revision}" 10 fixture::shared fixture::source fixture::sourceSecond
        fixture::Editor::SetWrapMode fixture::Editor::SearchInTarget
        fixture::ScintillaBase::AutoCShow
    RESULT_VARIABLE inspect_result
    ERROR_VARIABLE inspect_error
)
require_equal("${inspect_result}" "0" "stored index inspection")
require_equal("${inspect_error}" "" "stored index inspection stderr")

set(sequential_index "${TEST_DIRECTORY}/sequential.sqlite")
run_scalps(result output error index --jobs 1 --index sequential.sqlite)
require_equal("${result}" "0" "one-job indexing exit status")
if(NOT error MATCHES
    "^Indexing 1/2: source.cxx\nIndexing 2/2: source_second.cxx\nFinalizing\\.\\.\\.\n")
    message(FATAL_ERROR "one-job extraction progress:\n${error}")
endif()

set(parallel_index "${TEST_DIRECTORY}/parallel.sqlite")
run_scalps(result output error index --jobs 2 --index parallel.sqlite)
require_equal("${result}" "0" "parallel indexing exit status")
if(NOT error MATCHES
    "^Indexing 1/2: source.cxx\nIndexing 2/2: source_second.cxx\nFinalizing\\.\\.\\.\n")
    message(FATAL_ERROR "parallel extraction progress:\n${error}")
endif()

set(short_jobs_index "${TEST_DIRECTORY}/short-jobs.sqlite")
run_scalps(result output error index -j 2 --index short-jobs.sqlite)
require_equal("${result}" "0" "short jobs indexing exit status")

run_scalps(result output error index --jobs 1 -j 2)
require_equal("${result}" "0" "repeated jobs indexing exit status")
require_equal("${output}"
    "Index unchanged: ${TEST_DIRECTORY}/.scalps/index.sqlite\n"
    "repeated jobs indexing output")
require_equal("${error}" "" "repeated jobs indexing stderr")

compare_indexes("${sequential_index}"
    "${TEST_DIRECTORY}/.scalps/index.sqlite"
    "automatic and one-job index comparison")
compare_indexes("${sequential_index}" "${parallel_index}"
    "parallel and one-job index comparison")
compare_indexes("${sequential_index}" "${short_jobs_index}"
    "short jobs and one-job index comparison")

foreach(verbose_option IN ITEMS --verbose -v)
    run_scalps(result output error index --full "${verbose_option}")
    require_equal("${result}" "0"
        "${verbose_option} forced full indexing exit status")
    remove_index_time(output_without_time "${output}"
        "${verbose_option} forced full indexing")
    require_equal("${output_without_time}"
        "Indexing summary:\n  compilation commands: 2 accepted of 2\n  translation units: 2 successful, 0 failed of 2\n  extracted appearances: 11\n  repeated appearances: 1\n  ignored compiler-generated project definitions: 0\n  ignored project template instantiations: 0\n  excluded macro-generated definitions: 1\n  skipped project definitions: 0\n  conflicting definitions: 0\n  merged definitions: 10\nIndex written: ${TEST_DIRECTORY}/.scalps/index.sqlite\n"
        "${verbose_option} forced full indexing")
    if(NOT error MATCHES
       "^Indexing 1/2: source.cxx\nIndexing 2/2: source_second.cxx\nFinalizing\\.\\.\\.\n")
        message(FATAL_ERROR
            "${verbose_option} forced full extraction progress:\n${error}")
    endif()
    if(NOT error MATCHES
        "scalps: warning: shared.hxx:[0-9]+:[0-9]+: excluded macro-generated definition 'fixture::generatedByMacro'")
        message(FATAL_ERROR
            "${verbose_option} macro exclusion warning:\n${error}")
    endif()
    string(REGEX MATCHALL "excluded macro-generated definition"
        macro_warnings "${error}")
    list(LENGTH macro_warnings macro_warning_count)
    require_equal("${macro_warning_count}" "1"
        "${verbose_option} deduplicated macro warning count")
endforeach()
file(GLOB temporary_indexes
    "${TEST_DIRECTORY}/.scalps/index.sqlite.tmp-*")
if(temporary_indexes)
    message(FATAL_ERROR "temporary indexes remain: ${temporary_indexes}")
endif()

run_scalps(result output error status)
require_equal("${result}" "0" "fresh status exit status")
require_equal("${output}" "Index is fresh.\n" "fresh status output")
require_equal("${error}" "" "fresh status stderr")

run_scalps(result output error index)
require_equal("${result}" "0" "no-op indexing exit status")
require_equal("${output}"
    "Index unchanged: ${TEST_DIRECTORY}/.scalps/index.sqlite\n"
    "no-op indexing output")
require_equal("${error}" "" "no-op indexing stderr")
run_scalps(result output error index -v)
require_equal("${result}" "0" "verbose no-op indexing exit status")
if(NOT output MATCHES "reused translation units: 2" OR
   NOT output MATCHES "re-extracted translation units: 0" OR
   NOT output MATCHES "Index unchanged:")
    message(FATAL_ERROR "verbose no-op indexing summary:\n${output}")
endif()
require_equal("${error}" "" "verbose no-op indexing stderr")

file(APPEND "${TEST_DIRECTORY}/source.cxx" "// changed source input\n")
run_scalps(result output error index)
require_equal("${result}" "0" "incremental source indexing exit status")
remove_refreshed_time(output_without_time "${output}"
    "incremental source indexing")
require_equal("${output_without_time}"
    "Index written: ${TEST_DIRECTORY}/.scalps/index.sqlite\n"
    "incremental source indexing")
if(NOT error MATCHES
   "^Indexing 1/1: source.cxx\nFinalizing\\.\\.\\.\n" OR
   error MATCHES "source_second.cxx")
    message(FATAL_ERROR "incremental source extraction progress:\n${error}")
endif()
file(APPEND "${TEST_DIRECTORY}/source.cxx" "// another source change\n")
run_scalps(result output error index -v)
require_equal("${result}" "0" "verbose incremental source indexing exit status")
if(NOT output MATCHES "reused translation units: 1" OR
   NOT output MATCHES "re-extracted translation units: 1" OR
   NOT output MATCHES "added translation units: 0" OR
   NOT output MATCHES "removed translation units: 0" OR
   NOT output MATCHES "extraction attempts: 1 successful, 0 failed of 1" OR
   NOT output MATCHES "appearances extracted this run: 9" OR
   NOT output MATCHES "compilation commands: 2 accepted of 2" OR
   NOT output MATCHES "translation units in complete generation: 2" OR
   NOT output MATCHES "extracted appearances: 11")
    message(FATAL_ERROR
        "verbose incremental source indexing summary:\n${output}")
endif()
if(NOT error MATCHES
   "^Indexing 1/1: source.cxx\nFinalizing\\.\\.\\.\n" OR
   error MATCHES "source_second.cxx")
    message(FATAL_ERROR
        "verbose incremental source extraction progress:\n${error}")
endif()
run_scalps(result output error status)
require_equal("${result}" "0" "post-incremental status exit status")
require_equal("${output}" "Index is fresh.\n" "post-incremental status output")
require_equal("${error}" "" "post-incremental status stderr")
file(GLOB abandoned_incremental_indexes
    "${TEST_DIRECTORY}/.scalps/index.sqlite.stage-*"
    "${TEST_DIRECTORY}/.scalps/index.sqlite.tmp-*")
if(abandoned_incremental_indexes)
    message(FATAL_ERROR
        "incremental temporary indexes remain: ${abandoned_incremental_indexes}")
endif()

set(fault_number 0)
foreach(fault IN ITEMS
        after-staging
        after-unit-replacement
        after-derived-row-rebuild
        before-installation)
    math(EXPR fault_number "${fault_number} + 1")
    file(APPEND "${TEST_DIRECTORY}/source.cxx"
        "// fault boundary mutation ${fault_number}\n")
    run_scalps_with_fault("${fault}" result output error index)
    require_equal("${result}" "2" "${fault} injected failure exit status")
    if(NOT error MATCHES "injected indexing failure at ${fault}")
        message(FATAL_ERROR "${fault} injected failure diagnostic:\n${error}")
    endif()

    run_scalps(result output error status)
    require_equal("${result}" "1" "${fault} preserves stale index status")
    if(NOT output MATCHES "^Index is stale\\.\n")
        message(FATAL_ERROR "${fault} preserved index status:\n${output}")
    endif()
    run_scalps(result output error search --limit 1 fixture::source)
    require_equal("${result}" "0" "${fault} preserved index search status")
    if(NOT output MATCHES "^1\\. fixture::source ")
        message(FATAL_ERROR "${fault} preserved index search:\n${output}")
    endif()
    require_equal("${error}" "" "${fault} preserved index search stderr")

    file(GLOB abandoned_fault_indexes
        "${TEST_DIRECTORY}/.scalps/index.sqlite.stage-*"
        "${TEST_DIRECTORY}/.scalps/index.sqlite.tmp-*")
    if(abandoned_fault_indexes)
        message(FATAL_ERROR
            "${fault} temporary indexes remain: ${abandoned_fault_indexes}")
    endif()

    run_scalps(result output error index)
    require_equal("${result}" "0" "${fault} retry exit status")
    run_scalps(result output error status)
    require_equal("${result}" "0" "${fault} retry freshness")
    require_equal("${output}" "Index is fresh.\n" "${fault} retry status")
    require_equal("${error}" "" "${fault} retry status stderr")
endforeach()

file(READ "${TEST_DIRECTORY}/shared.hxx" shared_contents)
file(APPEND "${TEST_DIRECTORY}/shared.hxx" "// changed after indexing\n")
run_scalps(result output error status)
require_equal("${result}" "1" "stale status exit status")
if(NOT output MATCHES "^Index is stale\\.\n" OR
   NOT output MATCHES "input content changed: shared\\.hxx" OR
   NOT output MATCHES "Affected translation units: 2")
    message(FATAL_ERROR "stale status output:\n${output}")
endif()
require_equal("${error}" "" "stale status stderr")
file(WRITE "${TEST_DIRECTORY}/shared.hxx" "${shared_contents}")

prepare_index(extractor)
run_scalps(result output error status)
require_equal("${result}" "1" "extractor-incompatible status exit status")
if(NOT output MATCHES "^Index is stale\\.\n" OR
   NOT output MATCHES "stored extractor version" OR
   NOT output MATCHES "Affected translation units: 2")
    message(FATAL_ERROR "extractor-incompatible status output:\n${output}")
endif()
require_equal("${error}" "" "extractor-incompatible status stderr")
run_scalps(result output error index)
require_equal("${result}" "0" "post-extractor indexing exit status")

prepare_index(ranking)
run_scalps(result output error status)
require_equal("${result}" "1" "ranking-incompatible status exit status")
if(NOT output MATCHES "^Index is stale\\.\n" OR
   NOT output MATCHES "stored ranking configuration version" OR
   output MATCHES "Affected translation units:")
    message(FATAL_ERROR "ranking-incompatible status output:\n${output}")
endif()
require_equal("${error}" "" "ranking-incompatible status stderr")
run_scalps(result output error index)
require_equal("${result}" "0" "post-ranking indexing exit status")

prepare_index(missing-manifest)
run_scalps(result output error status)
require_equal("${result}" "2" "missing-manifest status exit status")
if(NOT output MATCHES "^Index freshness is unknown\\.\n" OR
   NOT output MATCHES "stored input manifest version is missing")
    message(FATAL_ERROR "missing-manifest status output:\n${output}")
endif()
require_equal("${error}" "" "missing-manifest status stderr")
run_scalps(result output error index)
require_equal("${result}" "0" "post-missing-manifest indexing exit status")

prepare_index(incompatible-manifest)
run_scalps(result output error status)
require_equal("${result}" "2" "incompatible-manifest status exit status")
if(NOT output MATCHES "^Index freshness is unknown\\.\n" OR
   NOT output MATCHES
       "stored input manifest version [0-9]+, expected [0-9]+")
    message(FATAL_ERROR "incompatible-manifest status output:\n${output}")
endif()
require_equal("${error}" "" "incompatible-manifest status stderr")
run_scalps(result output error index)
require_equal("${result}" "0" "post-incompatible-manifest indexing exit status")

prepare_index(previous-schema)
run_scalps(result output error status)
require_equal("${result}" "2" "unsupported-schema status exit status")
require_equal("${output}" "" "unsupported-schema status stdout")
if(NOT error MATCHES "unsupported storage schema version")
    message(FATAL_ERROR "unsupported-schema status stderr:\n${error}")
endif()
run_scalps(result output error index)
require_equal("${result}" "0" "schema upgrade indexing exit status")
if(NOT output MATCHES
   "Index written: ${TEST_DIRECTORY}/.scalps/index.sqlite")
    message(FATAL_ERROR "schema upgrade indexing output:\n${output}")
endif()
run_scalps(result output error status)
require_equal("${result}" "0" "upgraded index status exit status")
require_equal("${output}" "Index is fresh.\n" "upgraded index status output")
require_equal("${error}" "" "upgraded index status stderr")

run_scalps(result output error status --index absent-status.sqlite)
require_equal("${result}" "2" "missing status index exit status")
require_equal("${output}" "" "missing status index stdout")
if(NOT error MATCHES "index does not exist")
    message(FATAL_ERROR "missing status index error:\n${error}")
endif()

run_scalps(result output error index
    --compile-commands duplicate
    --index duplicate.sqlite)
require_equal("${result}" "0" "exact-duplicate indexing exit status")
if(NOT output MATCHES "Index written: ${TEST_DIRECTORY}/duplicate.sqlite")
    message(FATAL_ERROR "exact-duplicate indexing output:\n${output}")
endif()
if(error MATCHES "storage|duplicated")
    message(FATAL_ERROR "exact-duplicate indexing diagnostic:\n${error}")
endif()
run_scalps(result output error status
    --compile-commands duplicate
    --index duplicate.sqlite)
require_equal("${result}" "0" "exact-duplicate status exit status")
require_equal("${output}" "Index is fresh.\n" "exact-duplicate status output")
require_equal("${error}" "" "exact-duplicate status stderr")
run_scalps(result output error search
    --index duplicate.sqlite
    --limit 1 fixture::source)
require_equal("${result}" "0" "exact-duplicate search exit status")
if(NOT output MATCHES "^1\\. fixture::source ")
    message(FATAL_ERROR "exact-duplicate search output:\n${output}")
endif()
require_equal("${error}" "" "exact-duplicate search stderr")

run_scalps(result output error index
    --compile-commands configured
    --project-root .
    --index state/search.sqlite)
require_equal("${result}" "1" "incomplete command exit status")
remove_index_time(output_without_time "${output}" "incomplete command summary")
require_equal("${output_without_time}"
    "Indexing summary:\n  compilation commands: 1 accepted of 2\n  translation units: 1 successful, 0 failed of 1\n  extracted appearances: 9\n  repeated appearances: 0\n  ignored compiler-generated project definitions: 0\n  ignored project template instantiations: 0\n  excluded macro-generated definitions: 1\n  skipped project definitions: 0\n  conflicting definitions: 0\n  merged definitions: 9\n"
    "incomplete command summary")
if(NOT error MATCHES
    "scalps: error: compilation command 2 \\(missing.cxx\\): translation-unit file does not exist or is not a regular file")
    message(FATAL_ERROR "missing source diagnostic:\n${error}")
endif()
if(NOT error MATCHES
    "Indexing 1/1: source.cxx\nFinalizing\\.\\.\\.\n")
    message(FATAL_ERROR "incomplete command progress:\n${error}")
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
if(NOT error MATCHES "^Indexing 1/1: malformed.cxx\n" OR
   NOT error MATCHES "Finalizing\\.\\.\\.")
    message(FATAL_ERROR "parse failure progress:\n${error}")
endif()
execute_process(
    COMMAND "${SCALPS_INDEX_INSPECT}"
        "${TEST_DIRECTORY}/.scalps/index.sqlite"
        "${revision}" 10 fixture::shared fixture::source fixture::sourceSecond
        fixture::Editor::SetWrapMode fixture::Editor::SearchInTarget
        fixture::ScintillaBase::AutoCShow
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

run_scalps(result output error search --limit 1 set line wrap mode)
require_equal("${result}" "0" "search exit status")
require_equal("${error}" "" "search stderr")
if(NOT output MATCHES
    "^1\\. fixture::Editor::SetWrapMode  method  source\\.cxx:[0-9]+-[0-9]+")
    message(FATAL_ERROR "wrap-mode search output:\n${output}")
endif()
if(output MATCHES "score")
    message(FATAL_ERROR "concise search output includes a score:\n${output}")
endif()
if(output MATCHES "source\\.cxx:[0-9]+:[0-9]+")
    message(FATAL_ERROR "search output includes source columns:\n${output}")
endif()
set(first_search_output "${output}")
run_scalps(result output error search --format human --limit 1
    set line wrap mode)
require_equal("${result}" "0" "explicit human search exit status")
require_equal("${output}" "${first_search_output}"
    "explicit human search output")
require_equal("${error}" "" "explicit human search stderr")
run_scalps(result output error search --format json --limit 1
    set line wrap mode)
require_equal("${result}" "0" "JSON search exit status")
require_equal("${error}" "" "JSON search stderr")
string(JSON json_schema ERROR_VARIABLE json_error GET "${output}"
    schema_version)
require_equal("${json_error}" "NOTFOUND" "JSON search parse error")
require_equal("${json_schema}" "1" "JSON search schema version")
string(JSON json_query GET "${output}" query)
require_equal("${json_query}" "set line wrap mode" "JSON search query")
string(JSON json_result_count LENGTH "${output}" results)
require_equal("${json_result_count}" "1" "JSON search result count")
string(JSON json_result_name GET "${output}" results 0 qualified_name)
require_equal("${json_result_name}" "fixture::Editor::SetWrapMode"
    "JSON search result name")
run_scalps(result output error search --limit 1 set line wrap mode)
require_equal("${result}" "0" "repeated search exit status")
require_equal("${output}" "${first_search_output}" "repeated search output")
require_equal("${error}" "" "repeated search stderr")

set(context_index "${TEST_DIRECTORY}/context.sqlite")
execute_process(
    COMMAND "${SCALPS_INDEX_PREPARE}" "${context_index}" context
    RESULT_VARIABLE prepare_result
    ERROR_VARIABLE prepare_error
)
require_equal("${prepare_result}" "0" "prepare context fixture index")
require_equal("${prepare_error}" "" "prepare context fixture stderr")

run_scalps(result output error context --index context.sqlite
    --before 1 --after 1 fixture::target)
require_equal("${result}" "0" "context exit status")
require_equal("${error}" "" "context stderr")
require_equal("${output}"
    "previous: fixture::previous  function  context_source.cxx:1\nvoid previous() {}\n\ntarget: fixture::target  function  context_source.cxx:2-3\n/// Target documentation.\nvoid target() {}\n\nnext: fixture::overloaded  function  context_source.cxx:4\nint overloaded(int) { return 1; }\n"
    "definition-aware context output")

run_scalps(result output error context --index context.sqlite
    fixture::overloaded)
require_equal("${result}" "2" "ambiguous context exit status")
require_equal("${output}" "" "ambiguous context stdout")
if(NOT error MATCHES
    "definition name is ambiguous: fixture::overloaded.*context_source.cxx:4.*context_source.cxx:5.*Use --file and --line")
    message(FATAL_ERROR "ambiguous context error:\n${error}")
endif()

run_scalps(result output error context --index context.sqlite
    --file context_source.cxx --line 5 fixture::overloaded)
require_equal("${result}" "0" "selected overload context exit status")
require_equal("${output}"
    "target: fixture::overloaded  function  context_source.cxx:5\nint overloaded(double) { return 2; }\n"
    "selected overload context output")
require_equal("${error}" "" "selected overload context stderr")

run_scalps(result output error context --index context.sqlite fixture::absent)
require_equal("${result}" "2" "absent context exit status")
require_equal("${output}" "" "absent context stdout")
if(NOT error MATCHES "no indexed definition named 'fixture::absent'")
    message(FATAL_ERROR "absent context error:\n${error}")
endif()

file(APPEND "${TEST_DIRECTORY}/context_source.cxx" "// stale\n")
run_scalps(result output error context --index context.sqlite fixture::target)
require_equal("${result}" "2" "stale context exit status")
require_equal("${output}" "" "stale context stdout")
if(NOT error MATCHES "indexed source has changed")
    message(FATAL_ERROR "stale context error:\n${error}")
endif()

execute_process(
    COMMAND "${SCALPS_INDEX_PREPARE}" "${context_index}" context
    RESULT_VARIABLE prepare_result
    ERROR_VARIABLE prepare_error
)
require_equal("${prepare_result}" "0" "restore context fixture index")
require_equal("${prepare_error}" "" "restore context fixture stderr")
execute_process(
    COMMAND "${SCALPS_INDEX_PREPARE}" "${context_index}" extractor
    RESULT_VARIABLE prepare_result
    ERROR_VARIABLE prepare_error
)
require_equal("${prepare_result}" "0" "prepare incompatible context index")
require_equal("${prepare_error}" "" "prepare incompatible context stderr")
run_scalps(result output error context --index context.sqlite fixture::target)
require_equal("${result}" "2" "incompatible context exit status")
require_equal("${output}" "" "incompatible context stdout")
if(NOT error MATCHES "index extractor version is incompatible")
    message(FATAL_ERROR "incompatible context error:\n${error}")
endif()

run_scalps(result output error context --before)
require_equal("${result}" "2" "missing context count exit status")
if(NOT error MATCHES "--before requires a count")
    message(FATAL_ERROR "missing context count error:\n${error}")
endif()
run_scalps(result output error context --before -1 fixture::target)
require_equal("${result}" "2" "invalid context count exit status")
if(NOT error MATCHES "invalid context before '-1'")
    message(FATAL_ERROR "invalid context count error:\n${error}")
endif()
run_scalps(result output error context)
require_equal("${result}" "2" "missing context name exit status")
if(NOT error MATCHES "context requires a qualified name")
    message(FATAL_ERROR "missing context name error:\n${error}")
endif()

run_scalps(result output error search --verbose --limit 1 set line wrap mode)
require_equal("${result}" "0" "verbose search exit status")
require_equal("${error}" "" "verbose search stderr")
if(NOT output MATCHES
    "score [-0-9.]+:.*identifier coverage.*operation agreement")
    message(FATAL_ERROR "verbose search score explanation:\n${output}")
endif()

run_scalps(result output error search --limit 1 -v set line wrap mode)
require_equal("${result}" "0" "short verbose search exit status")
require_equal("${error}" "" "short verbose search stderr")
if(NOT output MATCHES "score [-0-9.]+:")
    message(FATAL_ERROR "short verbose search output:\n${output}")
endif()

run_scalps(result output error search --limit 3 find text in target)
require_equal("${result}" "0" "target-search exit status")
require_equal("${error}" "" "target-search stderr")
if(NOT output MATCHES "^[123]\\. fixture::Editor::SearchInTarget ")
    message(FATAL_ERROR "SearchInTarget is not near the top:\n${output}")
endif()
if(NOT output MATCHES
    "fixture::Editor::SearchInTarget  method  source\\.cxx:[0-9]+\n")
    message(FATAL_ERROR "single-line result includes a line range:\n${output}")
endif()

run_scalps(result output error search --limit 3 show an autocomplete list)
require_equal("${result}" "0" "autocomplete-search exit status")
require_equal("${error}" "" "autocomplete-search stderr")
if(NOT output MATCHES "^[123]\\. fixture::ScintillaBase::AutoCShow ")
    message(FATAL_ERROR "AutoCShow is not near the top:\n${output}")
endif()

run_scalps(result output error search --limit 2 "SetWrapMode()")
require_equal("${result}" "0" "punctuation query exit status")
if(NOT output MATCHES "^1\\. fixture::Editor::SetWrapMode ")
    message(FATAL_ERROR "punctuation query output:\n${output}")
endif()
require_equal("${error}" "" "punctuation query stderr")

run_scalps(result output error search --limit 0 anything)
require_equal("${result}" "0" "zero-limit exit status")
require_equal("${output}" "No results.\n" "zero-limit output")
require_equal("${error}" "" "zero-limit stderr")

run_scalps(result output error search --format json --limit 0 anything)
require_equal("${result}" "0" "JSON zero-limit exit status")
require_equal("${error}" "" "JSON zero-limit stderr")
string(JSON json_result_count ERROR_VARIABLE json_error LENGTH "${output}"
    results)
require_equal("${json_error}" "NOTFOUND" "JSON zero-limit parse error")
require_equal("${json_result_count}" "0" "JSON zero-limit result count")

run_scalps(result output error search quasarxyz)
require_equal("${result}" "0" "no-result exit status")
require_equal("${output}" "No results.\n" "no-result output")
require_equal("${error}" "" "no-result stderr")

run_scalps(result output error search --format json quasarxyz)
require_equal("${result}" "0" "JSON no-result exit status")
require_equal("${error}" "" "JSON no-result stderr")
string(JSON json_result_count ERROR_VARIABLE json_error LENGTH "${output}"
    results)
require_equal("${json_error}" "NOTFOUND" "JSON no-result parse error")
require_equal("${json_result_count}" "0" "JSON no-result result count")

set(version1_index "${TEST_DIRECTORY}/version1.sqlite")
execute_process(
    COMMAND "${SCALPS_INDEX_PREPARE}" "${version1_index}" version1
    RESULT_VARIABLE prepare_result
    ERROR_VARIABLE prepare_error
)
require_equal("${prepare_result}" "0" "prepare version 1 fixture index")
require_equal("${prepare_error}" "" "prepare version 1 fixture index stderr")
run_scalps(result output error search --format json --index version1.sqlite
    --limit 5 get schema)
require_equal("${result}" "0" "complete version 1 JSON exit status")
require_equal("${error}" "" "complete version 1 JSON stderr")
check_cli_json("${output}" "compact" "version1-compact")

run_scalps(result output error search --format json --verbose
    --index version1.sqlite --limit 5 get schema)
require_equal("${result}" "0" "verbose version 1 JSON exit status")
require_equal("${error}" "" "verbose version 1 JSON stderr")
check_cli_json("${output}" "verbose:version1-source-revision"
    "version1-verbose")
string(JSON verbose_result_id GET "${output}" results 0 id)

run_scalps_in_locale(result output error search --format json -v
    --index version1.sqlite --limit 5 get schema)
require_equal("${result}" "0" "localized version 1 JSON exit status")
require_equal("${error}" "" "localized version 1 JSON stderr")
check_cli_json("${output}" "verbose:version1-source-revision"
    "version1-localized")
string(JSON localized_result_id GET "${output}" results 0 id)
require_equal("${localized_result_id}" "${verbose_result_id}"
    "locale-independent verbose result ID")

execute_process(
    COMMAND "${SCALPS_INDEX_PREPARE}" "${version1_index}" absent-revision
    RESULT_VARIABLE prepare_result
    ERROR_VARIABLE prepare_error
)
require_equal("${prepare_result}" "0" "remove version 1 source revision")
require_equal("${prepare_error}" "" "remove version 1 source revision stderr")
run_scalps(result output error search --format json -v
    --index version1.sqlite --limit 5 get schema)
require_equal("${result}" "0" "absent revision JSON exit status")
require_equal("${error}" "" "absent revision JSON stderr")
check_cli_json("${output}" "verbose:null" "version1-absent")
string(JSON absent_revision_result_id GET "${output}" results 0 id)
require_equal("${absent_revision_result_id}" "${verbose_result_id}"
    "index-revision-independent verbose result ID")

foreach(invalid_limit IN ITEMS -1 word 1.5)
    run_scalps(result output error search --limit "${invalid_limit}" wrap)
    require_equal("${result}" "2" "invalid limit exit status")
    require_equal("${output}" "" "invalid limit stdout")
    if(NOT error MATCHES "invalid search limit")
        message(FATAL_ERROR "invalid limit error:\n${error}")
    endif()
endforeach()

run_scalps(result output error search --limit)
require_equal("${result}" "2" "missing limit exit status")
if(NOT error MATCHES "--limit requires a count")
    message(FATAL_ERROR "missing limit error:\n${error}")
endif()

run_scalps(result output error search --format)
require_equal("${result}" "2" "missing format exit status")
require_equal("${output}" "" "missing format stdout")
if(NOT error MATCHES "--format requires human or json")
    message(FATAL_ERROR "missing format error:\n${error}")
endif()

run_scalps(result output error search --format yaml wrap)
require_equal("${result}" "2" "unknown format exit status")
require_equal("${output}" "" "unknown format stdout")
if(NOT error MATCHES "unknown search format 'yaml'")
    message(FATAL_ERROR "unknown format error:\n${error}")
endif()

foreach(verbose_option IN ITEMS --verbose -v)
    run_scalps(result output error search
        "${verbose_option}" --format json wrap)
    require_equal("${result}" "0" "verbose before JSON exit status")
    require_equal("${error}" "" "verbose before JSON stderr")
    string(JSON json_score_type TYPE "${output}" results 0 score)
    require_equal("${json_score_type}" "OBJECT"
        "verbose before JSON score type")

    run_scalps(result output error search
        --format json "${verbose_option}" wrap)
    require_equal("${result}" "0" "verbose after JSON exit status")
    require_equal("${error}" "" "verbose after JSON stderr")
    string(JSON json_index_type TYPE "${output}" index)
    require_equal("${json_index_type}" "OBJECT"
        "verbose after JSON index type")
endforeach()

run_scalps(result output error search --index absent.sqlite wrap)
require_equal("${result}" "2" "missing index exit status")
require_equal("${output}" "" "missing index stdout")
if(NOT error MATCHES "index does not exist")
    message(FATAL_ERROR "missing index error:\n${error}")
endif()
if(EXISTS "${TEST_DIRECTORY}/absent.sqlite")
    message(FATAL_ERROR "search created a missing index")
endif()
require_json_search_failure("JSON missing index" "index does not exist"
    --index absent.sqlite wrap)

file(WRITE "${TEST_DIRECTORY}/empty.sqlite" "")
run_scalps(result output error search --index empty.sqlite wrap)
require_equal("${result}" "2" "empty index exit status")
require_equal("${output}" "" "empty index stdout")
if(NOT error MATCHES "not a scalps index: storage schema is missing")
    message(FATAL_ERROR "empty index error:\n${error}")
endif()
require_json_search_failure("JSON empty index"
    "not a scalps index: storage schema is missing"
    --index empty.sqlite wrap)

foreach(index_mode IN ITEMS incomplete extractor ranking)
    set(test_index "${TEST_DIRECTORY}/${index_mode}.sqlite")
    execute_process(
        COMMAND "${SCALPS_INDEX_PREPARE}" "${test_index}" "${index_mode}"
        RESULT_VARIABLE prepare_result
        ERROR_VARIABLE prepare_error
    )
    require_equal("${prepare_result}" "0" "prepare ${index_mode} index")
    require_equal("${prepare_error}" "" "prepare ${index_mode} stderr")
    run_scalps(result output error search --index "${test_index}" wrap)
    require_equal("${result}" "2" "${index_mode} index exit status")
    require_equal("${output}" "" "${index_mode} index stdout")
    if(index_mode STREQUAL "incomplete")
        set(expected_error "identity metadata is missing")
    elseif(index_mode STREQUAL "ranking")
        set(expected_error "ranking configuration version is incompatible")
    else()
        set(expected_error "${index_mode} version is incompatible")
    endif()
    if(NOT error MATCHES "${expected_error}")
        message(FATAL_ERROR "${index_mode} index error:\n${error}")
    endif()
    require_json_search_failure("JSON ${index_mode} index"
        "${expected_error}" --index "${test_index}" wrap)
endforeach()

file(WRITE "${TEST_DIRECTORY}/invalid.sqlite" "not a SQLite database\n")
run_scalps(result output error search --index invalid.sqlite wrap)
require_equal("${result}" "2" "invalid index exit status")
require_equal("${output}" "" "invalid index stdout")
if(error STREQUAL "")
    message(FATAL_ERROR "invalid index has no diagnostic")
endif()
require_json_search_failure("JSON corrupt storage" ".+"
    --index invalid.sqlite wrap)

require_json_search_failure("JSON unsearchable query"
    "search query has no searchable tokens" "!!!")

run_scalps(result output error search)
require_equal("${result}" "2" "missing query exit status")
require_equal("${output}" "" "missing query stdout")
require_equal("${error}"
    "scalps: error: search requires a query\nTry 'scalps --help' for usage.\n"
    "missing query stderr")
require_json_search_failure("JSON missing query" "search requires a query")

run_scalps(result output error unknown)
require_equal("${result}" "2" "unknown command exit status")
require_equal("${output}" "" "unknown command stdout")
require_equal("${error}"
    "scalps: error: unknown command 'unknown'\nTry 'scalps --help' for usage.\n"
    "unknown command stderr")
