find_program(SCALPS_TEST_CLANG_COMPILER
    NAMES clang++-${LLVM_VERSION_MAJOR} clang++
    HINTS "${LLVM_TOOLS_BINARY_DIR}"
    REQUIRED
)

# Prefer the Clang package's unwrapped driver so PCH fixtures match the
# embedded frontend's resource directory and predefined macros. Nix compiler
# wrappers inject PIC/optimize flags that the in-process frontend does not.
find_program(SCALPS_TEST_CLANG_UNWRAPPED
    NAMES clang++-${LLVM_VERSION_MAJOR} clang++
    HINTS
        "${CLANG_INSTALL_PREFIX}/bin"
        "${LLVM_TOOLS_BINARY_DIR}"
    NO_DEFAULT_PATH
)
if(NOT SCALPS_TEST_CLANG_UNWRAPPED)
    set(SCALPS_TEST_CLANG_UNWRAPPED "${SCALPS_TEST_CLANG_COMPILER}")
endif()
message(STATUS "Test PCH compiler: ${SCALPS_TEST_CLANG_UNWRAPPED}")

# Resolve the build compiler to the path matching will use after symlink
# normalization. Nix wrappers often expose c++ -> clang++; the allowlist must
# name the resolved executable so extraction and CLI tests can authorize it.
get_filename_component(SCALPS_TEST_QUERY_DRIVER
    "${CMAKE_CXX_COMPILER}" REALPATH
)
if(NOT EXISTS "${SCALPS_TEST_QUERY_DRIVER}")
    set(SCALPS_TEST_QUERY_DRIVER "${CMAKE_CXX_COMPILER}")
endif()
message(STATUS
    "Test compiler query-driver allowlist: ${SCALPS_TEST_QUERY_DRIVER}"
)

add_test(
    NAME scalps_commit_message
    COMMAND sh
        ${CMAKE_CURRENT_SOURCE_DIR}/commit_message_test.sh
        ${CMAKE_SOURCE_DIR}/tools/commit
)

add_library(scalps_fixture OBJECT
    fixtures/definitions.cxx
    fixtures/definitions_second.cxx
)
target_compile_features(scalps_fixture PRIVATE cxx_std_17)

add_executable(scalps_definition_test
    definition_test.cxx
)
target_link_libraries(scalps_definition_test PRIVATE scalps_core)

add_test(
    NAME scalps_definition
    COMMAND scalps_definition_test
)

add_executable(scalps_text_analysis_test
    text_analysis_test.cxx
)
target_link_libraries(scalps_text_analysis_test PRIVATE scalps_core)

add_test(
    NAME scalps_text_analysis
    COMMAND scalps_text_analysis_test
)

add_executable(scalps_extraction_test
    extraction_test.cxx
)
target_link_libraries(scalps_extraction_test PRIVATE scalps_core)

add_test(
    NAME scalps_extraction
    COMMAND scalps_extraction_test
        ${CMAKE_BINARY_DIR}/compile_commands.json
        ${CMAKE_SOURCE_DIR}
        ${CMAKE_CXX_COMPILER}
        ${SCALPS_TEST_QUERY_DRIVER}
)

add_executable(scalps_extraction_scheduler_test
    extraction_scheduler_test.cxx
)
target_include_directories(scalps_extraction_scheduler_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src
)
target_link_libraries(scalps_extraction_scheduler_test PRIVATE
    scalps_core
    Threads::Threads
)

add_test(
    NAME scalps_extraction_scheduler
    COMMAND scalps_extraction_scheduler_test
)

add_executable(scalps_merge_test
    merge_test.cxx
)
target_link_libraries(scalps_merge_test PRIVATE scalps_core)

add_test(
    NAME scalps_merge
    COMMAND scalps_merge_test
)

add_executable(scalps_compilation_database_test
    compilation_database_loader_test.cxx
)
target_link_libraries(scalps_compilation_database_test PRIVATE scalps_core)

add_test(
    NAME scalps_compilation_database
    COMMAND scalps_compilation_database_test
        ${CMAKE_CURRENT_BINARY_DIR}/compilation-database-test
)

add_executable(scalps_query_driver_test
    query_driver_test.cxx
)
target_link_libraries(scalps_query_driver_test PRIVATE scalps_core Threads::Threads)

add_test(
    NAME scalps_query_driver
    COMMAND scalps_query_driver_test
        ${CMAKE_CURRENT_BINARY_DIR}/query-driver-test
)

add_executable(scalps_effective_command_test
    effective_command_test.cxx
)
target_link_libraries(scalps_effective_command_test PRIVATE scalps_core)

add_test(
    NAME scalps_effective_command
    COMMAND scalps_effective_command_test
        ${CMAKE_CURRENT_BINARY_DIR}/effective-command-test
)

add_executable(scalps_query_extraction_test
    query_extraction_test.cxx
)
target_link_libraries(scalps_query_extraction_test PRIVATE scalps_core)

