#pragma once

//
// Grammar based fuzzer
// --------------------
//
// The grammar is described using a small DSL (see `Builder`) which
// builds a graph of generator nodes (`GNode`).
// Rules are created lazily and memoized by name inside the `Forest` so
// recursive rules (expr -> binary -> expr) resolve to the same node.
//
// Termination:
//   Every node has a statically computed `cost` (the size of its smallest
//   derivation, computed by fixed point over the cyclic grammar graph).
//   Once the generator is exhausted (too deep or too much output) every
//   choice switches to its cheapest alternative which guarantees that
//   generation terminates.
//
#include <algorithm>
#include <cassert>
#include <functional>
#include <iostream>
#include <random>
#include <string>
#include <vector>

namespace lython {

// The grammar lives in its own namespace: its node names (`String`, `Keyword`, `Optional`,
// `Pair`, ...) and its `Array` / `Str` aliases would clash with the ones of the AST
// (`dtypes.h`, `ast/nodes.h`) a program that generates a program, analyses it and runs it
// (fuzz_harness.cpp) includes in the same translation unit.
namespace grammar {

using Str = std::string;

template <typename T>
using Array = std::vector<T>;

struct Branch;

// Module
Branch* mod();
Branch* module();

// Match
Branch* pattern();
Branch* match_value();
Branch* match_singleton();
Branch* match_sequence();
Branch* match_mapping();
Branch* match_class();
Branch* match_star();
Branch* match_as();
Branch* match_or();

// Statement
Branch* statement();
Branch* functiondef();
Branch* classdef();
Branch* return_();
Branch* del();
Branch* assign();
Branch* typealias();
Branch* aug_assign();
Branch* ann_assign();
Branch* for_();
Branch* while_();
Branch* if_();
Branch* with();
Branch* match();
Branch* raise();
Branch* try_();
Branch* try_star();
Branch* assert_();
Branch* import();
Branch* import_from();
Branch* global();
Branch* nonlocal();
Branch* expression();
Branch* pass();
Branch* break_();
Branch* continue_();

// Expressions
Branch* expr();
Branch* bool_();
Branch* namedexpr();
Branch* binary();
Branch* unary();
Branch* compare();
Branch* lambda();
Branch* ifexp();
Branch* await();
Branch* yield();
Branch* yield_from();
Branch* call();
Branch* formatted_value();
Branch* joined_str();
Branch* constant();
Branch* attribute();
Branch* subscript();
Branch* starred();
Branch* name();
Branch* list();
Branch* slice();
Branch* tuple();
Branch* dict();
Branch* set();
Branch* listcomp();
Branch* setcomp();
Branch* dictcomp();
Branch* generatorexp();

// XML (lython extension, not python)
Branch* xml();

// Typed mode (gr_typed.cpp): programs that parse, pass sema --strict and run
Branch* typed_program();
Branch* typed_statement();
Branch* typed_expr();
Branch* typed_atom();

// Helpers
Branch* body();
Branch* block();
Branch* compop();
Branch* unaryop();
Branch* binop();
Branch* augop();
Branch* boolop();
Branch* callargs();
Branch* number();
Branch* operand();
Branch* primary();
Branch* atom_expr();
Branch* target();
Branch* type_params();

constexpr int COST_INF = 1 << 28;

inline int cost_add(int a, int b) { return std::min(COST_INF, a + b); }
inline int cost_mul(int a, int n) { return n == 0 ? 0 : std::min<long long>(COST_INF, (long long)a * n); }

//
// Generator state: output buffer, randomness and limits
//
struct Generator {
    Generator(unsigned seed = std::random_device()(), int max_depth = 10, int budget = 250):
        max_depth(max_depth), budget(budget), rng(seed) {}

    // Output
    // ------
    void write(Str s) {
        if (s.empty()) {
            return;
        }
        produced += 1;

        if (line_start) {
            size_t i = s.find_first_not_of(' ');
            if (i == Str::npos) {
                return;
            }
            s = s.substr(i);
            buffer += Str(4 * indent, ' ');
            line_start = false;
        }
        // collapse consecutive spaces between tokens
        if (!buffer.empty() && buffer.back() == ' ' && s[0] == ' ') {
            s = s.substr(1);
        }
        buffer += s;
    }

    void newline() {
        while (!buffer.empty() && buffer.back() == ' ') {
            buffer.pop_back();
        }
        buffer += "\n";
        line_start = true;
    }

