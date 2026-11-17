cmake_minimum_required(VERSION 3.24)

project(parakit VERSION 0.5.0 LANGUAGES CXX)

option(PARAKIT_ENABLE_TBB "Enable the oneTBB execution backend" ON)
option(PARAKIT_BUILD_TESTS "Build the test suite" ON)
option(PARAKIT_BUILD_EXAMPLES "Build examples" ON)
option(PARAKIT_BUILD_BENCHMARKS "Build microbenchmarks" OFF)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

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
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_link_libraries(parakit PUBLIC Threads::Threads)
target_compile_features(parakit PUBLIC cxx_std_20)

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

install(TARGETS parakit
    EXPORT parakitTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/LICENSE
    DESTINATION ${CMAKE_INSTALL_DOCDIR}
)
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    FILES_MATCHING PATTERN "*.h"
)
install(EXPORT parakitTargets
    FILE parakitTargets.cmake
    NAMESPACE parakit::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/parakit
)

configure_package_config_file(
    cmake/parakitConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/parakitConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/parakit
)
write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/parakitConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)
install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/parakitConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/parakitConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/parakit
)
