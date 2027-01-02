# ===============================================================================
# Project Source
# ===============================================================================

# Includes
# ========

INCLUDE_DIRECTORIES(.)

# INCLUDE_DIRECTORIES(../dependencies/fmt/include)
INCLUDE_DIRECTORIES(../dependencies)
INCLUDE_DIRECTORIES(mimalloc)

# Libraries
# =========
SET(LIBRARIES fmt::fmt)

IF(WITH_VALGRIND)
    MESSAGE(STATUS "Disabling mimalloc")
    ADD_DEFINITIONS(-DWITH_VALGRIND)
ELSE()
    LIST(APPEND LIBRARIES mimalloc-static)
ENDIF(WITH_VALGRIND)

IF(WITH_LOG)
    # LIST(APPEND LIBRARIES spdlog::spdlog)
ENDIF(WITH_LOG)

IF(WITH_COZ)
    LIST(APPEND LIBRARIES dl)
    ADD_COMPILE_OPTIONS(-g3 -gdwarf-3)
    MESSAGE(STATUS "Compiling for coz")
ENDIF(WITH_COZ)

# Source

SET(ADD_HEADERS
    ast/nodes.h
    ast/ops.h

    # the diagnostics of the parser and of sema (a record, its JSON document)
    diagnostics.h
    diagnostics_json.h
    # the dial: the codes and their level, the modes
    diagnostic_codes.h
    lython_features.h
    mode.h
    ast_json.h

    # ast/values/native.h
    # ast/values/generator.h
    utilities/magic.h

    # ast/values/constant.h
    ast/values/value.h
    builtin/operators.h
    compatibility/compatibility.h
    codegen/cpp/cpp_gen.h
    codegen/clang/clang_gen.h
    codegen/llvm/llvm_gen.h
    codegen/llvm/llvm_jit.h
    # the doctest extraction (the `>>>` examples of docstrings and docs) and its runner
    doctest/extract.h
    doctest/runner.h

    lexer/lexer.h
    lexer/buffer.h
    lexer/token.h
    lexer/unlex.h
    lexer/literals.h
    lowering/lowering.h

    # the MCP server: the analysis cache of `--root` and its tools
    mcp/workspace.h
    mcp/tools.h
    parser/parser.h
    parser/parsing_error.h
    parser/format_spec.h
    sema/sema.h
    sema/importlib.h
    stdlib/garbage.cpp
    stdlib/garbage_linux.cpp
    stdlib/garbage_windows.cpp
    vm/tree.h
    vm/vm.h
    rvm/vm.h
    rvm/compiler.h
    rvm/frozen.h
    rvm/library.h
    rvm/loader.h
    rvm/loop.h
    rvm/capabilities.h
    rvm/limits.h
    rvm/coverage.h
    rvm/portable.h

    # vm/garbage_collector.h
    utilities/names.h
    utilities/object.h
    utilities/optional.h
    utilities/pool.h
    utilities/trie.h
    utilities/stack.h
    utilities/allocator.h
    utilities/metadata.h
    utilities/stopwatch.h
    utilities/strings.h
    utilities/bigint.h
    utilities/guard.h
    utilities/unicode.h
    dtypes.h
    "${BUILDDIR}/revision_data.h"
)

FIND_PACKAGE(Python)

