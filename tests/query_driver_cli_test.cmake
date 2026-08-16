foreach(required IN ITEMS SCALPS_EXECUTABLE TEST_DIRECTORY)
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

function(require_match text pattern description)
    if(NOT "${text}" MATCHES "${pattern}")
        message(FATAL_ERROR "${description}:\n${text}")
    endif()
endfunction()

function(require_not_match text pattern description)
    if("${text}" MATCHES "${pattern}")
        message(FATAL_ERROR "${description}:\n${text}")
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

function(write_driver path log_file target includes builtin exit_code)
    set(script "#!/bin/sh\n")
    string(APPEND script "printf '%s\\n' \"$0 $*\" >> '${log_file}'\n")
    string(APPEND script "for arg in \"$@\"; do\n")
    string(APPEND script
        "  if [ \"$arg\" = '-print-file-name=include' ]; then\n")
    string(APPEND script "    printf '%s\\n' '${builtin}'\n")
    string(APPEND script "    exit 0\n")
    string(APPEND script "  fi\n")
    string(APPEND script "done\n")
    if(NOT "${exit_code}" STREQUAL "0")
        string(APPEND script "exit ${exit_code}\n")
    else()
        string(APPEND script "cat <<'EOF'\n")
        string(APPEND script "Target: ${target}\n")
        string(APPEND script "#include <...> search starts here:\n")
        foreach(include IN LISTS includes)
            string(APPEND script " ${include}\n")
        endforeach()
        string(APPEND script " ${builtin}\n")
        string(APPEND script "End of search list.\n")
        string(APPEND script "EOF\n")
        string(APPEND script "exit 0\n")
    endif()
    get_filename_component(driver_dir "${path}" DIRECTORY)
    file(MAKE_DIRECTORY "${driver_dir}")
    file(WRITE "${path}" "${script}")
    file(CHMOD "${path}" PERMISSIONS
        OWNER_READ OWNER_WRITE OWNER_EXECUTE
        GROUP_READ GROUP_EXECUTE
        WORLD_READ WORLD_EXECUTE)
endfunction()

function(write_failing_driver path log_file)
    set(script "#!/bin/sh\n")
    string(APPEND script "printf '%s\\n' \"$0 $*\" >> '${log_file}'\n")
    string(APPEND script "exit 1\n")
    get_filename_component(driver_dir "${path}" DIRECTORY)
    file(MAKE_DIRECTORY "${driver_dir}")
    file(WRITE "${path}" "${script}")
    file(CHMOD "${path}" PERMISSIONS
        OWNER_READ OWNER_WRITE OWNER_EXECUTE
        GROUP_READ GROUP_EXECUTE
        WORLD_READ WORLD_EXECUTE)
endfunction()

function(write_compile_commands)
    set(entries "")
    foreach(entry IN LISTS ARGN)
        if(entries)
            string(APPEND entries ",")
        endif()
        string(APPEND entries "${entry}")
    endforeach()
    file(WRITE "${project_directory}/build/compile_commands.json"
        "[${entries}]")
endfunction()

function(compile_entry driver source)
    set(entry
        "{\"directory\":\"${project_directory}\",\"file\":\"${source}\",\"arguments\":[\"${driver}\",\"-std=c++17\",\"-c\",\"${source}\"]}"
        PARENT_SCOPE)
endfunction()

function(reset_workspace name)
    set(directory "${TEST_DIRECTORY}/${name}")
    file(REMOVE_RECURSE "${directory}")
    file(MAKE_DIRECTORY
        "${directory}/project/build"
        "${directory}/project/.scalps"
        "${directory}/toolchain/wrappers/bin"
        "${directory}/toolchain/other/bin"
        "${directory}/toolchain/sysinc"
        "${directory}/toolchain/builtin"
        "${directory}/bin")
    file(WRITE "${directory}/toolchain/sysinc/extra.h"
        "#pragma once\ninline int extra_value() { return 7; }\n")
    file(WRITE "${directory}/project/a.cxx"
        "#include <extra.h>\nint a_value() { return extra_value(); }\n")
    file(WRITE "${directory}/project/b.cxx" "int b_value() { return 2; }\n")
    set(workspace "${directory}" PARENT_SCOPE)
    set(project_directory "${directory}/project" PARENT_SCOPE)
    set(index_path "${directory}/project/.scalps/index.sqlite" PARENT_SCOPE)
    set(driver_path
        "${directory}/toolchain/wrappers/bin/g++" PARENT_SCOPE)
    set(other_driver_path
        "${directory}/toolchain/other/bin/g++" PARENT_SCOPE)
    set(sysinc "${directory}/toolchain/sysinc" PARENT_SCOPE)
    set(builtin "${directory}/toolchain/builtin" PARENT_SCOPE)
    set(driver_log "${directory}/toolchain/driver.log" PARENT_SCOPE)
    set(allowlist_pattern
        "${directory}/toolchain/wrappers/**" PARENT_SCOPE)
    set(bin_directory "${directory}/bin" PARENT_SCOPE)
