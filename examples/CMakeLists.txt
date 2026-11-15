add_executable(parakit_pipeline_example pipeline_example.cpp)
target_link_libraries(parakit_pipeline_example PRIVATE parakit)

add_executable(parakit_parallel_for_example parallel_for_example.cpp)
target_link_libraries(parakit_parallel_for_example PRIVATE parakit)

add_executable(parakit_stage_pipeline_example stage_pipeline_example.cpp)
target_link_libraries(parakit_stage_pipeline_example PRIVATE parakit)

add_executable(parakit_parallel_reduce_example parallel_reduce_example.cpp)
target_link_libraries(parakit_parallel_reduce_example PRIVATE parakit)

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(parakit_pipeline_example PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(parakit_parallel_for_example PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(parakit_stage_pipeline_example PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(parakit_parallel_reduce_example PRIVATE -Wall -Wextra -Wpedantic)
endif()
