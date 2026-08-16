cmake_minimum_required(VERSION 3.20)

# LLVM's CMake package runs C checks while configuring Clang dependencies.
project(scalps VERSION 1.0.0 LANGUAGES C CXX)

include(CTest)
include(GNUInstallDirs)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

message(STATUS
    "scalps releases are tested on openSUSE Leap 16 with GCC 15; other compatible configurations are allowed but not maintained or tested.")

option(SCALPS_STRICT_WARNINGS
    "Enable the project's warning set and treat warnings as errors"
    OFF
)
if(SCALPS_STRICT_WARNINGS)
    if(MSVC)
        add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/W4;/WX>")
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang|AppleClang)$")
        add_compile_options(
            "$<$<COMPILE_LANGUAGE:CXX>:-Wall;-Wextra;-Wpedantic;-Werror>"
        )
    else()
        message(FATAL_ERROR
            "SCALPS_STRICT_WARNINGS does not define warning flags for ${CMAKE_CXX_COMPILER_ID}.")
    endif()
endif()

find_package(Clang CONFIG QUIET)
if(NOT Clang_FOUND)
    message(FATAL_ERROR
        "Clang development files were not found. Install clang-devel or set Clang_DIR.")
endif()
if(NOT TARGET clang-cpp OR NOT TARGET LLVM)
    message(FATAL_ERROR
        "The Clang package must provide the clang-cpp and LLVM CMake targets.")
endif()
message(STATUS "Using LLVM and Clang ${LLVM_PACKAGE_VERSION}")

set(SCALPS_CLANG_RESOURCE_DIRECTORY "" CACHE PATH
    "Clang resource directory override; normally discovered from the Clang driver"
)

if(NOT SCALPS_CLANG_RESOURCE_DIRECTORY)
    find_program(_SCALPS_CLANG_DRIVER
        NAMES clang-${LLVM_VERSION_MAJOR} clang
        HINTS "${LLVM_TOOLS_BINARY_DIR}"
        NO_DEFAULT_PATH
    )

    if(NOT _SCALPS_CLANG_DRIVER)
        find_program(_SCALPS_CLANG_DRIVER
            NAMES clang-${LLVM_VERSION_MAJOR} clang
        )
    endif()

    if(NOT _SCALPS_CLANG_DRIVER)
        message(FATAL_ERROR
            "A Clang ${LLVM_VERSION_MAJOR} driver was not found. "
            "Install the matching Clang driver or set "
            "SCALPS_CLANG_RESOURCE_DIRECTORY."
        )
    endif()

    execute_process(
        COMMAND "${_SCALPS_CLANG_DRIVER}" --print-resource-dir
        RESULT_VARIABLE _SCALPS_CLANG_RESOURCE_RESULT
        OUTPUT_VARIABLE _SCALPS_CLANG_RESOURCE_OUTPUT
        ERROR_VARIABLE _SCALPS_CLANG_RESOURCE_ERROR
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_STRIP_TRAILING_WHITESPACE
    )

    if(NOT _SCALPS_CLANG_RESOURCE_RESULT EQUAL 0)
        message(FATAL_ERROR
            "${_SCALPS_CLANG_DRIVER} could not report its resource directory: "
            "${_SCALPS_CLANG_RESOURCE_ERROR}"
        )
    endif()

    file(TO_CMAKE_PATH
        "${_SCALPS_CLANG_RESOURCE_OUTPUT}"
        SCALPS_CLANG_RESOURCE_DIRECTORY
    )
    unset(_SCALPS_CLANG_DRIVER CACHE)
endif()

if(NOT EXISTS "${SCALPS_CLANG_RESOURCE_DIRECTORY}/include/stddef.h")
    message(FATAL_ERROR
        "The Clang resource directory does not contain include/stddef.h: "
        "${SCALPS_CLANG_RESOURCE_DIRECTORY}"
    )
endif()

