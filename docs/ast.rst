The AST as JSON
===============

``ast_json`` / ``ast_to_json`` (``src/ast_json.h``) write a node and everything under it as a
JSON document, for the tools that refer to nodes across calls (TIDE, the MCP server, the wasm
bundle). The text is the one of python's ``json.dumps`` (``src/json``).

Three consumers ship it over the AST of a file:

* ``lython lint --ast-json <file>`` writes the document of the module (``--ast-json-pretty`` the
  same indented) and nothing else on stdout, so ``lython lint --ast-json a.py > a.json`` is the
  whole output. A file that does not parse has no document: the error of the parser goes to stderr
  and the run fails with 1. ``--ast-json`` and ``--json`` together are refused (the document is the
  whole output, the diagnostics have nowhere to go): the run fails with 2;
* ``ly.ast(code)`` in the wasm bundle (``{ok, output, error}``: ``output`` the text of the document,
  empty and ``error`` the error of the parser when the code does not parse) and ``ly.ast_json(code)``,
  the text of the same document and nothing else -- a string, or ``false`` when the code does not
  parse. The playground shows ``ly.ast`` under the *AST JSON* button;
* the ``ast`` tool of ``lython mcp`` (``{"file": ...}``, see :doc:`mcp`).

The code of ``ly.ast`` and of the ``ast`` tool is parsed *and* analysed: sema writes the types onto
the nodes the document reads, so a ``Name`` of the document holds its type. ``lython lint`` runs
sema too; with ``--ast-json`` its diagnostics are only left out of the output.

A node
------

.. code-block:: json

   {"id": 6, "kind": "Name",
    "range": {"lineno": 2, "col_offset": 11, "end_lineno": 2, "end_col_offset": 12},
    "type": "int",
    "fields": {"id": "x", "ctx": "Load"}}

========== ==================================================================================
member     what it is
========== ==================================================================================
``id``     the stable id of the node (``Node::id``, see below)
``kind``   the name of its ``NodeKind`` (``Module``, ``FunctionDef``, ``BinOp``, ...)
``range``  its location, the members of a diagnostic's range (``range_json``,
           ``src/diagnostics_json.h``): ``null`` when unknown. The module, the comments and the
           literal pieces of an f-string have none.
``type``   the type sema gave it, as the printer writes it: the ``Arrow`` of a ``FunctionDef``
           (``(int) -> int``), the ``Arrow`` of the constructor of a ``ClassDef`` (the type of
           its ``__init__``, cached only for a class of the module sema analysed), the
           ``TupleType`` of a ``TupleExpr``, the type of a ``Name``. Only written when the node
           has one: a module that was only parsed has no ``type`` anywhere.
