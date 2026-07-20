cmake_minimum_required(VERSION 3.20)

# LLVM's CMake package runs C checks while configuring Clang dependencies.
project(scalps VERSION 0.1.0 LANGUAGES C CXX)

include(CTest)
include(GNUInstallDirs)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR
        "scalps supports only openSUSE Leap 16; found ${CMAKE_SYSTEM_NAME}.")
endif()
if(NOT EXISTS "/etc/os-release")
    message(FATAL_ERROR
        "scalps supports only openSUSE Leap 16, but /etc/os-release is unavailable.")
endif()
file(READ "/etc/os-release" SCALPS_OS_RELEASE)
if(NOT SCALPS_OS_RELEASE MATCHES "(^|\n)ID=\"?opensuse-leap\"?(\n|$)" OR
   NOT SCALPS_OS_RELEASE MATCHES "(^|\n)VERSION_ID=\"?16\\.0\"?(\n|$)")
    message(FATAL_ERROR
        "scalps supports only openSUSE Leap 16; /etc/os-release does not identify that environment.")
endif()
if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR
   CMAKE_CXX_COMPILER_VERSION VERSION_LESS 15 OR
   NOT CMAKE_CXX_COMPILER_VERSION VERSION_LESS 16)
    message(FATAL_ERROR
        "scalps supports the openSUSE Leap 16 GCC 15 compiler; found ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}.")
endif()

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

find_package(LLVM 19.1 CONFIG QUIET)
if(NOT LLVM_FOUND)
    message(FATAL_ERROR
        "LLVM 19.1 development files were not found. Install llvm19-devel or set LLVM_DIR.")
endif()

find_package(Clang 19.1 CONFIG QUIET)
if(NOT Clang_FOUND)
    message(FATAL_ERROR
        "Clang 19.1 development files were not found. Install clang19-devel or set Clang_DIR.")
endif()
if(NOT LLVM_VERSION_MAJOR EQUAL 19 OR NOT LLVM_VERSION_MINOR EQUAL 1)
    message(FATAL_ERROR
        "scalps supports LLVM and Clang 19.1.x; found ${LLVM_PACKAGE_VERSION}.")
endif()

find_path(SCALPS_CLANG_RESOURCE_DIRECTORY
    NAMES include/stddef.h
    HINTS ${LLVM_LIBRARY_DIRS}
    PATH_SUFFIXES clang/${LLVM_VERSION_MAJOR}
    NO_DEFAULT_PATH
)
if(NOT SCALPS_CLANG_RESOURCE_DIRECTORY)
    message(FATAL_ERROR
        "Clang ${LLVM_VERSION_MAJOR} builtin headers were not found below the LLVM library directories.")
endif()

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

find_package(PkgConfig REQUIRED)
pkg_check_modules(SCALPS_JSONCPP QUIET IMPORTED_TARGET jsoncpp=1.9.6)
if(NOT SCALPS_JSONCPP_FOUND)
    message(FATAL_ERROR
        "JsonCpp 1.9.6 development files were not found. Install jsoncpp-devel.")
endif()

add_library(scalps_clang INTERFACE)
target_include_directories(scalps_clang SYSTEM INTERFACE
    ${LLVM_INCLUDE_DIRS}
    ${CLANG_INCLUDE_DIRS}
)
target_link_libraries(scalps_clang INTERFACE clang-cpp LLVM)

add_library(scalps_sqlite INTERFACE)
target_link_libraries(scalps_sqlite INTERFACE SQLite::SQLite3)

add_library(scalps_core STATIC
    src/cli.cxx
    src/compilation_database.cxx
    src/context.cxx
    src/definition.cxx
    src/extraction.cxx
    src/indexing.cxx
    src/merge.cxx
    src/output_format.cxx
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
    PkgConfig::SCALPS_JSONCPP
    scalps_sqlite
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
install(
    FILES LICENSE README.md docs/context.md docs/machine-readable-output.md
    DESTINATION "${CMAKE_INSTALL_DOCDIR}"
    COMPONENT Runtime
)
install(
    FILES docs/fixtures/search-response-v1.json
    DESTINATION "${CMAKE_INSTALL_DOCDIR}/fixtures"
    COMPONENT Runtime
)

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
