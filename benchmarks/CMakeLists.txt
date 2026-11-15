add_executable(parakit_pipeline_benchmark pipeline_benchmark.cpp)
target_link_libraries(parakit_pipeline_benchmark PRIVATE parakit)

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(parakit_pipeline_benchmark PRIVATE -O3 -Wall -Wextra -Wpedantic)
endif()

add_executable(parakit_read_batch_benchmark read_batch_benchmark.cpp)
target_link_libraries(parakit_read_batch_benchmark PRIVATE parakit)

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(parakit_read_batch_benchmark PRIVATE -O3 -Wall -Wextra -Wpedantic)
endif()

add_executable(parakit_stage_pipeline_benchmark stage_pipeline_benchmark.cpp)
target_link_libraries(parakit_stage_pipeline_benchmark PRIVATE parakit)

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(parakit_stage_pipeline_benchmark PRIVATE -O3 -Wall -Wextra -Wpedantic)
endif()
