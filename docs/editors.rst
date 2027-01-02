The editors
===========

``lython lsp`` is a language server speaking the JSON-RPC 2.0 transport of ``src/jsonrpc`` over
stdio (:doc:`lsp`). Every editor that speaks LSP starts it the same way::

    lython lsp

The server reads its :ref:`import paths <lsp_import_paths>` once, when it starts, so an editor that
has to give it paths gives them on the command line of the process.

The VS Code extension
---------------------

``editors/vscode`` is a minimal client of it: it contributes the language ``lython`` for the
``.ly`` files (a TextMate grammar of ``editors/vscode/syntaxes/lython.json``, a fallback until the
server answers semantic tokens) and starts ``lython lsp`` over stdio. It adds nothing of its own:
no completion, no formatting, no semantic tokens.

Build and package it (Node 20 or newer, and npm)::

    cd editors/vscode
    npm ci
    npm run compile        # tsc -p . -> out/extension.js
    npx --yes @vscode/vsce package --allow-missing-repository -o lython-lsp.vsix

Install the package:

* from an editor: *Extensions* → the ``...`` menu → *Install from VSIX…* → ``lython-lsp.vsix``;
* from a shell: ``code --install-extension lython-lsp.vsix``;
* from a checkout of this directory: open ``editors/vscode`` in VS Code and press <kbd>F5</kbd>
  (the "Run the extension" launch configuration of ``editors/vscode/.vscode/launch.json``, which
  runs ``npm run compile`` first), which runs the extension in a second instance of the editor.

The extension activates on the first ``.ly`` file. The settings are the ones of
``editors/vscode/package.json``:

=================================== ========= ==============================================
setting                             default   what it does
=================================== ========= ==============================================
``lython.path``                     ``lython`` the executable the server is started from: a
                                        bare name is looked up in the ``PATH`` of VS Code, a
                                        path is used as it is
``lython.importPaths``              ``[]``    the extra import paths, passed as ``lython lsp
                                        --path`` (repeatable). A relative path resolves against
                                        the workspace folder, which is the working directory the
                                        client starts the server in
``lython.traceServer``              ``false`` the protocol messages in the Output panel
                                        ("Lython Language Server")
``lython.enablePyFiles``            ``false`` run the server on the ``.py`` files of the
                                        workspace too. Off by default: the ``.py`` files of a
                                        workspace usually belong to CPython
=================================== ========= ==============================================

The server reads its import paths at startup only, so a change of ``lython.path`` or
``lython.importPaths`` restarts the client; the command ``Lython: Restart the language server``
does it by hand.

The manual check of an install, the one the extension's README repeats:

1. ``lython.path`` points at a ``lython`` that exists, and a ``.ly`` file is open;
2. an undefined name shows a squiggle: the ``textDocument/publishDiagnostics`` of the analysis of
   the document (``E-name-undefined``, ``source: "lython"``, a range in UTF-16 columns);
3. hovering the name of a ``def`` shows ``Callable[[…], …]`` and the docstring of that definition;
4. hovering a use shows the definition of that use, and *Go to Definition* jumps to it;
5. editing the file moves the squiggle to the new text: the server analyses the text the client
   sends, never a re-read of the file on the disk.

When nothing happens, *Output* → *Lython Language Server* says why the client could not start the
server; ``lython.path`` is the first thing to check.

.. _lsp_import_paths:

The import paths
----------------

``lython lsp --path`` is repeatable and adds a directory to the ones the modules of a document are
looked in (:ref:`The documents <lsp_documents>`). Without it a document is analysed with the
``PYTHONPATH`` of the server, the working directory of the process and the directory of the
document itself, so ``import mymod`` of a project whose root is none of those is a
``ModuleNotFoundError``::

    $ lython lsp --path /tmp/demo/src

    Usage: lsp [--help] [--path VAR]

    Optional arguments:
      -h, --help  shows help message and exits
      --path      an additional import path (repeatable) [nargs=0..1] [default: {}]

