add_library(scalps_fixture OBJECT
    fixtures/definitions.cxx
)
target_compile_features(scalps_fixture PRIVATE cxx_std_17)

add_test(
    NAME scalps_cli
    COMMAND ${CMAKE_COMMAND}
        -DSCALPS_EXECUTABLE=$<TARGET_FILE:scalps>
        -DTEST_DIRECTORY=${CMAKE_CURRENT_BINARY_DIR}/cli-test
        -P ${CMAKE_CURRENT_SOURCE_DIR}/cli_test.cmake
)
