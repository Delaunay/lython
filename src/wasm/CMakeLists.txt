# WebAssembly targets (emscripten), see scripts/build_wasm.sh
#
#   lython-rvm.js   the register VM as a node program (NODERAWFS: the host's disk), runs files
#                   like `lython rvm --file` (tests/wasm)
#   lython.js       the ES module of the playground (embind API of api.cpp)

# the C stack of the program (emscripten's default is 64KB): the recursive passes of the
# compiler check what is left (utilities/recursion.cpp) and keep a margin of 512KB
SET(LY_WASM_STACK_SIZE 8388608)

SET(LY_WASM_LINK_OPTIONS
    -fwasm-exceptions
    -sALLOW_MEMORY_GROWTH=1
    -sSTACK_SIZE=${LY_WASM_STACK_SIZE}
)

ADD_EXECUTABLE(lython-rvm rvm_main.cpp)
TARGET_LINK_LIBRARIES(lython-rvm liblython liblogging ${LIBRARIES})
# --profiling-funcs: function names in the stack traces of node
TARGET_LINK_OPTIONS(lython-rvm PRIVATE ${LY_WASM_LINK_OPTIONS} -sNODERAWFS=1 -sENVIRONMENT=node -sEXIT_RUNTIME=1 --profiling-funcs)

# lython.js + lython.wasm: the ES module of the playground (web/playground), see api.cpp
ADD_EXECUTABLE(lython-web api.cpp)
SET_TARGET_PROPERTIES(lython-web PROPERTIES OUTPUT_NAME lython SUFFIX ".js")
TARGET_LINK_LIBRARIES(lython-web liblython liblogging ${LIBRARIES} embind)
TARGET_LINK_OPTIONS(lython-web PRIVATE
    ${LY_WASM_LINK_OPTIONS}
    -sMODULARIZE=1
    -sEXPORT_ES6=1
    -sEXPORT_NAME=createLython
    -sENVIRONMENT=web,worker,node
    -sFILESYSTEM=1
)

