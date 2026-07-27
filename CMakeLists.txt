cmake_minimum_required(VERSION 3.14)

project(labplot_writer
        VERSION 1.0.0
        DESCRIPTION "C++ writer for LabPlot (.lml) project files"
        LANGUAGES CXX)

# ---- options -------------------------------------------------------------
option(LABPLOT_WRITER_BUILD_TESTS "Build the GoogleTest suite" ON)
option(LABPLOT_WRITER_USE_ZLIB    "Compress output as gzip (standard .lml)" ON)

# Only touch global defaults when we are the top-level project, so this stays
# well-behaved when pulled in via add_subdirectory()/FetchContent.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
    if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
        set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
    endif()
endif()

# ---- static library ------------------------------------------------------
add_library(labplot_writer STATIC
    src/labplot_writer.cpp)

# Namespaced alias so consumers can write labplot::writer whether they
# add_subdirectory() us or find_package() an installed copy.
add_library(labplot::writer ALIAS labplot_writer)

target_include_directories(labplot_writer PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)

target_compile_features(labplot_writer PUBLIC cxx_std_17)

if(LABPLOT_WRITER_USE_ZLIB)
    find_package(ZLIB REQUIRED)
    target_link_libraries(labplot_writer PUBLIC ZLIB::ZLIB)
else()
    # No zlib: library emits uncompressed XML and the header drops the include.
    target_compile_definitions(labplot_writer PUBLIC LABPLOT_NO_ZLIB)
endif()

# ---- install rules (optional, handy for downstream find_package) ---------
include(GNUInstallDirs)
install(TARGETS labplot_writer
        EXPORT  labplot_writerTargets
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(FILES include/labplot_writer.h
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

# ---- tests ---------------------------------------------------------------
if(LABPLOT_WRITER_BUILD_TESTS AND CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    enable_testing()
    add_subdirectory(tests)
endif()
