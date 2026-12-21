cmake_minimum_required(VERSION 3.16)
project(cpp_course LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

add_library(jilog
    src/node.cpp
    src/reader.cpp
    src/writer.cpp
)
target_include_directories(jilog PUBLIC include)
target_compile_options(jilog PRIVATE -Wall -Wextra -Wpedantic)

if(ENABLE_SANITIZERS)
    target_compile_options(jilog PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer -g)
    target_link_options(jilog PUBLIC -fsanitize=address,undefined)
endif()

enable_testing()
add_executable(unit_tests
    tests/test_main.cpp
    tests/test_node.cpp
    tests/test_reader_writer.cpp
    tests/test_spec_and_fuzz.cpp
)
target_link_libraries(unit_tests PRIVATE jilog)
target_include_directories(unit_tests PRIVATE third_party/doctest)
add_test(NAME unit_tests COMMAND unit_tests)
