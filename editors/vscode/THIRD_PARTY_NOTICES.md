# Third-party notices

The NodeLang VS Code extension ships one third-party runtime dependency.

## elkjs 0.12.2

- What: Eclipse Layout Kernel compiled to JavaScript; places the graph view's boxes and edges.
- Source: https://github.com/kieler/elkjs (npm `elkjs`), used unmodified from `node_modules/elkjs`.
- Licence: EPL-2.0 OR GPL-3.0-or-later (this extension uses it under EPL-2.0). Full text:
  `node_modules/elkjs/LICENSE.md` in an installed copy, or https://www.eclipse.org/legal/epl-2.0/.
- Copyright: the elkjs and Eclipse ELK contributors (Kiel University and others).

Development-only dependencies (`typescript`, `@types/*`, `vscode-textmate`, `vscode-oniguruma`) are used for build
and tests and are not shipped.
