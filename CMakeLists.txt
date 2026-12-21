cmake_minimum_required(VERSION 3.16)
project(wavebench_project LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(ENABLE_SANITIZERS "Enable ASan and UBSan" OFF)
option(ENABLE_TSAN "Enable ThreadSanitizer" OFF)

find_package(Threads REQUIRED)

add_library(wavebench
    src/scheme.cpp
    src/bench.cpp
)
target_include_directories(wavebench PUBLIC include)
target_compile_options(wavebench PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(wavebench PUBLIC Threads::Threads)

if(ENABLE_SANITIZERS)
    target_compile_options(wavebench PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer -g)
    target_link_options(wavebench PUBLIC -fsanitize=address,undefined)
endif()

if(ENABLE_TSAN)
    target_compile_options(wavebench PUBLIC -fsanitize=thread -fno-omit-frame-pointer -g)
    target_link_options(wavebench PUBLIC -fsanitize=thread)
endif()

enable_testing()
add_executable(unit_tests
    tests/test_main.cpp
    tests/test_scheme.cpp
    tests/test_bench.cpp
)
target_link_libraries(unit_tests PRIVATE wavebench)
target_include_directories(unit_tests PRIVATE third_party/doctest)
add_test(NAME unit_tests COMMAND unit_tests)
