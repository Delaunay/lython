# JSON: python's json encoder / scanner as C++ functions and a C++ document, usable without the
# VM (no dependency: the standard library only)
ADD_LIBRARY(libjson STATIC
    json.h
    parser.h
    json.cpp
)
TARGET_INCLUDE_DIRECTORIES(libjson PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
SET_PROPERTY(TARGET libjson PROPERTY CXX_STANDARD ${LY_CXX_STANDARD})
