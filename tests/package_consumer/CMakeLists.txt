cmake_minimum_required(VERSION 3.24)
project(parakit_package_consumer LANGUAGES CXX)

find_package(parakit CONFIG REQUIRED)

add_executable(parakit_package_consumer main.cpp)
target_link_libraries(parakit_package_consumer PRIVATE parakit::parakit)
