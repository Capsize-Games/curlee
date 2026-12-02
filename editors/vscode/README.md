# Curlee Language Support for VS Code

Declarative Visual Studio Code language support for Curlee.

## Features

- Associates `.curlee` files with the Curlee language.
- TextMate syntax highlighting for Curlee keywords, contracts, declarations, types, literals, comments, operators, and common built-ins.
- Curlee comment, bracket, auto-closing, surrounding-pair, and indentation behavior.

The grammar is based on Curlee's lexer and documented language syntax. It intentionally provides lexical highlighting only; compiler diagnostics and semantic features remain the responsibility of Curlee's LSP/toolchain.

## Language server (curlee_lsp)

The extension starts `curlee_lsp` over stdio for open `.curlee` files and exposes hover, go to definition, completion, rename, semantic tokens, and code actions, plus parse/type/verification diagnostics on open and change. Build the server from the repository root:

```bash
cmake --preset linux-debug
cmake --build --preset linux-debug --target curlee_lsp
```

Then either put `build/linux-debug/curlee_lsp` on your `PATH` or set `curlee.server.path` to its absolute path (extra arguments via `curlee.server.args`).

## Test in VS Code

Open this directory (`editors/vscode`) in VS Code, run `npm install`, and press **F5** to launch an Extension Development Host. Open any `.curlee` file there to test the grammar and the language server.

## Build and install a VSIX locally

```bash
cd editors/vscode
npx @vscode/vsce package
code --install-extension curlee-language-support-0.1.0.vsix
```

Reload VS Code after installation. `.curlee` files should then show **Curlee** as their language mode.

## Publishing

Before publishing to the Visual Studio Marketplace, make sure the `publisher` field in `package.json` matches the Marketplace publisher account that will own the extension.
