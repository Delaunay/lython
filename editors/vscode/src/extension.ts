// The client of `lython lsp`: the language server of lython over the stdio transport
// (src/lsp, docs/lsp.rst). The extension contributes the `lython` language for the `.ly` files and
// starts one server for the workspace, with the import paths of the settings.
//
// The methods the server answers are listed in docs/lsp.rst ("The capabilities"); the extension
// adds none of its own. The server reads its import paths once, when it starts, so a change of
// `lython.importPaths` restarts the client.

import * as vscode from "vscode";
import {
  Disposable,
  DocumentFilter,
  LanguageClient,
  LanguageClientOptions,
  ServerOptions,
  Trace,
  TransportKind,
} from "vscode-languageclient/node";

const SECTION = "lython";

// the client of the workspace, if it was started
let client: LanguageClient | undefined;
// what the extension disposes when it deactivates (the output channel, the listeners, the command)
let subscriptions: Disposable[] = [];
// the Output panel of the protocol: one channel for the whole run of the extension, so that a
// restart does not open a second one
let output: vscode.OutputChannel;

function outputChannel(): vscode.OutputChannel {
  if (output === undefined) {
    output = vscode.window.createOutputChannel("Lython Language Server");
    subscriptions.push(output);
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
  // The working directory of the server is the workspace folder: it is where a relative `--path`
  // and the modules of the project are looked up, the way the user wrote them. `workspaceFolder`
  // of the client options does not do that -- it only names the folder to the server -- so the
  // cwd is set here.
  const cwd = vscode.workspace.workspaceFolders?.[0]?.uri.fsPath;
  return {
    command,
    args,
    transport: TransportKind.stdio,
    options: cwd === undefined ? undefined : { cwd },
  };
}

/** The documents the client sends: the `lython` ones, plus the `.py` ones when opted in. */
function documentSelector(): DocumentFilter[] {
  const selector: DocumentFilter[] = [{ language: "lython", scheme: "file" }];
  if (configuration().get<boolean>("enablePyFiles", false)) {
    selector.push({ language: "python", scheme: "file" });
  }
  return selector;
}

function clientOptions(): LanguageClientOptions {
  return {
    documentSelector: documentSelector(),
    outputChannel: outputChannel(),
  };
}

/** Report a failure of the client (a server that cannot be started, that dies) in the editor. */
function reportError(error: unknown): void {
  const message = error instanceof Error ? error.message : String(error);
  outputChannel().appendLine(message);
  void vscode.window.showErrorMessage("Lython: " + message);
}

async function start(): Promise<void> {
  client = new LanguageClient(
    "lython",
    "Lython Language Server",
    serverOptions(),
    clientOptions()
  );
  try {
    await client.start();
  } catch (error) {
    // an executable that is not on the PATH, a wrong `lython.path`: the default of the setting is
    // the bare name `lython`, which is not on the PATH of a machine that built lython in a tree
    client = undefined;
    reportError(error);
    return;
  }
  // after the start: `setTrace` on a client that is not running has no server to send it to
  const trace = configuration().get<boolean>("traceServer", false);
  await client.setTrace(trace ? Trace.Verbose : Trace.Off);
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
  try {
    await stop();
    await start();
  } catch (error) {
    reportError(error);
  }
}

export function activate(context: vscode.ExtensionContext): void {
  subscriptions.push(
    vscode.workspace.onDidChangeConfiguration((event) => {
      if (event.affectsConfiguration(SECTION)) {
        void restart();
      }
    }),
    vscode.commands.registerCommand("lython.restart", () => restart())
  );

  context.subscriptions.push(...subscriptions);
  void start();
}

export function deactivate(): Thenable<void> | undefined {
  return stop();
}