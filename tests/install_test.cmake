foreach(required_variable IN ITEMS BUILD_DIRECTORY INSTALL_BINDIR INSTALL_DOCDIR
                                   OBJDUMP CXX_COMPILER PROJECT_VERSION
                                   TEST_DIRECTORY)
    if(NOT DEFINED ${required_variable})
        message(FATAL_ERROR "${required_variable} is required")
    endif()
endforeach()

file(REMOVE_RECURSE "${TEST_DIRECTORY}")
set(prefix "${TEST_DIRECTORY}/prefix")
set(project "${TEST_DIRECTORY}/project")
set(index "${TEST_DIRECTORY}/index.sqlite")
file(MAKE_DIRECTORY "${project}")

set(install_command "${CMAKE_COMMAND}" --install "${BUILD_DIRECTORY}")
if(NOT "${CONFIGURATION}" STREQUAL "")
    list(APPEND install_command --config "${CONFIGURATION}")
endif()
list(APPEND install_command --prefix "${prefix}")
execute_process(
    COMMAND ${install_command}
    RESULT_VARIABLE install_result
    OUTPUT_VARIABLE install_output
    ERROR_VARIABLE install_error
)
if(NOT install_result EQUAL 0)
    message(FATAL_ERROR
        "temporary-prefix install failed:\n${install_output}${install_error}")
endif()

set(executable "${prefix}/${INSTALL_BINDIR}/scalps")
set(license "${prefix}/${INSTALL_DOCDIR}/LICENSE")
set(readme "${prefix}/${INSTALL_DOCDIR}/README.md")
set(output_specification
    "${prefix}/${INSTALL_DOCDIR}/machine-readable-output.md")
set(context_document "${prefix}/${INSTALL_DOCDIR}/context.md")
set(consumer_fixture
    "${prefix}/${INSTALL_DOCDIR}/fixtures/search-response-v1.json")
if(NOT EXISTS "${executable}")
    message(FATAL_ERROR "installed executable does not exist: ${executable}")
endif()
if(NOT EXISTS "${license}")
    message(FATAL_ERROR "installed license does not exist: ${license}")
endif()
foreach(document IN ITEMS "${readme}" "${context_document}"
                          "${output_specification}"
                          "${consumer_fixture}")
    if(NOT EXISTS "${document}")
        message(FATAL_ERROR "installed documentation does not exist: ${document}")
    endif()
endforeach()

execute_process(
    COMMAND "${OBJDUMP}" -p "${executable}"
    RESULT_VARIABLE dependencies_result
    OUTPUT_VARIABLE dependencies_output
    ERROR_VARIABLE dependencies_error
)
if(NOT dependencies_result EQUAL 0 OR
   NOT dependencies_output MATCHES "NEEDED[ \t]+libjsoncpp\\.so")
    message(FATAL_ERROR
        "installed executable does not declare its JsonCpp runtime dependency:\n${dependencies_output}${dependencies_error}")
endif()

file(READ "${consumer_fixture}" fixture_document)
string(JSON fixture_schema ERROR_VARIABLE fixture_error GET
    "${fixture_document}" schema_version)
if(NOT fixture_error STREQUAL "NOTFOUND" OR NOT fixture_schema EQUAL 1)
    message(FATAL_ERROR
        "installed consumer fixture is not a version 1 JSON document: ${fixture_error}")
endif()

execute_process(
    COMMAND "${executable}" --version
    RESULT_VARIABLE version_result
    OUTPUT_VARIABLE version_output
    ERROR_VARIABLE version_error
)
if(NOT version_result EQUAL 0 OR
   NOT version_output STREQUAL "scalps ${PROJECT_VERSION}\n" OR
   NOT version_error STREQUAL "")
    message(FATAL_ERROR
        "installed executable version check failed:\n${version_output}${version_error}")
endif()

set(source "${project}/fixture.cxx")
file(WRITE "${source}"
    "#include <stddef.h>\n/// Convert an installed fixture value.\nint installedFixture(size_t value) { return static_cast<int>(value); }\n")
file(WRITE "${project}/compile_commands.json"
    "[{\"directory\":\"${project}\",\"file\":\"${source}\",\"arguments\":[\"${CXX_COMPILER}\",\"-std=c++17\",\"-c\",\"${source}\"]}]\n")

execute_process(
    COMMAND "${executable}" index
        --compile-commands "${project}/compile_commands.json"
        --project-root "${project}"
        --index "${index}"
    WORKING_DIRECTORY "${project}"
    RESULT_VARIABLE index_result
    OUTPUT_VARIABLE index_output
    ERROR_VARIABLE index_error
)
if(NOT index_result EQUAL 0)
    message(FATAL_ERROR
        "installed executable could not index a fixture:\n${index_output}${index_error}")
endif()

execute_process(
    COMMAND "${executable}" search --index "${index}" installedFixture
    WORKING_DIRECTORY "${project}"
    RESULT_VARIABLE search_result
    OUTPUT_VARIABLE search_output
    ERROR_VARIABLE search_error
)
if(NOT search_result EQUAL 0 OR NOT search_output MATCHES "installedFixture")
    message(FATAL_ERROR
        "installed executable could not search its index:\n${search_output}${search_error}")
endif()

execute_process(
    COMMAND "${executable}" context --index "${index}"
        --project-root "${project}" installedFixture
    WORKING_DIRECTORY "${project}"
    RESULT_VARIABLE context_result
    OUTPUT_VARIABLE context_output
    ERROR_VARIABLE context_error
)
if(NOT context_result EQUAL 0 OR NOT context_error STREQUAL "" OR
   NOT context_output MATCHES "^target: installedFixture" OR
   NOT context_output MATCHES "/// Convert an installed fixture value" OR
   NOT context_output MATCHES "int installedFixture")
    message(FATAL_ERROR
        "installed executable could not print context:\n${context_output}${context_error}")
endif()

execute_process(
    COMMAND "${executable}" search --format json --index "${index}"
        --limit 1 installedFixture
    WORKING_DIRECTORY "${project}"
    RESULT_VARIABLE json_search_result
    OUTPUT_VARIABLE json_search_output
    ERROR_VARIABLE json_search_error
)
string(JSON json_schema ERROR_VARIABLE json_parse_error GET
    "${json_search_output}" schema_version)
string(JSON json_result_name ERROR_VARIABLE json_name_error GET
    "${json_search_output}" results 0 qualified_name)
if(NOT json_search_result EQUAL 0 OR NOT json_search_error STREQUAL "" OR
   NOT json_parse_error STREQUAL "NOTFOUND" OR NOT json_schema EQUAL 1 OR
   NOT json_name_error STREQUAL "NOTFOUND" OR
   NOT json_result_name STREQUAL "installedFixture")
    message(FATAL_ERROR
        "installed executable JSON search check failed:\n${json_search_output}${json_search_error}${json_parse_error}${json_name_error}")
endif()