endfunction()

file(REMOVE_RECURSE "${TEST_DIRECTORY}")
file(MAKE_DIRECTORY "${TEST_DIRECTORY}")

# ---------------------------------------------------------------------------
# Help describes the option for index and status.
# ---------------------------------------------------------------------------
execute_process(
    COMMAND "${SCALPS_EXECUTABLE}" --help
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error
)
require_equal("${result}" "0" "--help exit status")
require_equal("${error}" "" "--help stderr")
require_match("${output}" "--query-driver <pattern>"
    "--help documents --query-driver")
require_match("${output}" "Authorize GCC-compatible compiler"
    "--help describes query-driver purpose")
require_match("${output}" "keyword 'auto'"
    "--help documents auto exact-driver authorization")
require_match("${output}" "\\.scalps/query-driver"
    "--help documents project query-driver config")
require_match("${output}" "/nix/store/"
    "--help documents Nix store default authorization")
require_match("${output}" "index --full"
    "--help documents disabling discovery with --full")

# ---------------------------------------------------------------------------
# Pattern validation and unmatched allowlists.
# ---------------------------------------------------------------------------
reset_workspace(validation)
write_driver("${driver_path}" "${driver_log}" "x86_64-unknown-linux-gnu"
    "${sysinc}" "${builtin}" 0)
compile_entry("${driver_path}" "a.cxx")
set(a_entry "${entry}")
write_compile_commands("${a_entry}")

run_scalps(result output error index --query-driver)
require_equal("${result}" "2" "missing pattern exit status")
require_match("${error}" "--query-driver requires a pattern"
    "missing pattern diagnostic")

run_scalps(result output error index --query-driver "relative/path")
require_equal("${result}" "2" "relative pattern exit status")
require_match("${error}" "absolute path glob"
    "relative pattern diagnostic")

run_scalps(result output error index
    --query-driver "/no/such/driver/**")
require_equal("${result}" "2" "unmatched allowlist exit status")
require_match("${error}"
    "no compilation command matches the --query-driver allowlist"
    "unmatched allowlist diagnostic")
require_equal("${output}" "" "unmatched allowlist stdout")

# A compilation database can outlive a Nix store compiler path. Diagnose the
# stale recorded path directly instead of reporting an opaque process exit 127.
reset_workspace(missing-driver)
compile_entry("${driver_path}" "a.cxx")
write_compile_commands("${entry}")

run_scalps(result output error index --query-driver auto)
require_equal("${result}" "2" "missing driver exit status")
require_equal("${output}" "" "missing driver stdout")
require_match("${error}"
    "compiler query driver does not exist: .*/wrappers/bin/g\\+\\+"
    "missing driver diagnostic")
require_match("${error}" "regenerate the compilation database"
    "missing driver recovery")
require_not_match("${error}" "Indexing [0-9]"
    "missing driver does not start extraction")

# Shell metacharacters are pattern text, not shell syntax. Spaces and $()
# would split or execute under a shell; scalps must treat them as one path
# glob argv.
set(shell_marker "${TEST_DIRECTORY}/shell-pwned")
file(REMOVE "${shell_marker}")
set(meta_pattern
    "/tmp/scalps meta \$(touch ${shell_marker}) and quotes'\"/**")
execute_process(
    COMMAND
        "${SCALPS_EXECUTABLE}"
        index
        --query-driver
        "${meta_pattern}"
    WORKING_DIRECTORY "${project_directory}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error
)
require_equal("${result}" "2" "metacharacter pattern exit status")
require_match("${error}"
    "no compilation command matches the --query-driver allowlist"
    "metacharacter pattern is not shell-evaluated")
