cmake_minimum_required(VERSION 3.25)

project(smolio)

# Options
set(SMOLIO_CXX_STD "cxx_std_23")
set(SMOLIO_CXX_STD "${SMOLIO_CXX_STD}" CACHE STRING "C++ standard")

set(SMOLIO_COMP_OPTS -Wall -Wextra -pedantic -Werror)
set(SMOLIO_COMP_OPTS "${SMOLIO_COMP_OPTS}" CACHE STRING "C++ build options")

option(SMOLIO_BUILD_TESTS "Build unit tests" ON)
#option(SMOLIO_BUILD_EXAMPLES "Build usage examples" ON)

# Dependencies
find_package(Boost CONFIG COMPONENTS headers program_options REQUIRED)
find_package(Threads REQUIRED)
find_package(yaml-cpp REQUIRED)

if (SMOLIO_BUILD_TESTS)
    message(STATUS "Configuring unit-tests...")
    find_package(GTest REQUIRED)
endif()

# Additional options
add_compile_options("-fmacro-prefix-map=${CMAKE_SOURCE_DIR}/=") # For shorter __FILE__

# The core library
add_subdirectory(library)

# Examples
# if(SMOLIO_BUILD_EXAMPLES)
#     message(STATUS "Configuring examples...")
#     add_subdirectory(examples)
# endif()