# WebAssembly targets (emscripten), see scripts/build_wasm.sh
#
#   lython-rvm.js   the register VM as a node program (NODERAWFS: the host's disk), runs files
#                   like `lython rvm --file` (tests/wasm)
#   lython.js       the ES module of the playground (embind API of api.cpp), the waits block
#   lython-jspi.js  the same API, Session.run returns a Promise: the VM is suspended while the
#                   program waits (JSPI), the playground uses it when the browser has JSPI
#   <build>/playground  web/playground with lython.js / lython.wasm: a static site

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
SET(LY_WASM_WEB_OPTIONS
    ${LY_WASM_LINK_OPTIONS}
    -sMODULARIZE=1
    -sEXPORT_ES6=1
    -sEXPORT_NAME=createLython
    -sENVIRONMENT=web,worker,node
    -sFILESYSTEM=1
)
# src/wasm/js.py (the python side of the js module) embedded into the bundle
ADD_CUSTOM_COMMAND(
    OUTPUT js_module.cpp
    COMMAND Python::Interpreter
    ARGS ${CMAKE_SOURCE_DIR}/scripts/embed_python.py symbol js_module.cpp
         lython::wasm::js_module_source ${CMAKE_CURRENT_SOURCE_DIR}/js.py
    DEPENDS ${CMAKE_SOURCE_DIR}/scripts/embed_python.py ${CMAKE_CURRENT_SOURCE_DIR}/js.py
)

ADD_EXECUTABLE(lython-web api.cpp js_module.cpp)
SET_TARGET_PROPERTIES(lython-web PROPERTIES OUTPUT_NAME lython SUFFIX ".js")
TARGET_LINK_LIBRARIES(lython-web liblython liblogging ${LIBRARIES} embind)
TARGET_LINK_OPTIONS(lython-web PRIVATE ${LY_WASM_WEB_OPTIONS})

# lython-jspi.js + lython-jspi.wasm: the same objects, api.cpp with LY_WASM_JSPI, linked with
# JSPI (no instrumentation of the code, unlike Asyncify, which does not support the wasm
# exceptions of the VM)
ADD_EXECUTABLE(lython-web-jspi api.cpp js_module.cpp)
SET_TARGET_PROPERTIES(lython-web-jspi PROPERTIES OUTPUT_NAME lython-jspi SUFFIX ".js")
TARGET_COMPILE_DEFINITIONS(lython-web-jspi PRIVATE LY_WASM_JSPI=1)
TARGET_LINK_LIBRARIES(lython-web-jspi liblython liblogging ${LIBRARIES} embind)
TARGET_LINK_OPTIONS(lython-web-jspi PRIVATE ${LY_WASM_WEB_OPTIONS} -sJSPI=1 -Wno-experimental)

# <build>/playground: the page of web/playground with the bundle, a static site
#   python3 -m http.server -d <build>/playground
SET(LY_PLAYGROUND_DIR ${CMAKE_BINARY_DIR}/playground)
FILE(GLOB LY_PLAYGROUND_FILES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/web/playground/*)
ADD_CUSTOM_TARGET(lython-playground ALL
    COMMAND ${CMAKE_COMMAND} -E make_directory ${LY_PLAYGROUND_DIR}
    COMMAND ${CMAKE_COMMAND} -E copy ${LY_PLAYGROUND_FILES} ${LY_PLAYGROUND_DIR}
    COMMAND ${CMAKE_COMMAND} -E copy
        $<TARGET_FILE:lython-web> $<TARGET_FILE_DIR:lython-web>/lython.wasm
        $<TARGET_FILE:lython-web-jspi> $<TARGET_FILE_DIR:lython-web-jspi>/lython-jspi.wasm
        ${LY_PLAYGROUND_DIR}
    DEPENDS ${LY_PLAYGROUND_FILES}
)
ADD_DEPENDENCIES(lython-playground lython-web lython-web-jspi)
