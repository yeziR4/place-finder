cmake_minimum_required(VERSION 3.14)
project(PlaceFinderPlugin LANGUAGES CXX)

if(DEFINED ENV{LOGOS_MODULE_BUILDER_ROOT})
    include($ENV{LOGOS_MODULE_BUILDER_ROOT}/cmake/LogosModule.cmake)
else()
    message(FATAL_ERROR "LogosModule.cmake not found. Set LOGOS_MODULE_BUILDER_ROOT.")
endif()

# The module name comes from metadata.json so it is written in one place.
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/metadata.json" METADATA_JSON)
string(JSON MODULE_NAME GET ${METADATA_JSON} name)

logos_module(
    NAME ${MODULE_NAME}
    REP_FILE src/place_finder.rep
    SOURCES
        src/place_finder_backend.h
        src/place_finder_backend.cpp
        core/pbf_places.h
        core/pbf_places.cpp
    INCLUDE_DIRS
        src
        core
)
