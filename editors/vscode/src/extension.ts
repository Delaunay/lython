// The client of `lython lsp`: the language server of lython over the stdio transport
// (src/lsp, docs/lsp.rst). The extension contributes the `lython` language for the `.ly` files and
// starts one server for the workspace, with the import paths of the settings.
//
// The server answers `initialize`, `shutdown`, `exit`, `ping`, the three document notifications
// and `textDocument/hover`, `textDocument/definition` and `textDocument/references` — nothing
// else (the capabilities of `lsp_capabilities()`, src/lsp/hover.cpp). It reads its import paths
// once, when it starts, so a change of `lython.importPaths` restarts the client.

import * as vscode from "vscode";
import {
  Disposable,
  LanguageClient,
  LanguageClientOptions,
  ServerOptions,
  TransportKind,
} from "vscode-languageclient/node";

const SECTION = "lython";

// the client of the workspace, if it was started
let client: LanguageClient | undefined;
// what a restart disposes
let restartables: Disposable[] = [];
// the Output panel of the protocol: one channel for the whole run of the extension, so that a
// restart does not open a second one
let output: vscode.OutputChannel;

function outputChannel(): vscode.OutputChannel {
  if (output === undefined) {
    output = vscode.window.createOutputChannel("Lython Language Server");
    restartables.push(output);
  }
  return output;
}

function configuration(): vscode.WorkspaceConfiguration {
  return vscode.workspace.getConfiguration(SECTION);
}

/** The executable and the arguments of `lython lsp`. */
function serverOptions(): ServerOptions {
  const settings = configuration();
  const command = settings.get<string>("path", "lython");
  const args: string[] = ["lsp"];
  for (const entry of settings.get<string[]>("importPaths", [])) {
    if (entry && entry.length > 0) {
      args.push("--path", entry);
    }
  }
  return { command, args, transport: TransportKind.stdio, options: {} };
}

/** The documents the client sends: the `lython` ones, plus the `.py` ones when opted in. */
function documentSelector(): vscode.DocumentSelector {
  const selector: vscode.DocumentSelector = [{ language: "lython", scheme: "file" }];
  if (configuration().get<boolean>("enablePyFiles", false)) {
    selector.push({ language: "python", scheme: "file" });
  }
  return selector;
}

function clientOptions(): LanguageClientOptions {
  const folder = vscode.workspace.workspaceFolders?.[0];
  return {
    documentSelector: documentSelector(),
    // the server reads the import paths at startup and analyses a document from its text, so the
    // working directory it is started in is the workspace folder: a relative `--path` and the
    // modules of the project are then found the way the user wrote them
    workspaceFolder: folder,
    outputChannel: outputChannel(),
  };
}

async function start(): Promise<void> {
  const options = clientOptions();
  const trace = configuration().get<boolean>("traceServer", false);
  client = new LanguageClient(
    "lython",
    "Lython Language Server",
    serverOptions(),
    options
  );
  client.setTrace(trace ? vscode.LogLevel.Trace : vscode.LogLevel.Error);
  // a server that cannot be started (an executable that is not on the PATH, a wrong path) or that
  // dies is reported in the Output panel and once in the editor: the default of `lython.path` is
  // the bare name `lython`, which is not on the PATH of a machine that built lython in a tree
  client.onError = (_error, message) => {
    outputChannel().appendLine(String(message));
    void vscode.window.showErrorMessage("Lython: " + String(message));
  };
  await client.start();
}

/** Stop the running client, if any. */
async function stop(): Promise<void> {
  if (client === undefined) {
    return;
  }
  const running = client;
  client = undefined;
  await running.stop();
}

async function restart(): Promise<void> {
  await stop();
  await start();
}

export function activate(context: vscode.ExtensionContext): void {
  restartables.push(
    vscode.workspace.onDidChangeConfiguration((event) => {
      if (event.affectsConfiguration(SECTION)) {
        void restart();
      }
    }),
    vscode.commands.registerCommand("lython.restart", () => restart())
  );

  context.subscriptions.push(...restartables);
  void start();
}

export function deactivate(): Thenable<void> | undefined {
  return stop();
}