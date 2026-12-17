# Collect source files
file(GLOB_RECURSE SMOLIO_SRCS
     LIST_DIRECTORIES FALSE
     "${CMAKE_CURRENT_SOURCE_DIR}/sources/*.cpp")
list(FILTER SMOLIO_SRCS EXCLUDE REGEX "_test.cpp$")

# C-ares tweaking
if (CARES_FOUND)
    set(SMOLIO_HAS_CARES "SMOLIO_HAS_CARES=1")
else()
    set(SMOLIO_HAS_CARES "")
    set(CARES_LIBRARIES "")
    set(CARES_INCLUDE_DIRS "")
    list(FILTER SMOLIO_SRCS EXCLUDE REGEX "plugins/c-ares")
endif()

# Add library
add_library(smolio ${SMOLIO_SRCS})
target_link_libraries(smolio PUBLIC
    "${CMAKE_THREAD_LIBS_INIT}"
    Boost::headers
    Boost::program_options
    yaml-cpp::yaml-cpp
    ${CARES_LIBRARIES}
)
target_compile_features(smolio PUBLIC ${SMOLIO_CXX_STD})
target_include_directories(smolio PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    ${CARES_INCLUDE_DIRS}
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/sources"
)
target_compile_options(smolio PRIVATE ${SMOLIO_COMP_OPTS})
target_compile_definitions(smolio PUBLIC ${SMOLIO_HAS_CARES})

# Add unit tests
if (GTest_FOUND AND SMOLIO_BUILD_TESTS)
    file(GLOB_RECURSE SMOLIO_TESTS
         LIST_DIRECTORIES FALSE
         "${CMAKE_CURRENT_SOURCE_DIR}/sources/*_test.cpp")

    if (NOT CARES_FOUND)
        list(FILTER SMOLIO_TESTS EXCLUDE REGEX "plugins/c-ares")
    endif()

    include(GoogleTest)

    add_executable(smolio-tests ${SMOLIO_TESTS})
    target_compile_features(smolio-tests PUBLIC "${SMOLIO_CXX_STD}")
    target_link_libraries(smolio-tests PRIVATE
        "$<LINK_LIBRARY:WHOLE_ARCHIVE,smolio>"  # to support SMOLIO_REGISTER_PLUGIN with .a
        GTest::gtest GTest::gtest_main)
    target_include_directories(smolio-tests PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/sources")
    target_compile_options(smolio-tests PRIVATE ${SMOLIO_COMP_OPTS})
    gtest_add_tests(TARGET smolio-tests)
endif()
