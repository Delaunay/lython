# The language server protocol of `lython lsp` (the JSON-RPC transport is src/jsonrpc)
ADD_LIBRARY(liblython_lsp STATIC
    lsp.h
    positions.h
    positions.cpp
    documents.cpp
    hover.cpp
    navigation.cpp
    symbols.cpp
)
TARGET_LINK_LIBRARIES(liblython_lsp PUBLIC liblython liblythontooling)
TARGET_INCLUDE_DIRECTORIES(liblython_lsp PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
SET_PROPERTY(TARGET liblython_lsp PROPERTY CXX_STANDARD ${LY_CXX_STANDARD})