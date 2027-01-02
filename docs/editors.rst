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
    npm ci                       # the committed package-lock.json pins the dependencies
    npm run compile              # tsc -p . -> out/extension.js
    npx --yes @vscode/vsce package --allow-missing-repository -o lython-lsp.vsix

Install the package:

* from an editor: *Extensions* → the ``...`` menu → *Install from VSIX…* → ``lython-lsp.vsix``;
* from a shell: ``code --install-extension lython-lsp.vsix``;
* from a checkout of this directory: open ``editors/vscode`` in VS Code and press <kbd>F5</kbd>
  (the "Run the extension" launch configuration of ``editors/vscode/.vscode/launch.json``, which
  runs ``npm run compile`` first), which runs the extension in a second instance of the editor.

The extension is loaded when the first ``.ly`` file is opened, and also when the first ``.py`` file
is (VS Code cannot make an activation event conditional), but the server is started only when a
``.ly`` file is open or ``lython.enablePyFiles`` is on: a Python user who never touches lython gets
no ``lython lsp`` process and no error about a missing executable. The settings are the ones of
``editors/vscode/package.json``:

.. list-table::
   :header-rows: 1
   :widths: 30 12 58

   * - setting
     - default
     - what it does
   * - ``lython.path``
     - ``lython``
     - the executable the server is started from: a bare name is looked up in the ``PATH`` of VS
       Code, a path is used as it is
   * - ``lython.importPaths``
     - ``[]``
     - the extra import paths, passed as ``lython lsp --path`` (repeatable). A relative path
       resolves against the workspace folder, which is the working directory the client starts the
       server in
   * - ``lython.traceServer``
     - ``false``
     - the protocol messages in the Output panel ("Lython Language Server")
   * - ``lython.enablePyFiles``
     - ``false``
     - run the server on the ``.py`` files of the workspace too. Off by default: the ``.py`` files
       of a workspace usually belong to CPython. With it off the extension is still loaded on a
       ``.py`` file, it just does not start the server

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

The import paths
----------------

:ref:`The import paths <lsp_import_paths>` of the server are its ``--path`` option, repeatable and
read once at startup; the ``lython.importPaths`` setting above is passed to it as it is. The usage
of the option, from the binary itself::

    $ lython lsp --help
    ...
      --path      an additional import path (repeatable) [nargs=0..1] [default: {}]

Neovim
------

``lython lsp`` is a plain LSP server, so nvim's own client is enough (Neovim **0.11** or newer).
Two things are needed: the file type of ``.ly``, and the server itself. In a ``init.lua``::

    vim.filetype.add({ extension = { ly = "ly" } })

    vim.lsp.config("lython", {
      cmd = { "lython", "lsp", "--path", vim.fn.getcwd() },
      filetypes = { "ly" },
      root_markers = { "pyproject.toml", ".git" },
    })
    vim.lsp.enable("lython")

With ``nvim-lspconfig`` on an older nvim, register the configuration by hand -- lspconfig has no
entry of lython, and ``require('lspconfig').lython`` does not exist before it is registered::

    require("lspconfig.configs").lython = {
      default_config = {
        cmd = { "lython", "lsp" },
        filetypes = { "ly" },
        root_dir = require("lspconfig.util").root_pattern("pyproject.toml", ".git"),
      },
    }
    require("lspconfig").lython.setup({})

The diagnostics of the server arrive as ``textDocument/publishDiagnostics`` and land in
``vim.diagnostic`` (``[d`` / ``]d`` to move, ``:lua vim.diagnostic.open_float()`` to read one,
``:lua vim.diagnostic.setqflist()`` to list them all); the hover is ``K``.

Helix
-----

In ``~/.config/helix/languages.toml``. The ``language-servers`` line is what attaches the server:
without it Helix knows the language but never starts ``lython``::

    [[language]]
    name = "lython"
    scope = "source.lython"
    file-types = ["ly"]
    comment-token = "#"
    roots = ["pyproject.toml", ".git"]
    language-servers = ["lython"]

    [language-server.lython]
    command = "lython"
    args = ["lsp"]

A relative ``--path`` resolves against the working directory Helix starts the server in; give an
absolute one when the project is not the one Helix was opened in. Helix shows the diagnostics of
``publishDiagnostics`` in the picker (``space d``, the whole workspace with ``space D``) and the
hover on ``K``.

Emacs
-----

``eglot`` starts a server per major mode, so the entry names the mode of the ``.ly`` buffers. The
simplest is ``python-mode`` -- the server reads the text the client sends and does not care which
mode named the buffer::

    (add-to-list 'eglot-server-programs
                 '(python-mode . ("lython" "lsp")))

or, with an extra import path, ``(python-mode . ("lython" "lsp" "--path" "/tmp/demo/src"))``.
A mode of its own is a few lines away, and it is what gives the buffers the ``lython`` language::

    (define-derived-mode lython-mode python-mode "Lython")
    (add-to-list 'auto-mode-alist '("\\.ly\\'" . lython-mode))
    (add-to-list 'eglot-server-programs '(lython-mode . ("lython" "lsp")))

``M-x eglot`` then connects, and the diagnostics of the server show up through Flymake, which eglot
drives (``M-x flymake-show-buffer-diagnostics`` lists them); ``M-.`` is the definition,
``M-x eldoc-print-current-symbol-info`` (``C-h .``) the hover, ``M-,`` back to the previous point.

What the clients can do
-----------------------

The three editors above are thin: they show what the server answers and nothing more. The server
answers ``initialize``, ``shutdown``, ``exit``, ``ping``, the three document notifications,
``textDocument/hover``, ``textDocument/definition`` and ``textDocument/references``, and no other
method (:ref:`The capabilities <lsp_capabilities>`, :ref:`Known limits <lsp_limits>`). There is no
completion, no ``textDocument/documentSymbol``, no semantic tokens and no ``workspace/*``: a client
that asks for one of them gets a JSON-RPC error of the method not found, which is why the VS Code
extension carries a TextMate grammar of its own for the colours.