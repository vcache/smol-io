macro(smolio_print_plugin_status pkg)
    string(TOLOWER "${pkg}" pkg_lower)
    if(${pkg}_FOUND)
        message(STATUS "SMOLIO: ${pkg_lower} plugin is enabled")
    else()
        message(STATUS "SMOLIO: ${pkg_lower} plugin is disabled")
    endif()
endmacro()

smolio_print_plugin_status(c-ares)
#smolio_print_plugin_status(CURL)

# Collect source files
file(GLOB_RECURSE SMOLIO_SRCS
     LIST_DIRECTORIES FALSE
     "${CMAKE_CURRENT_SOURCE_DIR}/sources/*.cpp")
list(FILTER SMOLIO_SRCS EXCLUDE REGEX "_test.cpp$")

if (NOT c-ares_FOUND)
    list(FILTER SMOLIO_SRCS EXCLUDE REGEX "plugins/c-ares")
endif()

# if (NOT CURL_FOUND)
#     list(FILTER SMOLIO_SRCS EXCLUDE REGEX "plugins/curl")
# endif()

# Add library
add_library(smolio ${SMOLIO_SRCS})
target_link_libraries(smolio PUBLIC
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

# Configure plugins
if (c-ares_FOUND)
    target_link_libraries(smolio PUBLIC c-ares::cares)
    target_compile_definitions(smolio PUBLIC SMOLIO_HAS_CARES=1)
endif()

# if (CURL_FOUND)
#     target_link_libraries(smolio PUBLIC CURL::libcurl)
#     target_compile_definitions(smolio PUBLIC SMOLIO_HAS_CURL=1)
# endif()

# Add unit tests
if (GTest_FOUND AND SMOLIO_BUILD_TESTS)
    file(GLOB_RECURSE SMOLIO_TESTS
         LIST_DIRECTORIES FALSE
         "${CMAKE_CURRENT_SOURCE_DIR}/sources/*_test.cpp")

    if (NOT c-ares_FOUND)
        list(FILTER SMOLIO_TESTS EXCLUDE REGEX "plugins/c-ares")
    endif()

    # if (NOT CURL_FOUND)
    #     list(FILTER SMOLIO_TESTS EXCLUDE REGEX "plugins/curl")
    # endif()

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
