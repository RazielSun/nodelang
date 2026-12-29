# Changelog

The extension's own version; the library has its own in the repository's [CHANGELOG.md](../../CHANGELOG.md).

## Unreleased

## 0.8.0 - 2026-12-29

The first public release. No Marketplace or Open VSX listing: install from source or from a `.vsix` attached to a
GitHub release ([README](README.md#install)).

### Breaking changes

- The extension id is `razielsun.nodelang-vscode` (it was `local.nodelang-vscode`). A dialect extension names the new id
  in `extensionDependencies` and in `vscode.extensions.getExtension(...)`. `install.sh` and `install.ps1` remove the old
  install.

### Added

- Highlighting of `.ng` files, with NLX inside conditions; diagnostics from `nodelang check --json`; Format Document.
- Outline, go to definition, find references and rename for node names.
- *NodeLang: Show Graph*: the file as a graph beside the editor, following the text; boxes can be moved (positions stay in
  the workspace) and Shift+drag adds a transition.
- Dialects: profiles and schemas from data in `package.json`, checkers and graph providers through the API (`apiVersion` 1).
- Workspace Trust: in Restricted Mode only the packaged tool or one set in user settings runs; dialects run no tools.
- `package.sh` builds a `.vsix` with the `nodelang` tool inside; `run_editor_tests.sh` tests in a real VS Code.