if(EXISTS "${shell_marker}")
    message(FATAL_ERROR
        "metacharacter pattern must not run shell commands:\n${error}")
endif()

# ---------------------------------------------------------------------------
# Successful queried index, mixed authorization, and verbose summary.
# ---------------------------------------------------------------------------
reset_workspace(mixed)
write_driver("${driver_path}" "${driver_log}" "x86_64-unknown-linux-gnu"
    "${sysinc}" "${builtin}" 0)
write_driver("${other_driver_path}" "${driver_log}"
    "x86_64-unknown-linux-gnu" "${sysinc}" "${builtin}" 0)
compile_entry("${driver_path}" "a.cxx")
set(a_entry "${entry}")
compile_entry("${other_driver_path}" "b.cxx")
set(b_entry "${entry}")
write_compile_commands("${a_entry}" "${b_entry}")

run_scalps(result output error index -v
    --query-driver "${allowlist_pattern}")
require_equal("${result}" "0" "mixed queried index exit status")
require_match("${output}" "Compiler query configuration:"
    "verbose query summary header")
require_match("${output}" "allowlist: .*/wrappers/\\*\\*"
    "verbose allowlist line")
require_match("${output}" "driver: .*/wrappers/bin/g\\+\\+"
    "verbose resolved driver")
require_match("${output}" "target: x86_64-unknown-linux-gnu"
    "verbose derived target")
require_match("${output}" "system includes: .*/sysinc"
    "verbose derived includes")
require_match("${output}" "authorized commands: 1 of 2"
    "verbose mixed authorization count")
require_match("${output}" "Index written:"
    "mixed queried index written")
require_match("${error}" "Indexing 1/2: a.cxx"
    "mixed extraction progress for authorized unit")
require_match("${error}" "Indexing 2/2: b.cxx"
    "mixed extraction progress for unqueried unit")

file(READ "${driver_log}" log_contents)
require_match("${log_contents}"
    ".*/wrappers/bin/g\\+\\+ -E -v -x c\\+\\+ -"
    "authorized driver received discovery probe")
require_match("${log_contents}"
    ".*/wrappers/bin/g\\+\\+ -print-file-name=include"
    "authorized driver received builtin probe")
require_not_match("${log_contents}" "/other/bin/"
    "unauthorized driver is never executed")

run_scalps(result output error search --limit 5 a_value)
require_equal("${result}" "0" "search after queried index")
require_match("${output}" "a_value"
    "queried definition is searchable")

run_scalps(result output error status
    --query-driver "${allowlist_pattern}")
require_equal("${result}" "0" "status with authorization is fresh")
require_match("${output}" "Index is fresh\\."
    "authorized status reports fresh")

run_scalps(result output error status)
require_equal("${result}" "2" "status without authorization is unknown")
require_match("${output}" "Index freshness is unknown\\."
    "missing authorization status header")
require_match("${output}"
    "stored index used compiler querying but current authorization is missing"
    "missing authorization status detail")

# Quoting: the same absolute pattern may be supplied with shell-style
# surrounding characters only when the argv value itself is absolute. A
# quoted absolute path remains absolute after the shell strips quotes;
# cmake passes the bare absolute path here to model that resolved argv.
run_scalps(result output error status
    --query-driver "${driver_path}")
require_equal("${result}" "0"
    "exact absolute driver path as allowlist is fresh")

# ---------------------------------------------------------------------------
# Bare compiler resolution through PATH.
# ---------------------------------------------------------------------------
reset_workspace(bare)
set(bare_driver "${bin_directory}/scalps-test-g++")
write_driver("${bare_driver}" "${driver_log}" "x86_64-unknown-linux-gnu"
    "${sysinc}" "${builtin}" 0)
file(WRITE "${project_directory}/a.cxx"
    "#include <extra.h>\nint a_value() { return extra_value(); }\n")
compile_entry("scalps-test-g++" "a.cxx")
set(a_entry "${entry}")
write_compile_commands("${a_entry}")

set(env_path "${bin_directory}:$ENV{PATH}")
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env "PATH=${env_path}"
        "${SCALPS_EXECUTABLE}" index
        --query-driver "${bin_directory}/**"
    WORKING_DIRECTORY "${project_directory}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error
)
require_equal("${result}" "0" "bare compiler PATH resolution exit status")
require_match("${output}" "Index written:"
    "bare compiler index written")