    Str const& str() const { return buffer; }

    // Randomness
    // ----------
    // Every decision goes through `next` so a generation can be replayed
    int next(int lo, int hi) {
        int value = 0;
        if (replay && replay_idx < replay_path.size()) {
            value = std::clamp(replay_path[replay_idx++], lo, hi);
        } else {
            std::uniform_int_distribution<> distrib(lo, hi);
            value = distrib(rng);
        }
        path.push_back(value);
        return value;
    }

    template <typename T>
    T const& pick(Array<T> const& values) {
        return values[next(0, int(values.size()) - 1)];
    }

    void set_replay(Array<int> const& replay_vector) {
        replay_path = replay_vector;
        replay_idx  = 0;
        replay      = true;
    }

    // Once exhausted every node takes its cheapest derivation
    bool exhausted() const { return depth > max_depth || produced > budget; }

    Str identifier() {
        static Array<Str> names = {
            "a", "b", "c", "x", "y", "z", "i", "j", "k", "n",
            "foo", "bar", "baz", "obj", "data", "value", "item", "result",
            "func", "cls", "self", "args", "kwargs", "Point", "MyClass",
            // soft keywords are valid identifiers
            "match", "case", "type",
        };
        return pick(names);
    }

    Str buffer;
    int  indent     = 0;
    bool line_start = true;

    int depth = 0;
    int max_depth;
    int budget;
    int produced = 0;

    int       fstring = 0;  // are we inside an f-string
    Array<Str> tags;        // open xml tags

    Array<int> path;

    private:
    bool         replay     = false;
    size_t       replay_idx = 0;
    Array<int>   replay_path;
    std::mt19937 rng;
};

using ItemFn = std::function<void(std::function<void()> const&)>;

//
// Base node
//
struct GNode {
    virtual ~GNode() {}

    virtual void generate(Generator& gen) = 0;

    // Inside a Join, nodes can emit several items that need to be separated
    // by default a node is a single item
    virtual void generate_items(Generator& gen, ItemFn const& item) {
        item([&]() { generate(gen); });
    }

    // Size of the cheapest derivation computed from the children's cost
    virtual int compute_cost() const = 0;

    int cost = COST_INF;
};

//
// Leaves
//
struct Leaf: public GNode {
    int compute_cost() const override { return 1; }
};

struct Atom: public Leaf {
    Atom(char ch): c(1, ch) {}
    Atom(Str c): c(c) {}

    void generate(Generator& gen) override { gen.write(c); }

    Str c;
};

struct Keyword: public Leaf {
    Keyword(Str const& keyword): keyword(keyword) {}

    void generate(Generator& gen) override { gen.write(" " + keyword + " "); }

    Str keyword;
};

struct Identifier: public Leaf {
    void generate(Generator& gen) override { gen.write(gen.identifier()); }
};

struct Type: public Identifier {};

struct String: public Leaf {
    void generate(Generator& gen) override {
        static Array<Str> values = {"", "hello", "random string", "x y z", "123", "a_b"};
        // inside f-string use another quote to stay compatible with python < 3.12
        Str q = gen.fstring > 0 ? "'" : "\"";
        gen.write(q + gen.pick(values) + q);
    }
};

// Literal text inside an f-string
struct FStringText: public Leaf {
    void generate(Generator& gen) override {
        static Array<Str> values = {"text", " ", "value=", "a b", "{{escaped}}", "!"};
        gen.write(gen.pick(values));
    }
};

struct Newline: public Leaf {
    void generate(Generator& gen) override { gen.newline(); }
};

struct Docstring: public Leaf {
    Docstring(Str const& str = "docstring"): docstring(str) {}

    void generate(Generator& gen) override {
        gen.write("\"\"\"" + docstring + "\"\"\"");
        gen.newline();
    }

    Str docstring;
};

// Generate an identifier and remember it (xml opening tag)
struct PushTag: public Leaf {
    void generate(Generator& gen) override {
        Str name = gen.identifier();
        gen.tags.push_back(name);
        gen.write(name);
    }
};

// Write the last remembered identifier (xml closing tag)
struct PopTag: public Leaf {
    void generate(Generator& gen) override {
        assert(!gen.tags.empty());
        gen.write(gen.tags.back());
        gen.tags.pop_back();
    }
};

//
// Branches
//

// Sequence of nodes
struct Branch: public GNode {
    void generate(Generator& gen) override {
        for (GNode* node: children) {
            node->generate(gen);
        }
    }

