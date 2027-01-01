#include <iostream>
#include <cctype>
#include <cstring>
#include <string>

#include "os/terminal.h"

#include "cli/commands/repl.h"

#include "ast/nodes.h"
#include "lexer/buffer.h"
#include "lexer/lexer.h"
#include "logging/logging.h"
#include "parser/parser.h"
#include "rvm/compiler.h"
#include "rvm/vm.h"

namespace lython {

// The repl reads lines until they form a complete chunk of code, compiles it with the
// register VM and runs it in a `__main__` module that is kept between chunks.
//
// A chunk is incomplete when
//  - its last line ends with a backslash (explicit line joining)
//  - a bracket or a triple-quoted string is still open
//  - it is a block: it starts with a compound statement or holds an indented line.
//    In an interactive session the block ends with an empty line, when the input is not
//    a terminal it ends at the next line that is not indented (empty lines are part of
//    the block, like in a file), or at the end of the input.

namespace {

bool is_blank(std::string const& line) {
    for (char c: line) {
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') {
            return false;
        }
    }
    return true;
}

bool starts_compound(int tok) {
    switch (tok) {
    case tok_def:
    case tok_class:
    case tok_if:
    case tok_for:
    case tok_while:
    case tok_try:
    case tok_with:
    case tok_async:
    case tok_decorator: return true;
    default: return false;
    }
}

enum class ChunkState
{
    Complete,
    Joining,  // the line continues on the next one (backslash, open bracket)
    Block,    // inside a compound statement
};

// `last` is the last line that was added to `chunk`
ChunkState chunk_state(std::string const& chunk, std::string const& last, bool& has_body) {
    has_body = false;

    // explicit line joining
    std::size_t end = last.find_last_not_of("\r\n");
    if (end != std::string::npos && last[end] == '\\') {
        return ChunkState::Joining;
    }

    StringBuffer reader(chunk);
    Lexer        lex(reader);

    bool block = false;
    bool first = true;
    // `match` is a soft keyword: `match x:` starts a block, `match = 1` does not
    bool  soft_match = false;
    int   lines      = 0;
    Token previous   = Token(tok_eof, 0, 0);
    for (Token tok = lex.next_token(); tok.type() != tok_eof; tok = lex.next_token()) {
        if (tok.type() == tok_newline && soft_match && lines == 0 && previous.type() == ':') {
            block = true;
        }
        if (tok.type() == tok_newline) {
            lines += 1;
        }
        if (tok.type() != tok_comment) {
            previous = tok;
        }
        if (tok.type() == tok_incorrect) {
            // a triple-quoted string continues on the next lines
            if (tok.identifier() == "unterminated triple-quoted string literal") {
                return ChunkState::Joining;
            }
            // let the parser report the error
            return ChunkState::Complete;
        }
        if (tok.type() == tok_newline || tok.type() == tok_comment) {
            continue;
        }
        // the lexer reads a decorator's `@` as the matmul operator
        bool decorator = tok.type() == tok_operator && tok.operator_name() == "@";
        if (first && (starts_compound(tok.type()) || decorator)) {
            block = true;
        }
        if (first && tok.type() == tok_identifier && tok.identifier() == "match") {
            soft_match = true;
        }
        if (tok.type() == tok_indent) {
            block    = true;
            has_body = true;
        }
        first = false;
    }

    if (soft_match && lines == 0 && previous.type() == ':') {
        block = true;
    }

    // implicit line joining
    if (lex.nesting() > 0) {
        return ChunkState::Joining;
    }

    return block ? ChunkState::Block : ChunkState::Complete;
}

// a line that is not indented and does not continue the compound statement above it
bool starts_statement(std::string const& line) {
    if (is_blank(line) || line[0] == ' ' || line[0] == '\t' || line[0] == '#') {
        return false;
    }
    for (char const* keyword: {"else", "elif", "except", "finally"}) {
        std::size_t n = strlen(keyword);
        if (line.compare(0, n, keyword) == 0 &&
            (line.size() == n || !(isalnum((unsigned char)line[n]) || line[n] == '_'))) {
            return false;
        }
    }
    return true;
}

// a chunk made of a single expression has its value printed (interactive session only)
bool is_expression(std::string const& chunk) {
    StringBuffer reader(chunk);
    Lexer        lex(reader);
    Parser       parser(lex);
    Module*      mod = parser.parse_module();

    bool result = !parser.has_errors() && mod->body.size() == 1 &&
                  mod->body[0]->kind == NodeKind::Expr;
    delete mod;
    return result;
}

struct Repl {
    rvm::VM      vm;
    rvm::Module* module      = nullptr;
    bool         interactive = false;
    int          exit_code   = 0;
    bool         exited      = false;  // SystemExit: exit_code is the status

