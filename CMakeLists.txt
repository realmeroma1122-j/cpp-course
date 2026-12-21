cmake_minimum_required(VERSION 3.16)
project(lablog_project LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

add_library(lablog
    src/checksum.cpp
    src/journal.cpp
    src/logger.cpp
)
target_include_directories(lablog PUBLIC include)
target_compile_options(lablog PRIVATE -Wall -Wextra -Wpedantic)

if(ENABLE_SANITIZERS)
    target_compile_options(lablog PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer -g)
    target_link_options(lablog PUBLIC -fsanitize=address,undefined)
endif()

enable_testing()
add_executable(unit_tests
    tests/test_main.cpp
    tests/test_checksum.cpp
    tests/test_journal.cpp
    tests/test_logger.cpp
)
target_link_libraries(unit_tests PRIVATE lablog)
target_include_directories(unit_tests PRIVATE third_party/doctest)
add_test(NAME unit_tests COMMAND unit_tests)