    int compute_cost() const override {
        int c = 0;
        for (GNode* node: children) {
            c = cost_add(c, node->cost);
        }
        return c;
    }

    Array<GNode*> children;
};

// Named sequence, a grammar rule
struct Group: public Branch {
    Group(Str const& group = ""): group(group) {}

    void generate(Generator& gen) override {
        gen.depth += 1;
        Branch::generate(gen);
        gen.depth -= 1;
    }

    int compute_cost() const override { return cost_add(1, Branch::compute_cost()); }

    Str group;
};

struct Optional: public Branch {
    bool choose(Generator& gen) { return !gen.exhausted() && gen.next(0, 1) > 0; }

    void generate(Generator& gen) override {
        if (choose(gen)) {
            Branch::generate(gen);
        }
    }

    void generate_items(Generator& gen, ItemFn const& item) override {
        if (choose(gen)) {
            item([&]() { Branch::generate(gen); });
        }
    }

    int compute_cost() const override { return 0; }
};

// Repeat the sequence between [s, e] times
struct Multiple: public Branch {
    Multiple(int e = 2): s(0), e(e) {}
    Multiple(int s, int e): s(s), e(e) {}

    int count(Generator& gen) { return gen.exhausted() ? s : gen.next(s, e); }

    void generate(Generator& gen) override {
        int n = count(gen);
        for (int i = 0; i < n; i++) {
            Branch::generate(gen);
        }
    }

    void generate_items(Generator& gen, ItemFn const& item) override {
        int n = count(gen);
        for (int i = 0; i < n; i++) {
            item([&]() { Branch::generate(gen); });
        }
    }

    int compute_cost() const override { return cost_mul(Branch::compute_cost(), s); }

    int s;
    int e;
};

// Pick one of the children
struct Either: public Branch {
    GNode* choose(Generator& gen) {
        if (children.empty()) {
            return nullptr;
        }

        if (gen.exhausted()) {
            // pick randomly among the cheapest alternatives
            Array<int> best;
            for (int i = 0; i < int(children.size()); i++) {
                if (children[i]->cost == cost) {
                    best.push_back(i);
                }
            }
            return children[gen.pick(best)];
        }

        int total = 0;
        for (int w: weights) {
            total += w;
        }
        int r = gen.next(0, total - 1);
        for (int i = 0; i < int(children.size()); i++) {
            r -= weights[i];
            if (r < 0) {
                return children[i];
            }
        }
        return children.back();
    }

    void generate(Generator& gen) override {
        if (GNode* node = choose(gen)) {
            node->generate(gen);
        }
    }

    void generate_items(Generator& gen, ItemFn const& item) override {
        if (GNode* node = choose(gen)) {
            node->generate_items(gen, item);
        }
    }

    int compute_cost() const override {
        int c = COST_INF;
        for (GNode* node: children) {
            c = std::min(c, node->cost);
        }
        return c;
    }

    Array<int> weights;
};

// Write separators between the non-empty items generated by the children
struct Join: public Branch {
    Join(Str const& sep): sep(sep) {}

    void generate(Generator& gen) override {
        bool   first = true;
        ItemFn item  = [&](std::function<void()> const& fn) {
            size_t pos = gen.buffer.size();
            fn();
            if (gen.buffer.size() > pos) {
                if (!first) {
                    gen.buffer.insert(pos, sep);
                }
                first = false;
            }
        };
        for (GNode* node: children) {
            node->generate_items(gen, item);
        }
    }

    Str sep;
};

struct Indent: public Branch {
    void generate(Generator& gen) override {
        gen.indent += 1;
        Branch::generate(gen);
        gen.indent -= 1;
    }
};

// f"..." string, nested f-string are replaced by a plain string
struct FString: public Branch {
    void generate(Generator& gen) override {
        if (gen.fstring > 0) {
            gen.write("'nested'");
            return;
        }
        gen.write("f\"");
        gen.fstring += 1;
        Branch::generate(gen);
        gen.fstring -= 1;
        gen.write("\"");
    }

    int compute_cost() const override { return cost_add(1, Branch::compute_cost()); }
};

//
// Forest: owns every node and memoizes the rules by name
//
struct Pair {
    Pair(Str const& name, Branch* tree): name(name), tree(tree) {}

    Str     name;
    Branch* tree;
};

struct Forest {
    static Forest& forest() {
        static Forest f;
        return f;
    }

