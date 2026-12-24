# WebAssembly targets (emscripten), see scripts/build_wasm.sh
#
#   lython-rvm.js   the register VM as a node program (NODERAWFS: the host's disk), runs files
#                   like `lython rvm --file` (tests/wasm)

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

