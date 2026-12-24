# Buffers: bytearray / memoryview / the buffer protocol as C++ classes, usable without the VM
# (no dependency: the standard library only)
ADD_LIBRARY(libbuffer STATIC
    buffer.h
    buffer.cpp
    bytes_ops.h
    bytes_ops.cpp
    bytearray.h
    bytearray.cpp
    memoryview.h
    memoryview.cpp
)
TARGET_INCLUDE_DIRECTORIES(libbuffer PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
SET_PROPERTY(TARGET libbuffer PROPERTY CXX_STANDARD ${LY_CXX_STANDARD})
