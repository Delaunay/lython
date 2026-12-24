# Files: the file system, the file descriptors and the environment of the host as plain C++
# functions, usable without the VM (no dependency: the standard library and POSIX)
ADD_LIBRARY(libfiles STATIC
    files.h
    files.cpp
)
TARGET_INCLUDE_DIRECTORIES(libfiles PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
SET_PROPERTY(TARGET libfiles PROPERTY CXX_STANDARD ${LY_CXX_STANDARD})