``fields`` its members by their C++ name (python's ``ast`` names where there is one), in the
           order of the struct: a node, an array, ``null``, a scalar, or an object for the
           members that are not nodes
========== ==================================================================================

Every node of a kind has the same fields. A statement also has a ``comment`` field (the comment
at the end of its line); the export writes it for every statement, so a ``Comment`` holds it too
(a ``Comment`` is an expression and holds the text of the comment in its own ``comment`` member,
not a node there). The members only the passes use (sema's resolved operators, the lowering's
names) are not written.

The members that are not nodes (``Arg``, ``Arguments``, ``Keyword``, ``Alias``,
``Comprehension``, ``WithItem``, ``ExceptHandler``, ``MatchCase``, ``Decorator``, ``Docstring``,
``TypeParam``, the parts of a ``JoinedStr``) are objects of their fields, with a ``range`` first
when they have a location. They have no ``id``, no ``kind`` of node and no ``fields`` member: an
object with ``fields`` is a node.

The scalars: identifiers and strings are strings, an operator is its name (``Add``, ``Eq``,
``USub``, ``and``), a context is ``Load`` / ``Store`` / ``LoadStore`` / ``Del``, the conversion of a
formatted value its letter (``r``) or ``null``, a constant the literal as it was written.

Ids
---

The parser numbers the nodes of the module it parses in the order it makes them, from 1 (the
module) up (``NodeIds``, ``src/utilities/object.h``). What "stable" means:

- an id is unique among the nodes of its module and the node keeps it for as long as it lives:
  moving it, copying its location or merging a display into another one does not change it;
- the same source parsed again gives the same ids. The sequence is per thread (one counter per
  thread, no lock and no atomic in the allocation path), so the ids of one source never depend on
  what another thread of the process parses at the same time;
- an id is module-local: it is not a position, it is not unique across modules and it says nothing
  about the code. Two modules parsed one after the other hold the same ids;
- an edit of the source parsed again renumbers the nodes made after the edit (the ids are not
  positions, and not a hash of the code): a tool keeps the module to keep its ids;
- id 0 is a node that does not come from the source: one made after the parse (sema, the
  lowering, a copy of the tree) or outside of one.

The document only holds the nodes of the tree: a node the parser made and dropped (the literals
of an implicit concatenation, a docstring once it is text, an ``a; b`` once its statements are in
the block) took an id that is not in it.

The import
----------

``import_node`` / ``import_module`` / ``import_json`` / ``import_module_json`` /
``import_module_into`` / ``import_module_into_json`` (``src/ast_json.h``) read a document back into
a tree. Every node of the document is made under the root it was given (``Node::new_object``): the
nodes live as long as the tree of that root. ``import_module`` makes the module with ``new``, like
``Parser::parse_module``, and the caller owns it.

The module of the document is the module ``import_module`` returns, and it is read into: no second
``Module`` is made under it. A module made under the module would hold the ``body`` of the document
while the module the caller gets keeps none.

The identifiers of the document are interned through the string database (``StringRef``,
``src/utilities/names.h``), like the ones of the parser: importing many documents grows the
database, which never expires.

.. code-block:: cpp

   std::unique_ptr<Module> mod = import_module_json(text);
   Node*                   x   = import_node(root, document);

``ImportOptions``:

=================== ========================================================================
member              what it is
=================== ========================================================================
``assign_ids``      the ids of the document are the ids of the nodes: the import opens the
                    sequence of ``NodeIds`` (as ``Parser::parse_module`` does) and gives every
                    node the id the document holds. ``false``: no node is numbered, they keep
                    id 0 and the sequence of the thread is left alone.
``import_types``    the ``type`` member (the printed type sema gave the node) is read back as a
                    ``Name`` holding that text, made under the tree. Lossy: a printed type is not
                    a type expression and the sema types of the imported tree are not filled in.
                    ``false``: the member is ignored.
=================== ========================================================================

The round-trip of every program of ``tests/rvm`` (``AstJson_Programs_RoundTrip`` in
``tests/ast_json_test.cpp``) is the coverage that catches a ``read`` that forgot a field: the
export writes a member back from the tree it was read into, so a member the import drops differs
in the document of the imported tree. A program that nests deeper than the recursion limit is
skipped (the import stops there, and the decoder of the document may stop first).

The kinds the import reads are the kinds a program of one module holds: the expressions, every
statement the parser makes (a def, a class, a loop, a ``with``, a ``try``, an ``import``, a
``match``, an ``inline`` ``a; b``, a ``type X[T] = ...``), the patterns of a ``match``, the helpers
(an ``Arg``, a ``Keyword``, an ``Alias``, a ``WithItem``, an ``ExceptHandler``, a ``MatchCase``, a
``Decorator``, a ``Docstring``, a ``TypeParam``, a ``JoinedStr::Part``), the type expressions sema
makes (``DictType``, ``ArrayType``, ``SetType``, ``TupleType``, ``Arrow``, ``ClassType``,
``BuiltinType``, ``TypeVarType``) and the modules of an interactive session (``Interactive``,
``Expression``, ``FunctionType``). What is left raises an ``AstJsonError`` naming the kind: the
kinds the VM makes (``CondJump``, ``Jump``, ``VMStmt``, ``VMNativeFunction``).

The ownership: the caller owns the tree. ``import_node`` makes every node of the document under the
root it was given (``Node::new_object``), so the nodes live as long as that tree does and the caller
owns it. ``import_module`` makes the module with ``new``, like ``Parser::parse_module``: the caller
owns that module and deletes it, and its children go with it. A document the import does not read
throws and the module it made is freed with the partial tree under it: nothing leaks.

``import_module_into`` reads the document into a module of the tree the caller already owns: the
import takes no ownership of it and returns that same pointer, so the caller keeps owning it and
deletes it. There is no unique_ptr on that path, so there is nothing to release and nothing to free
twice. The nodes the document makes are read into that module (its ``body`` is the body of the
document), so the old body of ``into`` goes with the tree when the caller deletes it.

The members the import does not read back
-----------------------------------------

The export writes the members the parser fills. The members only the passes use are not written and
so are not read back: the sema types of the nodes (the ``Arrow`` of a ``FunctionDef``, the
``ctor_t`` of a ``ClassDef``, the ``type`` of a ``Name`` and of a ``TupleExpr``, the
``param_types`` of a def and of a class, the resolved operators of a ``BinOp``), the lowering
members (the ``display_name`` and the ``store_as`` of a function, the ``annotation_scope`` flags),
the ``native`` of a ``FunctionDef`` and the ``native_macro`` of a ``BuiltinType``, and the
arguments an ``Arrow`` sema built (``names``, ``defaults``, ``kwonly``: the document holds the
``args`` of the type, the types of its arguments, and ``variadic``).

The lossy members
-----------------

=================== ========================================================================
member              what the import reads back
=================== ========================================================================
``type``            a ``Name`` holding the printed type (``ImportOptions::import_types``). A
                    printed type is not a type expression: the sema types of the imported tree are
                    not filled in, and only the type of a ``Name`` can hold one
``BuiltinType``     the name of the type; its ``native_macro`` is the lookup of that name and not
                    the one sema built
``ClassType``       the class the type belongs to, by the reference the export writes for it (the
                    ``name`` and the ``id`` of the definition: the document holds the definition
                    itself nowhere, a self referential class would otherwise repeat it in every
                    type that names it). The import looks it up in the tree it is making
                    (``import_node``/``import_module_into`` with ``into``), so the type holds
                    the class of that tree and not a copy of it; a reference the tree holds no
                    node of is an ``AstJsonError``
``TypeVarType``     the name of the parameter and the definition it belongs to (``def``), read the
                    same way: two type variables of the same name of the same ``def f[T]`` are the
                    same pointer in the imported tree, as they are in the parsed one. A type
                    variable of a definition of another module holds no ``def`` (sema copies a type
                    across modules without it, ``LY_COPY_TYPE``), the export writes no ``def`` for
                    it and the import reads it as null. The ``name`` of the reference is checked
                    against the name of the node its ``id`` resolved to: an id that is not the one
                    of the definition the document names is an ``AstJsonError``
``Arrow``           the types of its arguments and ``variadic``; the arguments sema built are not
                    in the document
=================== ========================================================================

The members a type holds that may be null are read as null, as the tree sema made them: the type of
an element of a container (``x = []`` is an ``ArrayType`` with no ``value``, ``{}`` a ``DictType``
with no ``key`` and no ``value``), the elements of a ``TupleType`` (the type of an empty tuple is a
tuple type of no element), an argument of an ``Arrow`` and the ``argtypes`` of a ``FunctionType``
(the argument of a parameter sema has no type of) and the ``slice`` of a ``Subscript``. The
``def`` of a ``TypeVarType`` and the class of a ``ClassType`` name a definition of the tree the
document is read into: a reference to a definition that tree holds no node of (a builtin, a stub,
a definition of another module) is an ``AstJsonError`` naming it.

The patterns are read by the member that holds one (``read_pattern``): a document that holds a
pattern where no pattern is read is an ``AstJsonError`` naming the kind. ``import_node<T>`` makes
the node of the document of a kind the caller names (``import_node<MatchSequence>``), which is how
a tool reads a fragment of a document.

A document the import does not read is an ``AstJsonError``: a document that is not an object, a
node without a ``kind``, a node whose ``kind`` is not the one the reader reads, a member of the
wrong type, a member the reader does not know (``Reader::finish``: the export writes a member the
import drops and that must not go unnoticed), a member whose length is the one of another member
(the ``tests`` and the ``bodies`` of an ``if``, the ``keys`` and the ``patterns`` of a
``MatchMapping``) and a document that nests deeper than the recursion limit
(``check_recursion`` at every entry).

The values
----------

A ``Constant`` holds one ``Value`` and a ``MatchSingleton`` one as well; the codec of the two is
``value_json`` / ``value_from_json``. Every value is made through the factory of its type
(``make_bytes``, ``make_bigint``, ``make_imaginary``, ``make_ellipsis``, ``make_value<T>``):
the factories register the destructor of the value and ``Constant::~Constant`` frees it through
that one.

=================== ========================================================================
value               the document
=================== ========================================================================
``None``            ``null``
``bool``            a JSON boolean
``int32``           a JSON number
``int64``           a JSON number
``uint64``          a JSON number, or its digits as a string above ``int64``
``float64``         a JSON number; ``inf``, ``-inf`` and ``nan`` as the text the printer writes
``str``             the literal as the printer writes it, quoted (``"a\\tb"``, ``'text'``,
                    ``"""a"""``). The prefix of the source is not kept (``u"text"`` is
                    ``"text"``): the literal as written is the ``source`` member of the Constant
``bytes``           the literal of the source: the prefix ``b`` and the body of the literal, the
                    escapes of a bytes literal (``b"a\\xffb"``). The data holds any byte and a
                    JSON string is UTF-8 text, so the body is the escapes of the bytes and not the
                    text of them
``BigInt``          the decimal digits: an integer of more than 64 bits is not a JSON number
``Imaginary``       ``{"real": 0.0, "imaginary": 1.5}``
``_Ellipsis``       ``"..."``
``Color``, ``Pointi``, ``Pointf``, ``Function``, ``_None``, ``_Invalid``
                    the text the printer writes: the parser never makes them
=================== ========================================================================

A string that is not written as a quoted literal is read as the digits of an integer, so a document
written by another tool holds a ``str`` as a quoted literal.

The codec reads the escapes with the ones of the lexer (``unescape_string`` for a ``str``,
``unescape_bytes`` for ``bytes``, ``src/lexer/literals.h``): the escapes of a bytes literal are
the bytes of the bytes (``\xff`` is one byte and not the two bytes of the UTF-8 text of U+00FF),
the ones of a str are the text of the str.