FILE(GLOB_RECURSE AST_HEADERS CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/ast/*.h)
# the list of the headers: a header removed (or added) regenerates generated.cpp, the file is
# only written when the list changes
FILE(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/ast_headers.txt CONTENT "${AST_HEADERS}")

ADD_CUSTOM_COMMAND(
    OUTPUT generated.cpp
    COMMAND ${CMAKE_COMMAND} -E rm -f generated.cpp
    COMMAND Python::Interpreter
    ARGS ${CMAKE_SOURCE_DIR}/lython/header/header.py ${CMAKE_SOURCE_DIR}/src/ast generated.cpp
    # regenerate when the AST headers change (otherwise a stale generated.cpp breaks the build)
    DEPENDS ${CMAKE_SOURCE_DIR}/lython/header/header.py ${AST_HEADERS} ${CMAKE_CURRENT_BINARY_DIR}/ast_headers.txt
)

# The standard library (lib/*.py, library.h) is optional: the VM finds it on the disk (the
# source tree from a build tree, share/lython/lib once installed), or it is compiled into the
# binary with LY_EMBED_STDLIB (the default of WebAssembly, which has no disk)
IF(BUILD_WEBASSEMBLY)
    OPTION(LY_EMBED_STDLIB "Compile the python standard library (lib/) into the binary" ON)
ELSE()
    OPTION(LY_EMBED_STDLIB "Compile the python standard library (lib/) into the binary" OFF)
ENDIF()
SET(RVM_PYTHON_LIB)
IF(LY_EMBED_STDLIB)
    FILE(GLOB_RECURSE RVM_PYTHON_LIB CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/lib/*.py)
ENDIF()

ADD_CUSTOM_COMMAND(
    OUTPUT frozen_modules.cpp
    COMMAND Python::Interpreter
    ARGS ${CMAKE_SOURCE_DIR}/scripts/embed_python.py modules frozen_modules.cpp
         ${CMAKE_SOURCE_DIR}/lib ${RVM_PYTHON_LIB}
    DEPENDS ${CMAKE_SOURCE_DIR}/scripts/embed_python.py ${RVM_PYTHON_LIB}
)

SET(ADD_SOURCE
    ast/nodes.cpp

    diagnostic_codes.cpp
    diagnostics.cpp
    mode.cpp
    lython_features.cpp
    pyproject.cpp
    diagnostics_json.cpp
    ast_json.cpp

    generated.cpp

    # ast/values/native.cpp
    ast/values/value.cpp
    ast/ops/context.cpp
    ast/ops/equality.cpp
    ast/ops/attribute.cpp
    ast/ops/print.cpp
    ast/ops/circle.cpp
    ast/ops/complexity.cpp
    builtin/operators.cpp
    codegen/cpp/cpp_gen.cpp
    codegen/clang/clang_gen.cpp
    codegen/llvm/llvm_gen.cpp
    codegen/llvm/llvm_jit.cpp
    codegen/llvm/llvm_emit.cpp
    dependencies/xx_hash.cpp
    doctest/extract.cpp
    doctest/runner.cpp
    lexer/lexer.cpp
    lexer/buffer.cpp
    lexer/token.cpp
    lexer/unlex.cpp
    lexer/literals.cpp
    lowering/lowering.cpp
    lowering/anf.cpp
    comptime/constant.cpp
    comptime/purity.cpp
    comptime/fold.cpp
    comptime/reify.cpp
    comptime/builders.cpp
    mcp/workspace.cpp
    mcp/tools.cpp
    parser/parser.cpp
    parser/parser_ext.cpp
    parser/parser_xml.cpp
    parser/parsing_error.cpp
    parser/format_spec.cpp
    printer/error_printer.cpp
    sema/sema.cpp
    sema/sema_import.cpp
    sema/errors.cpp
    sema/bindings.cpp
    sema/builtin.cpp
    sema/importlib.cpp
    sema/builtin_stub.cpp
    sema/sema_call.cpp
    ${CMAKE_CURRENT_BINARY_DIR}/sema_builtins_stub.cpp
    vm/tree.cpp
    vm/vm.cpp
    rvm/vm.cpp
    rvm/object.cpp
    rvm/builtins.cpp
    rvm/coverage.cpp
    rvm/exception_group.cpp
    rvm/sys.cpp
    rvm/exec.cpp
    rvm/compiler.cpp
    rvm/uvloop.cpp
    rvm/random.cpp
    rvm/time.cpp
    rvm/weakref.cpp
    rvm/json.cpp
    rvm/re.cpp
    rvm/frozen.cpp
    rvm/library.cpp
    ${CMAKE_CURRENT_BINARY_DIR}/frozen_modules.cpp
    rvm/loader.cpp
    rvm/capabilities.cpp
    rvm/loop.cpp
    rvm/os.cpp
    rvm/bytes.cpp
    rvm/portable.cpp
    rvm/threads.cpp

    # vm/garbage_collector.cpp
    utilities/allocator.cpp
    utilities/metadata.cpp
    utilities/pool.cpp
    utilities/object.cpp
    utilities/strings.cpp
    utilities/bigint.cpp
    utilities/names.cpp
    utilities/unicode.cpp
    utilities/recursion.cpp
)

# Configure Platforms
# ==============================================
IF(BUILD_WINDOWS)
ENDIF()

# -mavx2 is an x86_64 only option: no lython source uses AVX2 intrinsics (xxHash picks its
# vector backend from the target itself), so it is a pure auto-vectorisation hint for x86_64 and
# must not be passed to other targets (arm64 g++ rejects it: "unrecognized command-line option")
IF(BUILD_POSIX AND NOT BUILD_WEBASSEMBLY AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
    ADD_COMPILE_OPTIONS(-mavx2)
ENDIF()

IF(BUILD_WEBASSEMBLY)
    # the compiler and the VM use C++ exceptions (errors, RecursionDepthError, python
    # exceptions crossing natives): wasm exception handling
    ADD_COMPILE_OPTIONS(-fwasm-exceptions)
    ADD_LINK_OPTIONS(-fwasm-exceptions)
ENDIF()

# Defintions
ADD_DEFINITIONS(-DBUILD_WEBASSEMBLY=${BUILD_WEBASSEMBLY})
ADD_DEFINITIONS(-DBUILD_POSIX=${BUILD_POSIX})
ADD_DEFINITIONS(-DBUILD_WINDOWS=${BUILD_WINDOWS})
ADD_DEFINITIONS(-DWITH_LLVM=${WITH_LLVM})
ADD_DEFINITIONS(-DWITH_LLVM_CODEGEN=${WITH_LLVM})
ADD_DEFINITIONS(-DWITH_CLANG_CODEGEN=0)

# ADD_DEFINITIONS(-DWIN32=${WIN32})
ADD_DEFINITIONS(-DWITH_LOG=${WITH_LOG})
ADD_DEFINITIONS(-DWITH_LIBUV=${WITH_LIBUV})
ADD_DEFINITIONS(-DWITH_COZ=${WITH_COZ})
ADD_DEFINITIONS(-DFMT_USE_CONSTEXPR=0)

# Compile
# ==================

# Support library for utilities
ADD_LIBRARY(liblogging logging/backtrace.cpp logging/logger.cpp)
TARGET_LINK_LIBRARIES(liblogging ${LIBRARIES})

# Buffers (bytearray, memoryview, the buffer protocol), without the VM
ADD_SUBDIRECTORY(buffer)
# JSON (python's encoder / scanner, a C++ document), without the VM
ADD_SUBDIRECTORY(json)
# JSON-RPC 2.0 over stdio (the transport of `lython lsp` and `lython mcp`), without the VM
ADD_SUBDIRECTORY(jsonrpc)
# the code query library (the modules of a program, their symbol table, their call graph),
# without the VM: liblython links it never (it links liblython), the `lython` executable does
ADD_SUBDIRECTORY(tooling)
# Regular expressions (python's re engine), without the VM
ADD_SUBDIRECTORY(regex)
# the file system and the environment of the host, without the VM
ADD_SUBDIRECTORY(os)
# the language server protocol of `lython lsp` (the positions, the documents, the hover), on top
# of the VM-free libraries and of sema
ADD_SUBDIRECTORY(lsp)

# the builtin declarations of sema (sema/builtins.pyi, a core file: it describes the builtins of
# the VM, not the optional python library) compiled into the binary
ADD_CUSTOM_COMMAND(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/sema_builtins_stub.cpp
    COMMAND Python::Interpreter
    ARGS ${CMAKE_SOURCE_DIR}/scripts/embed_python.py symbol ${CMAKE_CURRENT_BINARY_DIR}/sema_builtins_stub.cpp
         lython::builtin_stub_source ${CMAKE_CURRENT_SOURCE_DIR}/sema/builtins.pyi
    DEPENDS ${CMAKE_SOURCE_DIR}/scripts/embed_python.py ${CMAKE_CURRENT_SOURCE_DIR}/sema/builtins.pyi
    COMMENT "Embedding sema/builtins.pyi")

# Core language libraries
ADD_LIBRARY(liblython ${SRC_LIST} ${ADD_HEADERS} ${ADD_SOURCE})
# the last place the VM looks for the standard library: the source tree (a build tree runs
# without installing, library.h)
SET_SOURCE_FILES_PROPERTIES(rvm/library.cpp PROPERTIES
    COMPILE_DEFINITIONS "LY_LIBRARY_DIR=\"${CMAKE_SOURCE_DIR}/lib\"")
TARGET_LINK_LIBRARIES(liblython libbuffer libjson libjsonrpc libregex libos ${LIBRARIES} ${LLVM_LIRARIES})
IF(WITH_LIBUV)
    TARGET_LINK_LIBRARIES(liblython ly_libuv)
ENDIF()
IF(TARGET ZLIB::ZLIB)
    ADD_DEPENDENCIES(liblython ZLIB::ZLIB)
ENDIF()

ADD_LIBRARY(stblyb stdlib/siphash.cpp)
SET_PROPERTY(TARGET stblyb PROPERTY CXX_STANDARD ${LY_CXX_STANDARD})

IF(BUILD_WEBASSEMBLY)
    # the wasm bundle (lython.js + lython.wasm) and its node runner, see src/wasm/CMakeLists.txt
    ADD_SUBDIRECTORY(wasm)
    RETURN()
ENDIF()

# CLI
SET(ADD_CLI_SOURCE
    cli/cli.cpp
    cli/coverage_options.cpp
    cli/mode_options.cpp
    cli/commands/code.cpp
    cli/commands/format.cpp
    cli/commands/codegen.cpp
    cli/commands/complexity.cpp
    cli/commands/debug.cpp
    cli/commands/doc.cpp
    cli/commands/install.cpp
    cli/commands/internal.cpp
    cli/commands/repl.cpp
    cli/commands/linter.cpp
    cli/commands/profile.cpp
    cli/commands/tests.cpp
    cli/commands/vm.cpp
    cli/commands/rvm.cpp
    cli/commands/tooling.cpp
)
ADD_EXECUTABLE(lython ${ADD_CLI_SOURCE})
TARGET_LINK_LIBRARIES(lython liblython liblython_lsp liblythontooling liblogging argparse::argparse ${LIBRARIES} ${LLVM_LIRARIES})

# cmake --install: <prefix>/bin/lython and its standard library <prefix>/share/lython/lib
INSTALL(TARGETS lython RUNTIME DESTINATION bin)
INSTALL(DIRECTORY ${CMAKE_SOURCE_DIR}/lib/ DESTINATION share/lython/lib
        FILES_MATCHING PATTERN "*.py" PATTERN "__pycache__" EXCLUDE)

# LTO only for Release (the shipped builds): in Debug it re-optimizes the whole program at
# every link, most of an incremental build
SET_PROPERTY(TARGET lython PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
SET_PROPERTY(TARGET lython PROPERTY CMAKE_CXX_STANDARD ${LY_CXX_STANDARD})

IF(UNIX AND WITH_COVERAGE)
    setup_target_for_coverage_gcovr_html(
        NAME coverage
        EXECUTABLE ctest --timeout 10 --output-on-failure
        BASE_DIRECTORY "."
        DEPENDS test
        EXCLUDE "dependencies/*" "src/tide/dependencies/*"
    )
ENDIF()



# ADD_CUSTOM_COMMAND(
#     OUTPUT generated.cpp
#     COMMAND ${CMAKE_COMMAND} -E rm -f generated.cpp
#     COMMAND Python::Interpreter
#     ARGS ${CMAKE_SOURCE_DIR}/lython/header/header.py ${CMAKE_SOURCE_DIR}/src/ast generated.cpp
# )

# emcc -lembind -o library.js -Wl,--whole-archive library.a -Wl,--no-whole-archive



# SET (CUDA_SUPPORT
# utilities/allocator.cu
# )

# Compile as a library to avoid double compilation
# ADD_SUBDIRECTORY(cuda)
# ADD_SUBDIRECTORY(math)

# if not windows
# stdc++fs
# endif

# FUNCTION(CLANG_STATIC_ANALYSIS target)
# GET_TARGET_PROPERTY(SRCs ${target} SOURCES)
# ADD_LIBRARY(${target}_analyze OBJECT EXCLUDE_FROM_ALL ${SRCs})
# TARGET_INCLUDE_DIRECTORIES(
# ${target}_analyze PUBLIC
# $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>
# )
# SET_TARGET_PROPERTIES(${target}_analyze PROPERTIES
# COMPILE_OPTIONS "--analyze"
# EXCLUDE_FROM_DEFAULT_BUILD true)
# ENDFUNCTION()
add_subdirectory(tide)

# Plugin Example
ADD_LIBRARY(PluginExample SHARED plugin/example.cpp)
TARGET_LINK_LIBRARIES(PluginExample ${LIBRARIES})