file(READ "${driver_log}" log_contents)
require_match("${log_contents}" "scalps-test-g\\+\\+"
    "bare compiler resolved and executed from PATH")

execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env "PATH=${env_path}"
        "${SCALPS_EXECUTABLE}" status
        --query-driver "${bin_directory}/**"
    WORKING_DIRECTORY "${project_directory}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error
)
require_equal("${result}" "0" "bare compiler status exit status")
require_match("${output}" "Index is fresh\\."
    "bare compiler status is fresh")

# ---------------------------------------------------------------------------
# Missing authorization refuses replacement; --full disables discovery.
# ---------------------------------------------------------------------------
reset_workspace(auth-missing)
write_driver("${driver_path}" "${driver_log}" "x86_64-unknown-linux-gnu"
    "${sysinc}" "${builtin}" 0)
compile_entry("${driver_path}" "a.cxx")
set(a_entry "${entry}")
write_compile_commands("${a_entry}")

run_scalps(result output error index
    --query-driver "${allowlist_pattern}")
require_equal("${result}" "0" "authorization baseline index")

file(WRITE "${project_directory}/a.cxx"
    "#include <extra.h>\nint a_value() { return extra_value() + 1; }\n")

run_scalps(result output error index)
require_equal("${result}" "2"
    "missing authorization without --full exit status")
require_match("${error}"
    "stored index used compiler querying but current --query-driver authorization is missing"
    "missing authorization diagnostic")
require_match("${error}" "--full"
    "missing authorization mentions --full recovery")

run_scalps(result output error search --limit 1 a_value)
require_equal("${result}" "0"
    "prior index remains searchable after refused replacement")
require_match("${output}" "a_value"
    "prior definition still present after refused replacement")

# --full is the explicit path to drop querying. Use a self-contained source
# so the unqueried rebuild does not depend on wrapper-discovered includes.
file(WRITE "${project_directory}/a.cxx" "int a_value() { return 3; }\n")
run_scalps(result output error index --full)
require_equal("${result}" "0"
    "explicit --full rebuilds without querying")
require_match("${output}" "Index written:"
    "--full without query-driver rewrites the index")

run_scalps(result output error status)
require_equal("${result}" "0"
    "status is fresh after unqueried --full rebuild")
require_match("${output}" "Index is fresh\\."
    "unqueried full rebuild needs no status authorization")

# ---------------------------------------------------------------------------
# Failed authorized probe preserves the prior complete index.
# ---------------------------------------------------------------------------
reset_workspace(probe-fail)
write_driver("${driver_path}" "${driver_log}" "x86_64-unknown-linux-gnu"
    "${sysinc}" "${builtin}" 0)
compile_entry("${driver_path}" "a.cxx")
set(a_entry "${entry}")
write_compile_commands("${a_entry}")

run_scalps(result output error index
    --query-driver "${allowlist_pattern}")
require_equal("${result}" "0" "probe-fail baseline index")

write_failing_driver("${driver_path}" "${driver_log}")

set(first_failure_index "${workspace}/first-failure.sqlite")
run_scalps(result output error index
    --index "${first_failure_index}"
    --query-driver "${allowlist_pattern}")
require_equal("${result}" "2"
    "failed first probe index exit status")
require_match("${error}" "scalps: error:"
    "failed first probe reports an error")
require_not_match("${error}" "Indexing [0-9]"
    "failed first probe does not start extraction")
require_not_match("${error}" "Finalizing"
    "failed first probe does not finalize extraction")
require_not_match("${output}" "Index written:"
    "failed first probe does not write an index")
if(EXISTS "${first_failure_index}")
    message(FATAL_ERROR
        "failed first probe must not create an index:\n${output}\n${error}")
endif()

run_scalps(result output error index
    --query-driver "${allowlist_pattern}")
require_equal("${result}" "2" "failed probe index exit status")
require_match("${error}" "scalps: error:"
    "failed probe reports an error")
require_not_match("${output}" "Index written:"
    "failed probe does not write a replacement")

run_scalps(result output error search --limit 1 a_value)
require_equal("${result}" "0"
    "prior index remains searchable after failed probe")
require_match("${output}" "a_value"
    "failed probe leaves prior definitions searchable")