message(STATUS
    "Using Clang resource directory: ${SCALPS_CLANG_RESOURCE_DIRECTORY}"
)

find_package(SQLite3 3.35 QUIET)
if(NOT SQLite3_FOUND)
    message(FATAL_ERROR
        "SQLite 3 development files were not found. Install sqlite3-devel.")
endif()
include(CheckCXXSourceRuns)
set(CMAKE_REQUIRED_LIBRARIES SQLite::SQLite3)
check_cxx_source_runs(
    "#include <sqlite3.h>
     int main() { return sqlite3_compileoption_used(\"ENABLE_FTS5\") ? 0 : 1; }"
    SCALPS_SQLITE_HAS_FTS5
)
unset(CMAKE_REQUIRED_LIBRARIES)
if(NOT SCALPS_SQLITE_HAS_FTS5)
    message(FATAL_ERROR "scalps requires SQLite built with FTS5 support.")
endif()

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(SCALPS_JSONCPP QUIET IMPORTED_TARGET jsoncpp)
endif()
if(TARGET PkgConfig::SCALPS_JSONCPP)
    set(SCALPS_JSONCPP_TARGET PkgConfig::SCALPS_JSONCPP)
else()
    find_package(jsoncpp CONFIG QUIET)
    if(TARGET JsonCpp::JsonCpp)
        set(SCALPS_JSONCPP_TARGET JsonCpp::JsonCpp)
    endif()
endif()
if(NOT SCALPS_JSONCPP_TARGET)
    message(FATAL_ERROR
        "JsonCpp development files were not found. Install jsoncpp-devel or set jsoncpp_DIR.")
endif()

add_library(scalps_jsoncpp INTERFACE)
target_link_libraries(scalps_jsoncpp INTERFACE ${SCALPS_JSONCPP_TARGET})

add_library(scalps_clang INTERFACE)
target_include_directories(scalps_clang SYSTEM INTERFACE
    ${LLVM_INCLUDE_DIRS}
    ${CLANG_INCLUDE_DIRS}
)
target_link_libraries(scalps_clang INTERFACE clang-cpp LLVM)

add_library(scalps_sqlite INTERFACE)
target_link_libraries(scalps_sqlite INTERFACE SQLite::SQLite3)

find_package(Threads REQUIRED)

add_library(scalps_core STATIC
    src/cli.cxx
    src/compilation_database.cxx
    src/context.cxx
    src/definition.cxx
    src/effective_command.cxx
    src/extraction.cxx
    src/extraction_scheduler.cxx
    src/index_lock.cxx
    src/indexing.cxx
    src/merge.cxx
    src/output_format.cxx
    src/query_driver.cxx
    src/search.cxx
    src/sha256.cxx
    src/storage.cxx
    src/text_analysis.cxx
)
set_property(TARGET scalps_core PROPERTY POSITION_INDEPENDENT_CODE TRUE)
target_compile_features(scalps_core PUBLIC cxx_std_17)
target_include_directories(scalps_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_compile_definitions(scalps_core PRIVATE
    SCALPS_CLANG_RESOURCE_DIRECTORY="${SCALPS_CLANG_RESOURCE_DIRECTORY}"
    SCALPS_VERSION="${PROJECT_VERSION}"
)
target_link_libraries(scalps_core PRIVATE
    scalps_clang
    scalps_jsoncpp
    scalps_sqlite
    Threads::Threads
)

add_executable(scalps
    src/main.cxx
)
target_link_libraries(scalps PRIVATE scalps_core)
include(CheckPIESupported)
check_pie_supported(LANGUAGES CXX)
if(NOT CMAKE_CXX_LINK_PIE_SUPPORTED)
    message(FATAL_ERROR "scalps requires linker support for PIE executables.")
endif()
set_property(TARGET scalps PROPERTY POSITION_INDEPENDENT_CODE TRUE)

install(
    TARGETS scalps
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
    COMPONENT Runtime
)

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