add_test(
    NAME scalps_query_extraction
    COMMAND scalps_query_extraction_test
        ${CMAKE_CURRENT_BINARY_DIR}/query-extraction-test
        ${SCALPS_CLANG_RESOURCE_DIRECTORY}
)

add_executable(scalps_wrapper_agreement_test
    wrapper_agreement_test.cxx
)
target_link_libraries(scalps_wrapper_agreement_test PRIVATE scalps_core)

add_test(
    NAME scalps_wrapper_agreement
    COMMAND scalps_wrapper_agreement_test
        ${CMAKE_CURRENT_BINARY_DIR}/wrapper-agreement-test
        ${SCALPS_TEST_QUERY_DRIVER}
        ${SCALPS_CLANG_RESOURCE_DIRECTORY}
)

add_executable(scalps_storage_test
    storage_test.cxx
)
target_link_libraries(scalps_storage_test PRIVATE scalps_core Threads::Threads)

add_test(
    NAME scalps_storage
    COMMAND scalps_storage_test
        ${CMAKE_CURRENT_BINARY_DIR}/storage-test/index.sqlite
)

add_executable(scalps_index_lock_test
    index_lock_test.cxx
)
target_link_libraries(scalps_index_lock_test PRIVATE scalps_core)

add_test(
    NAME scalps_index_lock
    COMMAND scalps_index_lock_test
        ${CMAKE_CURRENT_BINARY_DIR}/index-lock-test
)

add_executable(scalps_process_coordination_test
    process_coordination_test.cxx
)
add_dependencies(scalps_process_coordination_test scalps)

add_test(
    NAME scalps_process_coordination
    COMMAND scalps_process_coordination_test
        $<TARGET_FILE:scalps>
        ${SCALPS_TEST_QUERY_DRIVER}
        ${CMAKE_CURRENT_BINARY_DIR}/process-coordination-test
)

add_executable(scalps_context_test
    context_test.cxx
)
target_link_libraries(scalps_context_test PRIVATE scalps_core)

add_test(
    NAME scalps_context
    COMMAND scalps_context_test
        ${CMAKE_CURRENT_BINARY_DIR}/context-test
)

add_executable(scalps_candidate_retrieval_test
    candidate_retrieval_test.cxx
)
target_link_libraries(scalps_candidate_retrieval_test PRIVATE scalps_core)

add_test(
    NAME scalps_candidate_retrieval
    COMMAND scalps_candidate_retrieval_test
        ${CMAKE_CURRENT_BINARY_DIR}/candidate-retrieval-test/index.sqlite
)

add_executable(scalps_structural_ranking_test
    structural_ranking_test.cxx
)
target_link_libraries(scalps_structural_ranking_test PRIVATE scalps_core)

add_test(
    NAME scalps_structural_ranking
    COMMAND scalps_structural_ranking_test
)

add_executable(scalps_lexical_ranking_test
    lexical_ranking_test.cxx
)
target_link_libraries(scalps_lexical_ranking_test PRIVATE scalps_core)

add_test(
    NAME scalps_lexical_ranking
    COMMAND scalps_lexical_ranking_test
)

add_executable(scalps_scalpel_editor_ranking_test
    scalpel_editor_ranking_test.cxx
)
target_link_libraries(scalps_scalpel_editor_ranking_test PRIVATE scalps_core)

add_test(
    NAME scalps_scalpel_editor_ranking
    COMMAND scalps_scalpel_editor_ranking_test
        ${CMAKE_CURRENT_BINARY_DIR}/scalpel-editor-ranking-test/index.sqlite
)

add_executable(scalps_search_test
    search_test.cxx
)
target_link_libraries(scalps_search_test PRIVATE scalps_core)

add_test(
    NAME scalps_search
    COMMAND scalps_search_test
        ${CMAKE_CURRENT_BINARY_DIR}/search-test
)

add_executable(scalps_output_format_test
    output_format_test.cxx
)
target_link_libraries(scalps_output_format_test PRIVATE
    scalps_core
    scalps_jsoncpp
)

add_test(
    NAME scalps_output_format
    COMMAND scalps_output_format_test
)

add_executable(scalps_indexing_test
    indexing_test.cxx
)
target_link_libraries(scalps_indexing_test PRIVATE scalps_core)

add_test(
    NAME scalps_indexing
    COMMAND scalps_indexing_test
        ${CMAKE_CURRENT_BINARY_DIR}/indexing-test
        ${SCALPS_CLANG_RESOURCE_DIRECTORY}
)

add_executable(scalps_query_incremental_lifecycle_test
    query_incremental_lifecycle_test.cxx
)
target_link_libraries(scalps_query_incremental_lifecycle_test
    PRIVATE scalps_core
)

add_test(
    NAME scalps_query_incremental_lifecycle
    COMMAND scalps_query_incremental_lifecycle_test
        ${CMAKE_CURRENT_BINARY_DIR}/query-incremental-lifecycle-test
        ${SCALPS_CLANG_RESOURCE_DIRECTORY}
)