    ~Forest() {
        for (GNode* node: pool) {
            delete node;
        }
    }

    template <typename T, typename... Args>
    T* alloc(Args... args) {
        T* node = new T(args...);
        pool.push_back(node);
        dirty = true;
        return node;
    }

    Branch* get(Str const& name, std::function<void(struct Builder&)> lazy);

    // Compute the cost of every node (fixed point over the cyclic graph)
    void finalize() {
        if (!dirty) {
            return;
        }
        bool changed = true;
        while (changed) {
            changed = false;
            for (GNode* node: pool) {
                int c = node->compute_cost();
                if (c != node->cost) {
                    node->cost = c;
                    changed    = true;
                }
            }
        }
        dirty = false;
    }

    Array<Pair>   trees;
    Array<GNode*> pool;
    bool          dirty = false;
};

//
// DSL to describe the grammar
//
struct Builder {
    // Create (or fetch) a named rule
    static Branch* make(Str const& name, std::function<void(Builder&)> lazy) {
        return Forest::forest().get(name, lazy);
    }

    Builder(Branch* parent) { stack.push_back(parent); }

    template <typename T, typename... Args>
    Builder& leaf(Args... args) {
        return expect(Forest::forest().alloc<T>(args...));
    }

    template <typename T, typename... Args>
    Builder& branch(Args... args) {
        Branch* b = Forest::forest().alloc<T>(args...);
        expect(b);
        stack.push_back(b);
        return *this;
    }

#define SHORTCUT(name, type, base)    \
    template <typename... Args>       \
    Builder& name(Args... args) {     \
        return base<type>(args...);   \
    }

    SHORTCUT(identifier, Identifier, leaf);
    SHORTCUT(atom, Atom, leaf);
    SHORTCUT(keyword, Keyword, leaf);
    SHORTCUT(type, Type, leaf);
    SHORTCUT(docstring, Docstring, leaf);
    SHORTCUT(newline, Newline, leaf);
    SHORTCUT(string, String, leaf);
    SHORTCUT(fstring_text, FStringText, leaf);
    SHORTCUT(push_tag, PushTag, leaf);
    SHORTCUT(pop_tag, PopTag, leaf);

    SHORTCUT(option, Optional, branch);
    SHORTCUT(multiple, Multiple, branch);
    SHORTCUT(either, Either, branch);
    SHORTCUT(indent, Indent, branch);
    SHORTCUT(group, Group, branch);
    SHORTCUT(join, Join, branch);
    SHORTCUT(fstring, FString, branch);

#undef SHORTCUT

    Builder& one_or_more(int limit) { return multiple(1, limit); }
    Builder& none_or_more(int limit) { return multiple(0, limit); }

#define HELPER(name)                        \
    Builder& name() {                       \
        expect(lython::grammar::name());    \
        return *this;                       \
    }

    HELPER(expr)
    HELPER(body)
    HELPER(block)
    HELPER(statement)
    HELPER(pattern)
    HELPER(slice)
    HELPER(formatted_value)
    HELPER(operand)
    HELPER(primary)
    HELPER(target)

#undef HELPER

    // add an expected node that should be generated
    Builder& expect(GNode* b) {
        Branch* top = stack.back();
        top->children.push_back(b);
        if (Either* e = dynamic_cast<Either*>(top)) {
            e->weights.push_back(1);
        }
        return *this;
    }

    // Change the weight of the last alternative added to the current `either`
    Builder& weight(int w) {
        Either* e = dynamic_cast<Either*>(stack.back());
        assert(e && !e->weights.empty() && "weight() must follow an alternative of either()");
        e->weights.back() = w;
        return *this;
    }

    Branch* finish() { return stack[0]; }

    Builder& end() {
        assert(stack.size() > 1 && "unbalanced end()");
        stack.pop_back();
        return *this;
    }

    Array<Branch*> stack;
};

inline Branch* Forest::get(Str const& name, std::function<void(Builder&)> lazy) {
    for (Pair& p: trees) {
        if (p.name == name) {
            return p.tree;
        }
    }

    // register before building so recursive rules resolve to this node
    Group* newtree = alloc<Group>(name);
    trees.emplace_back(name, newtree);
    Builder builder(newtree);
    lazy(builder);
    return newtree;
}

// Generate a random program from a rule
inline Str generate(Branch* rule, Generator& gen) {
    Forest::forest().finalize();
    rule->generate(gen);
    return gen.str();
}

}  // namespace grammar
}  // namespace lython
