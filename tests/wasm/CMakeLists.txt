# Tests of the WebAssembly build (configured with emscripten only), run with node
#
#   wasm_rvm_programs_cli   every tests/rvm program run by lython-rvm.js (NODERAWFS)
#   wasm_deep_nesting       deep nesting is a RecursionError, not a JS stack overflow
#   wasm_api                the JS API of lython.js (api_test.mjs)
#   wasm_playground         the requests of the playground (playground_test.mjs)
#   wasm_api_jspi           the JS API of lython-jspi.js: the VM suspended while it waits
#   wasm_rvm_programs       the tests/rvm programs through the JS API of lython-jspi.js
#                           (run_rvm_programs.mjs), lython.js when node has no JSPI
#   wasm_playground_jspi    the requests of the playground with lython-jspi.js
#
# JSPI (WebAssembly.Suspending): node 25+, or node 22-24 with --experimental-wasm-jspi; without
# it the JSPI tests are not added (a warning, an error in CI: $CI is set)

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

# the flags node needs for JSPI (none, --experimental-wasm-jspi), LY_NODE_JSPI unset without JSPI
FOREACH(LY_FLAGS "" "--experimental-wasm-jspi")
    EXECUTE_PROCESS(
        COMMAND ${LY_NODE} ${LY_FLAGS} -e "process.exit(typeof WebAssembly.Suspending === 'function' ? 0 : 1)"
        RESULT_VARIABLE LY_JSPI_RESULT OUTPUT_QUIET ERROR_QUIET
    )
    IF(LY_JSPI_RESULT EQUAL 0)
        SET(LY_NODE_JSPI ${LY_NODE} ${LY_FLAGS})
        BREAK()
    ENDIF()
ENDFOREACH()
IF(NOT LY_NODE_JSPI AND "$ENV{CI}")
    MESSAGE(FATAL_ERROR "${LY_NODE} has no JSPI (WebAssembly.Suspending): CI tests lython-jspi.js")
ELSEIF(NOT LY_NODE_JSPI)
    MESSAGE(WARNING "${LY_NODE} has no JSPI (WebAssembly.Suspending): lython-jspi.js is not tested")
ENDIF()

# the JS API of lython.js (src/wasm/api.cpp)
ADD_TEST(
    NAME wasm_api
    COMMAND ${LY_NODE} ${CMAKE_CURRENT_SOURCE_DIR}/api_test.mjs $<TARGET_FILE:lython-web>
)


# the requests of the playground's worker (web/playground/core.js)
ADD_TEST(
    NAME wasm_playground
    COMMAND ${LY_NODE} ${CMAKE_CURRENT_SOURCE_DIR}/playground_test.mjs $<TARGET_FILE:lython-web> ${CMAKE_SOURCE_DIR}/web/playground
)

IF(LY_NODE_JSPI)
    # the JS API of lython-jspi.js: run() returns a Promise, the VM is suspended while it waits
    ADD_TEST(
        NAME wasm_api_jspi
        COMMAND ${LY_NODE_JSPI} ${CMAKE_CURRENT_SOURCE_DIR}/api_test.mjs $<TARGET_FILE:lython-web-jspi>
    )
    ADD_TEST(
        NAME wasm_playground_jspi
        COMMAND ${LY_NODE_JSPI} ${CMAKE_CURRENT_SOURCE_DIR}/playground_test.mjs $<TARGET_FILE:lython-web-jspi> ${CMAKE_SOURCE_DIR}/web/playground
    )
    SET(LY_PROGRAMS_NODE ${LY_NODE_JSPI})
    SET(LY_PROGRAMS_BUNDLE $<TARGET_FILE:lython-web-jspi>)
ELSE()
    SET(LY_PROGRAMS_NODE ${LY_NODE})
    SET(LY_PROGRAMS_BUNDLE $<TARGET_FILE:lython-web>)
ENDIF()

# the tests/rvm programs run through the JS API (in memory files, the playground's capabilities)
ADD_TEST(
    NAME wasm_rvm_programs
    COMMAND ${LY_PROGRAMS_NODE} ${CMAKE_CURRENT_SOURCE_DIR}/run_rvm_programs.mjs ${LY_PROGRAMS_BUNDLE} ${CMAKE_SOURCE_DIR}/tests/rvm
)
