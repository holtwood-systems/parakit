cmake_minimum_required(VERSION 3.24)

project(parakit VERSION 0.1.0 LANGUAGES CXX)

option(PARAKIT_ENABLE_TBB "Enable the oneTBB execution backend" ON)
option(PARAKIT_BUILD_TESTS "Build the test suite" ON)
option(PARAKIT_BUILD_EXAMPLES "Build examples" ON)
option(PARAKIT_BUILD_BENCHMARKS "Build microbenchmarks" OFF)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Threads REQUIRED)

add_library(parakit
    src/backend_sequential.cpp
    src/executor.cpp
)

target_include_directories(parakit PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_link_libraries(parakit PUBLIC Threads::Threads)

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(parakit PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion
    )
elseif(MSVC)
    target_compile_options(parakit PRIVATE /W4)
endif()

set(PARAKIT_HAS_TBB OFF)
if(PARAKIT_ENABLE_TBB)
    find_package(TBB QUIET)
    if(TBB_FOUND)
        target_sources(parakit PRIVATE src/backend_tbb.cpp)
        target_link_libraries(parakit PUBLIC TBB::tbb)
        target_compile_definitions(parakit PUBLIC PARAKIT_HAS_TBB=1)
        set(PARAKIT_HAS_TBB ON)
        message(STATUS "parakit: oneTBB backend enabled")
    else()
        message(WARNING "parakit: TBB not found; only the Sequential backend is available")
    endif()
endif()

if(PARAKIT_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

if(PARAKIT_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()

if(PARAKIT_BUILD_BENCHMARKS)
    add_subdirectory(benchmarks)
endif()