The option is read once, before the protocol starts, and every analysis of every document is done
with it. Measured over the wire, on a two line ``main.ly`` that reads ``from lib import greet`` of
a ``lib.py`` of ``/tmp/lspdemo/src``, with the server started in ``/tmp`` (so the module is in none
of the directories the server looks in by default)::

    $ lython lsp < messages          # no --path
    {"jsonrpc":"2.0","method":"textDocument/publishDiagnostics","params":{"uri":
     "file:///tmp/lspdemo/main.ly","diagnostics":[{"range":{"start":{"line":0,"character":0},
     "end":{"line":0,"character":21}},"severity":1,"code":"E-import-module-not-found",
     "source":"lython","message":"ModuleNotFoundError: No module named 'lib'"}]}}

    $ lython lsp --path /tmp/lspdemo/src < messages
    {"jsonrpc":"2.0","method":"textDocument/publishDiagnostics","params":{"uri":
     "file:///tmp/lspdemo/main.ly","diagnostics":[]}}
    {"jsonrpc":"2.0","id":2,"result":{"contents":{"kind":"markdown","value":"…"},
     "range":{"start":{"line":3,"character":11},"end":{"line":3,"character":16}}}}

The ``value`` of that hover is the markdown fenced block ``python``, ``Callable[[str], str]``,
followed by the docstring ``Say hello.`` of the ``def`` of ``lib.py``.

``tests/cli/lsp_import_path.py`` (the ctest ``lython_lsp_import_path``) is that run as a test: the
same document is opened twice, once with no ``--path`` and once with one, and the two answers above
are what it checks.

Neovim
------

``lython lsp`` is a plain LSP server, so nvim's own client is enough (Neovim 0.10 or newer, or
``nvim-lspconfig`` for older ones). In a ``init.lua``::

    vim.lsp.config('lython', {
      cmd = { 'lython', 'lsp', '--path', vim.fn.getcwd() },
      filetypes = { 'ly' },
      root_markers = { 'pyproject.toml', '.git' },
    })
    vim.lsp.enable('lython')

With ``nvim-lspconfig``, which has no configuration of lython, register it by hand::

    require('lspconfig').config.setup {
      name = 'lython',
      cmd = { 'lython', 'lsp' },
      filetypes = { 'ly' },
      root_markers = { 'pyproject.toml', '.git' },
    }

And tell nvim that a ``.ly`` file is the file type ``ly`` (``init.lua``)::

    vim.api.nvim_create_autocmd({ 'BufReadPre', 'BufNewFile' }, {
      pattern = '*.ly',
      command = 'setfiletype ly',
    })

The diagnostics of the server arrive as ``textDocument/publishDiagnostics`` and land in the
quickfix list; the hover is ``K``.

Helix
-----

In ``~/.config/helix/languages.toml``::

    [[language]]
    name = "lython"
    scope = "source.lython"
    file-types = ["ly"]
    comment-token = "#"
    roots = ["pyproject.toml", ".git"]

    [language-server.lython]
    command = "lython"
    args = ["lsp"]

A relative ``--path`` resolves against the working directory Helix starts the server in; give an
absolute one when the project is not the one Helix was opened in. Helix shows the diagnostics of
``publishDiagnostics`` in the picker (space + space) and the hover on ``K``.

Emacs
-----

``eglot`` starts a server per major mode::

    (add-to-list 'eglot-server-programs
                 '(lython-mode . ("lython" "lsp" "--path" "/tmp/demo/src")))

or, with no extra import path, ``(lython-mode . ("lython" "lsp"))``. ``lython-mode`` comes from
``python-mode``'s family in practice; when the project has no mode of its own, the ``python-mode``
entry works the same way, since the server reads the text the client sends and does not care which
mode named the buffer::

    (add-to-list 'eglot-server-programs
                 '(python-mode . ("lython" "lsp")))

``M-x eglot`` then connects, and the diagnostics of the server show up in Flycheck/eglot's own
overlay; ``M-.`` is the definition, ``C-c C-d`` the hover, ``M-*`` back.

What the clients can do
-----------------------

The three editors above are thin: they show what the server answers and nothing more. The server
answers ``initialize``, ``shutdown``, ``exit``, ``ping``, the three document notifications,
``textDocument/hover``, ``textDocument/definition`` and ``textDocument/references``, and no other
method (:ref:`The capabilities <lsp_capabilities>`, :ref:`Known limits <lsp_limits>`). There is no
completion, no ``textDocument/documentSymbol``, no semantic tokens and no ``workspace/*``: a client
that asks for one of them gets a JSON-RPC error of the method not found, which is why the VS Code
extension carries a TextMate grammar of its own for the colours.