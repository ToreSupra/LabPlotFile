# GoogleTest: use a system install if present, otherwise fetch a pinned copy.
find_package(GTest QUIET)

if(NOT GTest_FOUND)
    message(STATUS "System GoogleTest not found - fetching via FetchContent")
    include(FetchContent)
    FetchContent_Declare(
        googletest
        GIT_REPOSITORY https://github.com/google/googletest.git
        GIT_TAG        v1.15.2   # pin for reproducible builds
        GIT_SHALLOW    TRUE
    )
    # Don't let GoogleTest override the parent project's compiler/linker flags
    # (matters on MSVC/Windows).
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(googletest)
endif()

add_executable(labplot_writer_tests
    test_labplot_writer.cpp)

target_link_libraries(labplot_writer_tests PRIVATE
    labplot::writer
    GTest::gtest_main)

# Register every TEST() with CTest so `ctest` runs them individually.
include(GoogleTest)
gtest_discover_tests(labplot_writer_tests)
