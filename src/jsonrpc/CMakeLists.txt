# JSON-RPC 2.0 over stdio (the transport of `lython lsp` and `lython mcp`): the messages, the two
# framings (LSP headers, newline delimited JSON) and the dispatcher, without the VM and without
# the logging system (the standard library and libjson only)
ADD_LIBRARY(libjsonrpc STATIC
    jsonrpc.h
    jsonrpc.cpp
)
TARGET_LINK_LIBRARIES(libjsonrpc PUBLIC libjson libos)
TARGET_INCLUDE_DIRECTORIES(libjsonrpc PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
SET_PROPERTY(TARGET libjsonrpc PROPERTY CXX_STANDARD ${LY_CXX_STANDARD})