The AST as JSON
===============

``ast_json`` / ``ast_to_json`` (``src/ast_json.h``) write a node and everything under it as a
JSON document, for the tools that refer to nodes across calls (TIDE, the MCP server, the wasm
bundle). The text is the one of python's ``json.dumps`` (``src/json``).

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
at the end of its line). The members only the passes use (sema's resolved operators, the lowering's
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
- the same source parsed again gives the same ids;
- an edit of the source parsed again renumbers the nodes made after the edit (the ids are not
  positions, and not a hash of the code): a tool keeps the module to keep its ids;
- id 0 is a node that does not come from the source: one made after the parse (sema, the
  lowering, a copy of the tree) or outside of one.

The document only holds the nodes of the tree: a node the parser made and dropped (the literals
of an implicit concatenation, a docstring once it is text, an ``a; b`` once its statements are in
the block) took an id that is not in it.
