# libuv: the event loop backend of the asyncio module of the register VM (src/rvm/uvloop.cpp,
# see src/rvm/loop.h)
#
# Looked up in order:
#   1. conan (conanfile.txt, CMakeDeps: find_package(libuv), libuv::uv_a / libuv::uv)
#   2. the git submodule dependencies/libuv
#   3. the system library (pkg-config libuv)
#   4. FetchContent of the libuv release (needs the network once, then the build dir has it;
#      -DLY_FETCH_LIBUV=OFF disables it for offline builds)
#
# Defines the target `ly_libuv` and WITH_LIBUV (0 when libuv is not available: asyncio runs on
# the portable backend, timers only)

SET(LY_LIBUV_VERSION "v1.48.0")
OPTION(LY_FETCH_LIBUV "Download libuv when it is not found" ON)
SET(WITH_LIBUV 0)

IF(BUILD_WEBASSEMBLY)
    RETURN()
ENDIF()

ADD_LIBRARY(ly_libuv INTERFACE)

FIND_PACKAGE(libuv QUIET)
IF(TARGET libuv::uv_a)
    TARGET_LINK_LIBRARIES(ly_libuv INTERFACE libuv::uv_a)
    SET(WITH_LIBUV 1)
    MESSAGE(STATUS "libuv: conan (libuv::uv_a)")
ELSEIF(TARGET libuv::uv)
    TARGET_LINK_LIBRARIES(ly_libuv INTERFACE libuv::uv)
    SET(WITH_LIBUV 1)
    MESSAGE(STATUS "libuv: conan (libuv::uv)")
ENDIF()

IF(NOT WITH_LIBUV AND EXISTS "${CMAKE_SOURCE_DIR}/dependencies/libuv/CMakeLists.txt")
    SET(LIBUV_BUILD_SHARED OFF CACHE BOOL "" FORCE)
    SET(LIBUV_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    SET(LIBUV_BUILD_BENCH OFF CACHE BOOL "" FORCE)
    ADD_SUBDIRECTORY("${CMAKE_SOURCE_DIR}/dependencies/libuv" "${CMAKE_BINARY_DIR}/libuv" EXCLUDE_FROM_ALL)
    TARGET_LINK_LIBRARIES(ly_libuv INTERFACE uv_a)
    SET(WITH_LIBUV 1)
    MESSAGE(STATUS "libuv: dependencies/libuv")
ENDIF()

IF(NOT WITH_LIBUV)
    FIND_PACKAGE(PkgConfig QUIET)
    IF(PKG_CONFIG_FOUND)
        PKG_CHECK_MODULES(LIBUV QUIET IMPORTED_TARGET libuv)
        IF(LIBUV_FOUND)
            TARGET_LINK_LIBRARIES(ly_libuv INTERFACE PkgConfig::LIBUV)
            SET(WITH_LIBUV 1)
            MESSAGE(STATUS "libuv: system (pkg-config)")
        ENDIF()
    ENDIF()
ENDIF()

IF(NOT WITH_LIBUV AND LY_FETCH_LIBUV)
    INCLUDE(FetchContent)
    SET(LIBUV_BUILD_SHARED OFF CACHE BOOL "" FORCE)
    SET(LIBUV_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    SET(LIBUV_BUILD_BENCH OFF CACHE BOOL "" FORCE)
    FETCHCONTENT_DECLARE(
        libuv
        URL https://github.com/libuv/libuv/archive/refs/tags/${LY_LIBUV_VERSION}.tar.gz
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FETCHCONTENT_MAKEAVAILABLE(libuv)
    IF(TARGET uv_a)
        TARGET_LINK_LIBRARIES(ly_libuv INTERFACE uv_a)
        SET(WITH_LIBUV 1)
        MESSAGE(STATUS "libuv: FetchContent ${LY_LIBUV_VERSION}")
    ENDIF()
ENDIF()

IF(NOT WITH_LIBUV)
    MESSAGE(WARNING "libuv not found: asyncio of the register VM runs on the portable event loop (timers only)")
ENDIF()
