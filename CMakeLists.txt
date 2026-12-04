cmake_minimum_required(VERSION 3.10)
project(SteinerForestSolver)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED True) 

set(SOURCES
    "main.cpp"

    "tests/graph.cpp"
)

add_executable(steiner_forest ${SOURCES})

target_include_directories(steiner_forest PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/utils
)

if(MSVC)
    target_compile_options(steiner_forest PRIVATE /W4)
else()
    target_compile_options(steiner_forest PRIVATE -Wall -Wextra -pedantic)
    endif()
