cmake_minimum_required(VERSION 3.10)
project(PredictiveOS CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Wall -Wextra")

find_package(Threads REQUIRED)

include_directories(src/common third_party)

file(GLOB_RECURSE SOURCES src/*.cpp)
add_executable(predictive_os ${SOURCES})
target_link_libraries(predictive_os Threads::Threads)