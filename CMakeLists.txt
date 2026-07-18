cmake_minimum_required(VERSION 3.20)

project(scalps VERSION 0.1.0 LANGUAGES CXX)

include(CTest)

add_executable(scalps
    src/main.cxx
)

target_compile_features(scalps PRIVATE cxx_std_17)

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
