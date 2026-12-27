

INCLUDE_DIRECTORIES(../src)
INCLUDE_DIRECTORIES(../dependencies/xxHash)

# ADD_COMPILE_OPTIONS(-mavx512f)
# x86_64 only: -mavx2 does not exist on other targets (arm64 g++ rejects it)
IF(UNIX AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
    ADD_COMPILE_OPTIONS(-mavx2)
ENDIF()

ADD_EXECUTABLE(bench_hash bench_hash.cpp ${TEST_HEADERS})
TARGET_LINK_LIBRARIES(bench_hash Catch2::Catch2 liblython liblogging liblythontest)
