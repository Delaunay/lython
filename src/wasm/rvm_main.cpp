// `lython-rvm.js`: the register VM as a node program (emscripten, NODERAWFS: the disk of the
// host is the file system of the program). It runs a file like `lython rvm --file`:
//
//   node lython-rvm.js file.py [args...]
//
// Used to run the tests/rvm programs under WebAssembly (tests/wasm), the browser uses the
// embind API of api.cpp instead (lython.js).

#include "logging/logging.h"
#include "rvm/vm.h"

#include <fstream>
#include <iostream>
#include <sstream>

int main(int argc, const char* argv[]) {
    using namespace lython;

    if (argc < 2) {
        std::cerr << "usage: lython-rvm.js [--loop=<backend>] file.py [args...]\n";
        return 2;
    }

    outlog().disable_all();

    int         i = 1;
    std::string backend;
    if (std::string(argv[i]).rfind("--loop=", 0) == 0) {
        backend = std::string(argv[i]).substr(7);
        i += 1;
    }

    std::string   file = argv[i];
    std::ifstream input(file);
    if (!input) {
        std::cerr << "cannot open " << file << "\n";
        return 1;
    }
    std::stringstream buffer;
    buffer << input.rdbuf();

    rvm::VM vm;
    vm.loop_backend = backend;
    for (; i < argc; ++i) {
        vm.argv.push_back(argv[i]);
    }

    rvm::RunResult result = vm.run_source(buffer.str(), file);
    std::cout.flush();
    if (!result.ok) {
        std::cerr << result.error;
        std::cerr.flush();
    }
    // atexit and the finalizers of the objects left, after the traceback (like python)
    vm.shutdown();
    std::cout.flush();
    std::cerr.flush();
    if (!result.ok) {
        return result.exited ? result.exit_code : 1;
    }
    return 0;
}
