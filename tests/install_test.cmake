foreach(required_variable IN ITEMS BUILD_DIRECTORY INSTALL_BINDIR INSTALL_DOCDIR
                                   CXX_COMPILER PROJECT_VERSION TEST_DIRECTORY)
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
set(consumer_fixture
    "${prefix}/${INSTALL_DOCDIR}/fixtures/search-response-v1.json")
if(NOT EXISTS "${executable}")
    message(FATAL_ERROR "installed executable does not exist: ${executable}")
endif()
if(NOT EXISTS "${license}")
    message(FATAL_ERROR "installed license does not exist: ${license}")
endif()
foreach(document IN ITEMS "${readme}" "${output_specification}"
                          "${consumer_fixture}")
    if(NOT EXISTS "${document}")
        message(FATAL_ERROR "installed documentation does not exist: ${document}")
    endif()
endforeach()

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
    "#include <stddef.h>\nint installedFixture(size_t value) { return static_cast<int>(value); }\n")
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
