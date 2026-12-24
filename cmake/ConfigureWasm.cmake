# Dependencies of the emscripten (WebAssembly) build, see scripts/build_wasm.sh
#
# Only fmt is needed by the compiler + register VM; it is taken from (in order)
#   1. find_package(fmt) (a conan emscripten profile, conan/emscripten)
#   2. the git submodule dependencies/fmt
#   3. FetchContent of the fmt release (-DLY_FETCH_FMT=OFF disables it for offline builds)
#
# mimalloc is replaced by the emscripten allocator (WITH_VALGRIND, see utilities/allocator.cpp),
# libuv is not used (WITH_LIBUV=0: asyncio runs on the portable loop, src/rvm/loop.h), the CLI
# (argparse), the GUI (tide) and the unit tests (Catch2) are not built.

SET(LY_FMT_VERSION "10.2.1")
OPTION(LY_FETCH_FMT "Download fmt when it is not found" ON)

FIND_PACKAGE(fmt QUIET)

IF(NOT TARGET fmt::fmt AND EXISTS "${CMAKE_SOURCE_DIR}/dependencies/fmt/CMakeLists.txt")
    SET(FMT_INSTALL OFF CACHE BOOL "" FORCE)
    SET(FMT_TEST OFF CACHE BOOL "" FORCE)
    SET(FMT_DOC OFF CACHE BOOL "" FORCE)
    ADD_SUBDIRECTORY("${CMAKE_SOURCE_DIR}/dependencies/fmt" "${CMAKE_BINARY_DIR}/fmt" EXCLUDE_FROM_ALL)
    MESSAGE(STATUS "fmt: dependencies/fmt")
ENDIF()

IF(NOT TARGET fmt::fmt AND LY_FETCH_FMT)
    INCLUDE(FetchContent)
    SET(FMT_INSTALL OFF CACHE BOOL "" FORCE)
    SET(FMT_TEST OFF CACHE BOOL "" FORCE)
    SET(FMT_DOC OFF CACHE BOOL "" FORCE)
    FETCHCONTENT_DECLARE(
        fmt
        URL https://github.com/fmtlib/fmt/archive/refs/tags/${LY_FMT_VERSION}.tar.gz
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FETCHCONTENT_MAKEAVAILABLE(fmt)
    MESSAGE(STATUS "fmt: FetchContent ${LY_FMT_VERSION}")
ENDIF()

IF(NOT TARGET fmt::fmt)
    MESSAGE(FATAL_ERROR "fmt not found")
ENDIF()

# emscripten's own allocator, no mimalloc
SET(WITH_VALGRIND 1)
SET(WITH_LIBUV 0)
