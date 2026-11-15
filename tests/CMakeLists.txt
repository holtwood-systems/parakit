include(FetchContent)

find_package(GTest QUIET)
if(NOT GTest_FOUND)
    FetchContent_Declare(
        googletest
        URL https://github.com/google/googletest/archive/refs/tags/v1.17.0.tar.gz
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(googletest)
endif()

add_executable(parakit_tests
    test_bounded_queue.cpp
    test_credit_window.cpp
    test_executor.cpp
    test_pipeline.cpp
    test_stage_pipeline.cpp
)

target_link_libraries(parakit_tests PRIVATE parakit GTest::gtest_main)

if(PARAKIT_HAS_TBB)
    target_compile_definitions(parakit_tests PRIVATE PARAKIT_HAS_TBB=1)
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(parakit_tests PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion
    )
elseif(MSVC)
    target_compile_options(parakit_tests PRIVATE /W4)
endif()

include(GoogleTest)
gtest_discover_tests(parakit_tests)