    Repl() {
        module = vm.new_module("__main__");
        vm.pins.push_back(rvm::TValue::object(module));
    }

    void prompt(bool continuation) {
        if (interactive) {
            std::cout << (continuation ? "... " : ">>> ");
            std::cout.flush();
        }
    }

    void run(std::string chunk) {
        if (is_blank(chunk)) {
            return;
        }

        bool echo = false;
        if (interactive && is_expression(chunk)) {
            chunk = "_ = " + chunk;
            echo  = true;
        }

        std::string  error;
        rvm::Proto*  proto = rvm::compile_source(vm, chunk, "<stdin>", error);
        if (proto == nullptr) {
            std::cout.flush();
            std::cerr << error << std::endl;
            return;
        }

        rvm::RunResult result = vm.run_module(proto, module);
        std::cout.flush();
        if (!result.ok) {
            std::cerr << result.error;
            std::cerr.flush();
            if (result.exited) {
                exited    = true;  // SystemExit ends the repl
                exit_code = result.exit_code;
            }
            return;
        }

        if (echo) {
            rvm::TValue* value = module->globals->table.find(vm.str("_"));
            if (value != nullptr && !value->is_none()) {
                run("print(repr(_))");
            }
        }
    }

    int main() {
        std::string chunk;
        std::string line;
        ChunkState  state    = ChunkState::Complete;
        bool        has_body = false;

        prompt(false);
        while (std::getline(std::cin, line)) {
            line += "\n";

            // a file like input: a line back at the first column ends the block above it
            if (!interactive && state == ChunkState::Block && has_body &&
                starts_statement(line)) {
                run(chunk);
                chunk.clear();
                if (exited) {
                    return exit_code;
                }
            }

            if (chunk.empty() && is_blank(line)) {
                prompt(false);
                continue;
            }

            chunk += line;
            state = chunk_state(chunk, line, has_body);

            bool complete = state == ChunkState::Complete ||
                            (state == ChunkState::Block && interactive && is_blank(line));
            if (!complete) {
                prompt(true);
                continue;
            }

            run(chunk);
            chunk.clear();
            if (exited) {
                return exit_code;
            }
            state = ChunkState::Complete;
            prompt(false);
        }

        // end of the input: run what is left
        run(chunk);
        if (exited) {
            return exit_code;
        }
        if (interactive) {
            std::cout << "\n";
        }
        return 0;
    }
};

}  // namespace

int ReplCmd::main(argparse::ArgumentParser const& args) {
    // the parser traces go to the logs
    outlog().disable_all();

    Repl repl;
    // -O / -OO: the asserts are left out and __debug__ is false (VM::set_optimize)
    if (args.get<bool>("-O") || args.get<bool>("-OO")) {
        repl.vm.set_optimize(args.get<bool>("-OO") ? 2 : 1);
    }
    if (args.get<bool>("--no-stdlib")) {
        repl.vm.set_library("");
    } else if (!args.get<std::string>("--stdlib").empty()) {
        repl.vm.set_library(args.get<std::string>("--stdlib"));
    }
    repl.interactive = os::isatty(0);
    return repl.main();
}

}  // namespace lython