run_scalps(result output error index --full
    --query-driver "${allowlist_pattern}")
require_equal("${result}" "2"
    "failed full-rebuild probe exit status")
require_not_match("${error}" "Indexing [0-9]"
    "failed full-rebuild probe does not start extraction")
require_not_match("${output}" "Index written:"
    "failed full-rebuild probe does not replace the index")

run_scalps(result output error search --limit 1 a_value)
require_equal("${result}" "0"
    "prior index remains searchable after failed full-rebuild probe")
require_match("${output}" "a_value"
    "failed full-rebuild probe preserves prior definitions")

run_scalps(result output error status
    --query-driver "${allowlist_pattern}")
require_equal("${result}" "2" "failed probe status exit status")
require_match("${output}" "Index freshness is unknown\\."
    "failed probe makes status unknown")

# ---------------------------------------------------------------------------
# Changed query configuration makes status stale and triggers re-extraction.
# ---------------------------------------------------------------------------
reset_workspace(stale-query)
write_driver("${driver_path}" "${driver_log}" "x86_64-unknown-linux-gnu"
    "${sysinc}" "${builtin}" 0)
compile_entry("${driver_path}" "a.cxx")
set(a_entry "${entry}")
write_compile_commands("${a_entry}")

run_scalps(result output error index
    --query-driver "${allowlist_pattern}")
require_equal("${result}" "0" "stale-query baseline index")

set(sysinc2 "${workspace}/toolchain/sysinc2")
file(MAKE_DIRECTORY "${sysinc2}")
file(WRITE "${sysinc2}/extra.h"
    "#pragma once\ninline int extra_value() { return 9; }\n")
write_driver("${driver_path}" "${driver_log}" "x86_64-unknown-linux-gnu"
    "${sysinc2}" "${builtin}" 0)

run_scalps(result output error status
    --query-driver "${allowlist_pattern}")
require_equal("${result}" "1" "changed query status is stale")
require_match("${output}" "Index is stale\\."
    "changed query status header")
require_match("${output}"
    "effective compilation command or query configuration changed"
    "changed query status detail")

run_scalps(result output error index -v
    --query-driver "${allowlist_pattern}")
require_equal("${result}" "0" "changed query re-index exit status")
require_match("${output}" "Index written:"
    "changed query re-index writes")
require_match("${output}" "system includes: .*/sysinc2"
    "verbose summary shows updated includes")

run_scalps(result output error status
    --query-driver "${allowlist_pattern}")
require_equal("${result}" "0" "status fresh after re-query")
require_match("${output}" "Index is fresh\\."
    "re-queried index is fresh")

# ---------------------------------------------------------------------------
# auto authorizes exact resolved drivers; none disables discovery.
# ---------------------------------------------------------------------------
reset_workspace(auto-mode)
write_driver("${driver_path}" "${driver_log}" "x86_64-unknown-linux-gnu"
    "${sysinc}" "${builtin}" 0)
compile_entry("${driver_path}" "a.cxx")
write_compile_commands("${entry}")

run_scalps(result output error index --query-driver auto -v)
require_equal("${result}" "0" "auto query-driver indexes")
require_match("${output}" "driver: .*/wrappers/bin/g\\+\\+"
    "auto authorizes the exact resolved driver")
require_match("${output}" "system includes: .*/sysinc"
    "auto recovers system includes")

run_scalps(result output error status --query-driver auto)
require_equal("${result}" "0" "auto status is fresh")
require_match("${output}" "Index is fresh\\."
    "auto status re-authorizes")

run_scalps(result output error status --query-driver none)
require_equal("${result}" "2" "none leaves queried index unauthorized")
require_match("${output}" "Index freshness is unknown\\."
    "none reports unknown freshness for a queried index")

file(WRITE "${project_directory}/.scalps/query-driver"
    "# project allowlist\nauto\n")
run_scalps(result output error status)
require_equal("${result}" "0" "config auto status is fresh")
require_match("${output}" "Index is fresh\\."
    "config file supplies auto without CLI flags")

file(WRITE "${project_directory}/.scalps/query-driver" "none\n")
run_scalps(result output error status)
require_equal("${result}" "2" "config none status is unauthorized")
require_match("${output}" "Index freshness is unknown\\."
    "config none disables discovery")

message(STATUS "query-driver CLI tests passed")
