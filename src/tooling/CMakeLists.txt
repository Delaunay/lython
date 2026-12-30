# The code query library (the modules of a program, their symbol table, their uses and their call
# graph), the substrate of `lython lsp` and of the MCP tools: on top of liblython (the parser,
# sema, the import library), without the VM and without the servers
ADD_LIBRARY(liblythontooling STATIC
    module.h
    module.cpp
    query.h
    query.cpp
)
TARGET_LINK_LIBRARIES(liblythontooling PUBLIC liblython)
TARGET_INCLUDE_DIRECTORIES(liblythontooling PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
SET_PROPERTY(TARGET liblythontooling PROPERTY CXX_STANDARD ${LY_CXX_STANDARD})