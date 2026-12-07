cmake_minimum_required(VERSION 3.10)
project(SteinerForestSolver)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED True)

find_package(OpenMP)

set(SOURCES
    "main.cpp"

    "tests/graph.cpp"
    "tests/graphMetrics.cpp"
    "tests/graphIO.cpp"
    "tests/biddijkstra.cpp"
    "tests/dsu.cpp"
)

add_executable(steiner_forest ${SOURCES})

target_include_directories(steiner_forest PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/utils
)

if(OpenMP_CXX_FOUND)
    target_link_libraries(steiner_forest PRIVATE OpenMP::OpenMP_CXX)
endif()

if(MSVC)
    target_compile_options(steiner_forest PRIVATE /W4)
else()
    target_compile_options(steiner_forest PRIVATE -Wall -Wextra -pedantic)
endif()
