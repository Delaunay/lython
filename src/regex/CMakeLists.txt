# Regular expressions: python's re engine (parser, compiler, backtracking matcher) usable without
# the VM (no dependency: the standard library only)
ADD_LIBRARY(libregex STATIC
    regex.h
    internal.h
    parser.cpp
    compiler.cpp
    matcher.cpp
    regex.cpp
)
TARGET_INCLUDE_DIRECTORIES(libregex PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
SET_PROPERTY(TARGET libregex PROPERTY CXX_STANDARD ${LY_CXX_STANDARD})
