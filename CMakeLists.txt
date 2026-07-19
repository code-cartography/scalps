cmake_minimum_required(VERSION 3.20)

# LLVM's CMake package runs C checks while configuring Clang dependencies.
project(scalps VERSION 0.1.0 LANGUAGES C CXX)

include(CTest)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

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
    src/definition.cxx
    src/extraction.cxx
    src/indexing.cxx
    src/merge.cxx
    src/search.cxx
    src/storage.cxx
    src/text_analysis.cxx
)
target_compile_features(scalps_core PUBLIC cxx_std_17)
target_include_directories(scalps_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_compile_definitions(scalps_core PRIVATE
    SCALPS_CLANG_RESOURCE_DIRECTORY="${SCALPS_CLANG_RESOURCE_DIRECTORY}"
)
target_link_libraries(scalps_core PRIVATE
    scalps_clang
    scalps_sqlite
)

add_executable(scalps
    src/main.cxx
)
target_link_libraries(scalps PRIVATE scalps_core)

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
