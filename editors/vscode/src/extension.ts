// The client of `lython lsp`: the language server of lython over the stdio transport
// (src/lsp, docs/lsp.rst). The extension contributes the `lython` language for the `.ly` files and
// starts one server for the workspace, with the import paths of the settings. The server is started
// only for the users who want it: a `.ly` file open, or `lython.enablePyFiles` on (`wanted()`).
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
// a start() that is still running, so that two events in a row do not start two clients
let starting = false;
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

/**
 * Whether the server should run at all.
 *
 * `activationEvents` cannot be conditional, so VS Code loads the extension on the first `.py` file
 * of every workspace that has it installed. Being loaded is not being started: the server runs only
 * for the users who want it -- a `.ly` file open, or `lython.enablePyFiles` on. Otherwise every
 * Python user of the machine would get a `spawn lython ENOENT` toast on the first `.py` file, and a
 * `lython lsp` process would run idle for the whole session.
 */
function wanted(): boolean {
  if (configuration().get<boolean>("enablePyFiles", false)) {
    return true;
  }
  return vscode.workspace.textDocuments.some((document) => document.languageId === "lython");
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
  if (client !== undefined || starting) {
    return;
  }
  starting = true;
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
  } finally {
    starting = false;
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
        // A client that runs is restarted with the new settings. A client that does not run starts
        // only when the settings ask for one, so that changing a setting does not start the server
        // behind the back of a Python-only user.
        if (client !== undefined) {
          void restart();
        } else if (wanted()) {
          void start();
        }
      }
    }),
    // The extension is loaded on a `.py` file too (`onLanguage:python`): opening the first `.ly`
    // file is what starts the server when `lython.enablePyFiles` is off.
    vscode.workspace.onDidOpenTextDocument((document) => {
      if (client === undefined && document.languageId === "lython") {
        void start();
      }
    }),
    // The command is the user asking for the server: it starts it even when nothing wants it yet.
    vscode.commands.registerCommand("lython.restart", () => restart())
  );

  context.subscriptions.push(...subscriptions);
  if (wanted()) {
    void start();
  }
}

export function deactivate(): Thenable<void> | undefined {
  return stop();
}