add_executable(scalps_cli_index_inspect
    cli_index_inspect.cxx
)
target_link_libraries(scalps_cli_index_inspect PRIVATE scalps_core)

add_executable(scalps_cli_index_prepare
    cli_index_prepare.cxx
)
target_link_libraries(scalps_cli_index_prepare PRIVATE scalps_core)

add_executable(scalps_cli_json_check
    cli_json_check.cxx
)
target_link_libraries(scalps_cli_json_check PRIVATE scalps_jsoncpp)

add_executable(scalps_cli_index_compare
    cli_index_compare.cxx
)
target_link_libraries(scalps_cli_index_compare PRIVATE scalps_core)

add_test(
    NAME scalps_cli
    COMMAND ${CMAKE_COMMAND}
        -DSCALPS_EXECUTABLE=$<TARGET_FILE:scalps>
        -DSCALPS_INDEX_INSPECT=$<TARGET_FILE:scalps_cli_index_inspect>
        -DSCALPS_INDEX_COMPARE=$<TARGET_FILE:scalps_cli_index_compare>
        -DSCALPS_INDEX_PREPARE=$<TARGET_FILE:scalps_cli_index_prepare>
        -DSCALPS_CLI_JSON_CHECK=$<TARGET_FILE:scalps_cli_json_check>
        -DPROJECT_VERSION=${PROJECT_VERSION}
        -DQUERY_DRIVER=${SCALPS_TEST_QUERY_DRIVER}
        -DTEST_DIRECTORY=${CMAKE_CURRENT_BINARY_DIR}/cli-test
        -P ${CMAKE_CURRENT_SOURCE_DIR}/cli_test.cmake
)

add_test(
    NAME scalps_query_driver_cli
    COMMAND ${CMAKE_COMMAND}
        -DSCALPS_EXECUTABLE=$<TARGET_FILE:scalps>
        -DTEST_DIRECTORY=${CMAKE_CURRENT_BINARY_DIR}/query-driver-cli-test
        -P ${CMAKE_CURRENT_SOURCE_DIR}/query_driver_cli_test.cmake
)

add_test(
    NAME scalps_version1_consumer_fixture
    COMMAND scalps_cli_json_check
        ${CMAKE_SOURCE_DIR}/docs/fixtures/search-response-v1.json
        fixture
)

add_test(
    NAME scalps_incremental_cli_mutations
    COMMAND ${CMAKE_COMMAND}
        -DSCALPS_EXECUTABLE=$<TARGET_FILE:scalps>
        -DSCALPS_INDEX_COMPARE=$<TARGET_FILE:scalps_cli_index_compare>
        -DTEST_DIRECTORY=${CMAKE_CURRENT_BINARY_DIR}/incremental-cli-mutations
        -P ${CMAKE_CURRENT_SOURCE_DIR}/incremental_cli_mutations_test.cmake
)

add_test(
    NAME scalps_incremental_cli_lifecycle
    COMMAND ${CMAKE_COMMAND}
        -DSCALPS_EXECUTABLE=$<TARGET_FILE:scalps>
        -DSCALPS_INDEX_PREPARE=$<TARGET_FILE:scalps_cli_index_prepare>
        -DCLANG_COMPILER=${SCALPS_TEST_CLANG_COMPILER}
        -DCLANG_PCH_COMPILER=${SCALPS_TEST_CLANG_UNWRAPPED}
        -DCLANG_RESOURCE_DIRECTORY=${SCALPS_CLANG_RESOURCE_DIRECTORY}
        -DTEST_DIRECTORY=${CMAKE_CURRENT_BINARY_DIR}/incremental-cli-lifecycle
        -P ${CMAKE_CURRENT_SOURCE_DIR}/incremental_cli_lifecycle_test.cmake
)

add_test(
    NAME scalps_install
    COMMAND ${CMAKE_COMMAND}
        -DBUILD_DIRECTORY=${CMAKE_BINARY_DIR}
        -DCONFIGURATION=$<CONFIG>
        -DINSTALL_BINDIR=${CMAKE_INSTALL_BINDIR}
        -DOBJDUMP=${CMAKE_OBJDUMP}
        -DCXX_COMPILER=${SCALPS_TEST_QUERY_DRIVER}
        -DPROJECT_VERSION=${PROJECT_VERSION}
        -DTEST_DIRECTORY=${CMAKE_CURRENT_BINARY_DIR}/install-test
        -P ${CMAKE_CURRENT_SOURCE_DIR}/install_test.cmake
)

add_test(
    NAME scalps_fixture_compilation_database
    COMMAND ${CMAKE_COMMAND}
        -DCOMPILE_COMMANDS=${CMAKE_BINARY_DIR}/compile_commands.json
        -DFIXTURE_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/definitions.cxx
        -P ${CMAKE_CURRENT_SOURCE_DIR}/compilation_database_test.cmake
)
