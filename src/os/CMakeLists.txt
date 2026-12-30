# os: the differences between the systems, one header per subject and one file per system
# (posix: linux, macOS and the WebAssembly of emscripten; windows), plus the code that is the
# same everywhere. The rest of lython includes the headers and never a system header.
#
#   intrinsics.h  the compiler differences (header only)
#   files.h       file descriptors, file system, errno names
#   env.h         environment variables
#   process.h     pid, executable path
#   terminal.h    isatty, terminal size
#   clock.h       CPU time, local time, time zone
#   stack.h       bounds of the thread's stack
ADD_LIBRARY(libos STATIC
    intrinsics.h
    files.h
    files.cpp
    env.h
    process.h
    terminal.h
    clock.h
    clock.cpp
    stack.h
)
IF(WIN32)
    SET(LY_OS_SYSTEM windows)
ELSE()
    SET(LY_OS_SYSTEM posix)
ENDIF()
FOREACH(subject files env process terminal clock stack)
    TARGET_SOURCES(libos PRIVATE ${subject}_${LY_OS_SYSTEM}.cpp)
ENDFOREACH()
TARGET_INCLUDE_DIRECTORIES(libos PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
SET_PROPERTY(TARGET libos PROPERTY CXX_STANDARD ${LY_CXX_STANDARD})
