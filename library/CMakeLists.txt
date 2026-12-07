# Collect source files
file(GLOB_RECURSE SMOLIO_SRCS
     LIST_DIRECTORIES FALSE
     "${CMAKE_CURRENT_SOURCE_DIR}/sources/*.cpp")
list(FILTER SMOLIO_SRCS EXCLUDE REGEX "_test.cpp$")

# Add library
add_library(smolio ${SMOLIO_SRCS})
target_link_libraries(smolio
    "${CMAKE_THREAD_LIBS_INIT}"
    Boost::headers
    Boost::program_options
    yaml-cpp::yaml-cpp
)

target_compile_features(smolio PUBLIC ${SMOLIO_CXX_STD})

target_include_directories(smolio PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/sources"
)

target_compile_options(smolio PRIVATE ${SMOLIO_COMP_OPTS})

# Add unit tests
if (GTest_FOUND AND SMOLIO_BUILD_TESTS)
    file(GLOB_RECURSE SMOLIO_TESTS
         LIST_DIRECTORIES FALSE
         "${CMAKE_CURRENT_SOURCE_DIR}/sources/*_test.cpp")

    include(GoogleTest)

    add_executable(smolio-tests ${SMOLIO_TESTS})
    target_compile_features(smolio-tests PUBLIC "${SMOLIO_CXX_STD}")
    target_link_libraries(smolio-tests smolio GTest::gtest GTest::gtest_main)
    target_include_directories(smolio-tests PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/sources")
    target_compile_options(smolio-tests PRIVATE ${SMOLIO_COMP_OPTS})
    gtest_add_tests(TARGET smolio-tests)
endif()