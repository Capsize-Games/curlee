# Curlee Language Support for VS Code

Declarative Visual Studio Code language support for Curlee.

## Features

- Associates `.curlee` files with the Curlee language.
- TextMate syntax highlighting for Curlee keywords, contracts, declarations, types, literals, comments, operators, and common built-ins.
- Curlee comment, bracket, auto-closing, surrounding-pair, and indentation behavior.

The grammar is based on Curlee's lexer and documented language syntax. It intentionally provides lexical highlighting only; compiler diagnostics and semantic features remain the responsibility of Curlee's LSP/toolchain.

## Test in VS Code

Open this directory (`editors/vscode`) in VS Code and press **F5** to launch an Extension Development Host. Open any `.curlee` file there to test the grammar.

## Build and install a VSIX locally

```bash
cd editors/vscode
npx @vscode/vsce package
code --install-extension curlee-language-support-0.1.0.vsix
```

Reload VS Code after installation. `.curlee` files should then show **Curlee** as their language mode.

## Publishing

Before publishing to the Visual Studio Marketplace, make sure the `publisher` field in `package.json` matches the Marketplace publisher account that will own the extension.
