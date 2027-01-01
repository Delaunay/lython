


build:
	mkdir build
	cd build && cmake ../

format-check:
	find src -name '*.cpp' | xargs clang-format --dry-run --Werror --style=file --fallback-style="LLVM"
	find src -name '*.h' | xargs clang-format --dry-run --Werror --style=file --fallback-style="LLVM"

format-run:
	find src -name '*.cpp' | xargs clang-format -i --Werror --style=file --fallback-style="LLVM"
	find src -name '*.h' | xargs clang-format -i --Werror --style=file --fallback-style="LLVM"

zig-build:
	.\dependencies\toolset\zig\zig.exe build --cache-dir build/cache

zig-wasm-build:
	.\dependencies\toolset\zig\zig.exe build -Dtarget=wasm32-freestanding-musl


# CC="zig cc -target wasm32-freestanding-musl" CXX="zig c++ -target wasm32-freestanding-musl" AR="zig ar" RANLIB="zig ranlib" uname_S="Linux" uname_M="x86_64" C11_ATOMIC=yes USE_JEMALLOC=no USE_SYSTEMD=no

coverage:
	gcovr -r .. --html --html-details		\
		-o coverage_report.html -j 8 -vvv	\
		--gcov-exclude '.*dependencies/.*'	\
		-e '.*dependencies/.*'				\
		--exclude-directories dependencies/

build-release:
	conan install conanfile.txt --build=missing --profile:build=./conan/release --profile:host=./conan/release
	cmake --preset release
	cmake --build --preset release

build-development:
	# conan install conanfile.txt --build=missing --profile:build=./conan/development --profile:host=./conan/development
	# cmake --preset conan-relwithdebinfo
	cmake --build --preset conan-relwithdebinfo
	# cmake --build --preset conan-relwithdebinfo --target fuzzer

build-development-win32:
	conan install conanfile.txt --build=missing --profile:build=./conan/development --profile:host=./conan/development
	cmake --preset conan-default
	cmake --build --preset development

# git submodule update --init
# pip install conan cmake gcovr
build-debug:
	conan install conanfile.txt --build=missing --profile:build=./conan/debug --profile:host=./conan/debug
	cmake --preset conan-debug
	cmake --build --preset conan-debug


# the WebAssembly bundle (emscripten: emcc on the PATH or EMSDK set), see scripts/build_wasm.sh
build-wasm:
	scripts/build_wasm.sh build-wasm

build-emacscripten: build-wasm


# conan install . -pr:b default -pr:h emscripten-wasm-clang -s build_type=Release -if cmake-build-release -b missing
# source ./cmake-build-release/conanbuild.sh
# cmake -S . -B cmake-build-release -DCMAKE_TOOLCHAIN_FILE=cmake-build-release/conan_toolchain.cmake -DCMAKE_BUILD_TYPE=Release
# cmake --build cmake-build-release --config Release


# the long fuzz sweep (docs/fuzzing.rst, "The seeds, the ctests and the long sweep"): the
# seeded ctest first -- the run CI makes, so a regression of the sweep is caught before the
# long one -- then the binary over 2000 seeds of every sweep starting at 100000 (`typed_program`,
# `module` and the mutation sweep), seeds no ctest ever walks (`fuzz-long` is a custom target of
# tests/CMakeLists.txt and never a test, a 2000 seed sweep would make the CI depend on how long
# a machine takes). A failure writes its program and its decision path to
# $(FUZZ_BUILD)/fuzz_failures/; `fuzzer <rule> -r <name>.path` gives the program back, and a
# crash found there is its own ticket with the minimized program attached
FUZZ_BUILD ?= build/build/Debug
FUZZ_SEED_BASE ?= 100000
FUZZ_COUNT ?= 2000

fuzz-long:
	test -x $(FUZZ_BUILD)/bin/fuzz_test || { echo "no $(FUZZ_BUILD)/bin/fuzz_test: build first (make build-development)"; exit 1; }
	cd $(FUZZ_BUILD) && ctest -R '^fuzz' --output-on-failure --timeout 120
	cd $(FUZZ_BUILD) && ./bin/fuzz_test --seed-base $(FUZZ_SEED_BASE) --count $(FUZZ_COUNT)

.PHONY: fuzz-long
