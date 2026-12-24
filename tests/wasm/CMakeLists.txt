# Tests of the WebAssembly build (configured with emscripten only), run with node
#
#   wasm_rvm_programs_cli   every tests/rvm program run by lython-rvm.js (NODERAWFS)
#   wasm_deep_nesting       deep nesting is a RecursionError, not a JS stack overflow

SET(LY_NODE ${CMAKE_CROSSCOMPILING_EMULATOR})
IF(NOT LY_NODE)
    FIND_PROGRAM(LY_NODE node REQUIRED)
ENDIF()

ADD_TEST(
    NAME wasm_rvm_programs_cli
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/run_rvm_cli.sh ${LY_NODE} $<TARGET_FILE:lython-rvm> ${CMAKE_SOURCE_DIR}/tests/rvm
)

ADD_TEST(
    NAME wasm_deep_nesting
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/deep_nesting.sh ${LY_NODE} $<TARGET_FILE:lython-rvm>
)

