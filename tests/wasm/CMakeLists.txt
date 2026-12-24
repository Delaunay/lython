# Tests of the WebAssembly build (configured with emscripten only), run with node
#
#   wasm_rvm_programs_cli   every tests/rvm program run by lython-rvm.js (NODERAWFS)
#   wasm_deep_nesting       deep nesting is a RecursionError, not a JS stack overflow
#   wasm_api                the JS API of lython.js (api_test.mjs)
#   wasm_rvm_programs       the tests/rvm programs through the JS API (run_rvm_programs.mjs)
#   wasm_playground         the requests of the playground (playground_test.mjs)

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

# the JS API of lython.js (src/wasm/api.cpp)
ADD_TEST(
    NAME wasm_api
    COMMAND ${LY_NODE} ${CMAKE_CURRENT_SOURCE_DIR}/api_test.mjs $<TARGET_FILE:lython-web>
)

# the tests/rvm programs run through the JS API (in memory files, the playground's capabilities)
ADD_TEST(
    NAME wasm_rvm_programs
    COMMAND ${LY_NODE} ${CMAKE_CURRENT_SOURCE_DIR}/run_rvm_programs.mjs $<TARGET_FILE:lython-web> ${CMAKE_SOURCE_DIR}/tests/rvm
)

# the requests of the playground's worker (web/playground/core.js)
ADD_TEST(
    NAME wasm_playground
    COMMAND ${LY_NODE} ${CMAKE_CURRENT_SOURCE_DIR}/playground_test.mjs $<TARGET_FILE:lython-web> ${CMAKE_SOURCE_DIR}/web/playground
)
