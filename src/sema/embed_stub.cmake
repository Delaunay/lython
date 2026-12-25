# cmake -DINPUT=<builtins.pyi> -DOUTPUT=<builtins_stub.cpp> -P embed_stub.cmake
# The builtin stub as a C++ string (builtin_stub.h: builtin_stub_source)
FILE(READ ${INPUT} CONTENT)
FILE(WRITE ${OUTPUT}.tmp
"// generated from src/sema/builtins.pyi by src/sema/embed_stub.cmake, do not edit\n"
"#include \"sema/builtin_stub.h\"\n"
"namespace lython {\n"
"const char* const builtin_stub_source = R\"PYI(${CONTENT})PYI\";\n"
"}\n")
# only touch the output when it changes
EXECUTE_PROCESS(COMMAND ${CMAKE_COMMAND} -E copy_if_different ${OUTPUT}.tmp ${OUTPUT})
FILE(REMOVE ${OUTPUT}.tmp)
