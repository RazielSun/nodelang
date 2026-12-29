# NodeLang for VS Code

Language support for [NodeLang](../../README.md), a text format for node graphs, driven by the native `nodelang` tool.

![A NodeLang file beside its graph](../../docs/images/graph.png)

- Highlighting for `.ng` files, with NLX expressions inside conditions.
- Diagnostics from `nodelang check --json`, and *Format Document*.
- Outline, go to definition, find references and rename (F2) for node names.
- **NodeLang: Show Graph** (editor title button): the file as a graph beside the editor. It follows the text while you type.
  Click a node to go to its line. Drag a box to move it; positions stay in the workspace, never in the file, and *Reset layout*
  forgets them. Shift+drag from one box to another in the same block adds a transition.

Preview: it follows the library's beta. No telemetry.

## Install

It is not on the Marketplace or Open VSX. Two ways:

- **A release package.** Download `nodelang-vscode-<version>-<platform>.vsix` from the repository's GitHub releases, then
  `code --install-extension <file>.vsix`. The package carries the `nodelang` tool for its platform.
- **From source.** `./install.sh` (Linux, macOS) or `install.ps1` (Windows) in this folder. They need Node.js 18 or newer,
  CMake and a C++17 compiler, build the `nodelang` tool from this repository and link (Windows: copy) the extension into
  `~/.vscode/extensions`. Or build a package yourself: `./package.sh` (Node.js 22, for `vsce`) writes `dist/*.vsix`.

Restart VS Code afterwards. The extension runs the first tool it finds: the `nodelang.cliPath` setting,
`Saved/NodeLang/bin/nodelang` in the workspace (where the Unreal wrapper's install puts it), `bin/nodelang` in the extension.

**Workspace Trust.** In Restricted Mode nothing from the workspace runs: neither a `nodelang.cliPath` from workspace
settings nor the workspace's own build, and dialect extensions run no tools. Highlighting and the packaged tool still work.

## Dialects

An extension of your own can teach this one your dialect. The file's header picks it: `#! nodelang 0.5 quest`.

With data only, in `package.json`:

```json
"extensionDependencies": ["razielsun.nodelang-vscode"],
"contributes": { "nodelangDialects": [{ "id": "quest", "profile": "quest.profile.json", "schema": "quest.schema.json" }] }
```

- `profile` (`src/graph/profile.ts`): which types the graph hides, draws inline or folds, and their colour, shape and layout.
- `schema` (`src/schema.ts`): node types and their arguments, for completion and hover.

With code, through the exported API (`src/api.ts`): `registerChecker` runs your tool on your files, `registerGraphProvider` builds
the graph from what your tool knows, `runTool` runs a native tool.

## Test

| Command | What it checks | Needs |
|---|---|---|
| `./run_tests.sh` | type-check and 56 unit tests (grammar, graph model and layout, edits, navigation, profiles, schema, tools), against a CLI built from this checkout | Node.js, CMake, a C++ compiler |
| `./run_editor_tests.sh` | a real VS Code: activation, diagnostics, Format Document, Show Graph, click to line, navigation | the same, and a display (`xvfb-run -a` on a headless Linux) |
| `./run_editor_tests.sh --packaged dist/<file>.vsix` | the same against an installed package and the tool inside it | a package from `./package.sh` |

## Licence

MIT, see [LICENSE](LICENSE). The extension ships elkjs (EPL-2.0) unmodified: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
