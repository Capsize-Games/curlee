// SPDX-License-Identifier: Apache-2.0
// VS Code client wiring for the Curlee LSP server (`curlee_lsp`).
// No build step: package.json points its `main` at this file.
const vscode = require('vscode');
const { LanguageClient, TransportKind } = require('vscode-languageclient/node');

let client = undefined;

function activate(context) {
    const config = vscode.workspace.getConfiguration('curlee');
    const serverPath = config.get('server.path', 'curlee_lsp');
    const serverArgs = config.get('server.args', []);

    const serverOptions = {
        command: serverPath,
        args: serverArgs,
        transport: TransportKind.stdio,
    };
    const clientOptions = {
        documentSelector: [{ scheme: 'file', language: 'curlee' }],
        synchronize: {
            fileEvents: vscode.workspace.createFileSystemWatcher('**/*.curlee'),
        },
    };

    client = new LanguageClient(
        'curlee',
        'Curlee Language Server',
        serverOptions,
        clientOptions,
    );
    context.subscriptions.push(client.start());
}

function deactivate() {
    if (client === undefined) {
        return undefined;
    }
    return client.stop();
}

module.exports = { activate, deactivate };
